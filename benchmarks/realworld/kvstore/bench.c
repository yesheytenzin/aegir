/* Ordered key-value store: B-tree index plus write-ahead log. See bench.agr. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { MAX_KEYS = 31, FANOUT = 32, RECORD = 21, OP_PUT = 1, OP_DELETE = 2 };

struct node {
    int32_t count;
    bool present[FANOUT];
    uint64_t keys[FANOUT];
    int64_t values[FANOUT];
    int32_t kids[FANOUT];
};

struct tree {
    struct node *nodes;
    int32_t len, cap, root;
    int64_t live;
};

struct scan {
    int64_t left, seen;
    uint64_t sum;
};

struct bytes {
    uint8_t *data;
    size_t len, cap;
};

static uint32_t crc_table[256];

static int32_t new_node(struct tree *t)
{
    if (t->len == t->cap) {
        t->cap = t->cap ? t->cap * 2 : 16;
        t->nodes = realloc(t->nodes, (size_t)t->cap * sizeof *t->nodes);
        if (!t->nodes)
            abort();
    }
    struct node *n = &t->nodes[t->len];
    *n = (struct node){0};
    for (int i = 0; i < FANOUT; i++)
        n->kids[i] = -1;
    return t->len++;
}

static void copy_slot(const struct node *from, int i, struct node *to, int j)
{
    to->keys[j] = from->keys[i];
    to->values[j] = from->values[i];
    to->present[j] = from->present[i];
}

static int lower_bound(const struct node *n, uint64_t key)
{
    int lo = 0, hi = n->count;
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (n->keys[mid] < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

static struct node *find(struct tree *t, uint64_t key, int *slot)
{
    int32_t id = t->root;
    while (id >= 0) {
        struct node *n = &t->nodes[id];
        int i = lower_bound(n, key);
        if (i < n->count && n->keys[i] == key) {
            *slot = i;
            return n->present[i] ? n : NULL;
        }
        id = n->kids[i];
    }
    return NULL;
}

static void split_child(struct tree *t, int32_t parent, int i)
{
    int32_t right_id = new_node(t);
    struct node *p = &t->nodes[parent], *left = &t->nodes[p->kids[i]], *right = &t->nodes[right_id];
    int half = MAX_KEYS / 2, moved = MAX_KEYS - half - 1;
    for (int k = 0; k < moved; k++)
        copy_slot(left, half + 1 + k, right, k);
    for (int k = 0; k <= moved; k++)
        right->kids[k] = left->kids[half + 1 + k];
    left->count = half;
    right->count = moved;
    for (int k = p->count; k > i; k--) {
        copy_slot(p, k - 1, p, k);
        p->kids[k + 1] = p->kids[k];
    }
    copy_slot(left, half, p, i);
    p->kids[i + 1] = right_id;
    p->count++;
}

static void set_slot(struct node *n, int i, uint64_t key, int64_t value)
{
    n->keys[i] = key;
    n->values[i] = value;
    n->present[i] = true;
}

static void tree_put(struct tree *t, uint64_t key, int64_t value)
{
    if (t->nodes[t->root].count == MAX_KEYS) {
        int32_t top = new_node(t);
        t->nodes[top].kids[0] = t->root;
        t->root = top;
        split_child(t, top, 0);
    }
    int32_t id = t->root;
    for (;;) {
        struct node *n = &t->nodes[id];
        int i = lower_bound(n, key);
        if (i < n->count && n->keys[i] == key) {
            t->live += !n->present[i];
            set_slot(n, i, key, value);
            return;
        }
        int32_t kid = n->kids[i];
        if (kid < 0) {
            for (int k = n->count; k > i; k--)
                copy_slot(n, k - 1, n, k);
            set_slot(n, i, key, value);
            n->count++;
            t->live++;
            return;
        }
        if (t->nodes[kid].count == MAX_KEYS)
            split_child(t, id, i);
        else
            id = kid;
    }
}

static bool tree_delete(struct tree *t, uint64_t key)
{
    int i;
    struct node *n = find(t, key, &i);
    if (!n)
        return false;
    n->present[i] = false;
    t->live--;
    return true;
}

static void tree_scan(const struct tree *t, int32_t id, uint64_t low, struct scan *s)
{
    const struct node *n = &t->nodes[id];
    for (int i = lower_bound(n, low); i <= n->count && s->left > 0; i++) {
        if (n->kids[i] >= 0)
            tree_scan(t, n->kids[i], low, s);
        if (i < n->count && s->left > 0 && n->present[i]) {
            uint64_t pair = n->keys[i] * 31 + (uint64_t)n->values[i];
            s->sum = (s->sum ^ pair) * 1099511628211u;
            s->seen++;
            s->left--;
        }
    }
}

static int tree_height(const struct tree *t)
{
    int height = 0;
    for (int32_t id = t->root; id >= 0; id = t->nodes[id].kids[0])
        height++;
    return height;
}

static uint32_t crc32(const uint8_t *data, size_t len)
{
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < len; i++)
        c = crc_table[(c ^ data[i]) & 255] ^ (c >> 8);
    return ~c;
}

static void log_word(struct bytes *log, uint64_t word, int bytes)
{
    for (int i = 0; i < bytes; i++) {
        if (log->len == log->cap) {
            log->cap = log->cap ? log->cap * 2 : 64;
            log->data = realloc(log->data, log->cap);
            if (!log->data)
                abort();
        }
        log->data[log->len++] = (uint8_t)(word >> (i * 8));
    }
}

static uint64_t read_word(const uint8_t *p, int bytes)
{
    uint64_t word = 0;
    for (int i = bytes - 1; i >= 0; i--)
        word = word << 8 | p[i];
    return word;
}

static void log_append(struct bytes *log, int op, uint64_t key, int64_t value)
{
    size_t begin = log->len;
    log_word(log, (uint64_t)op, 1);
    log_word(log, key, 8);
    log_word(log, (uint64_t)value, 8);
    log_word(log, crc32(log->data + begin, RECORD - 4), 4);
}

static int64_t recover(const struct bytes *log, struct tree *t)
{
    int64_t applied = 0;
    for (size_t at = 0; at + RECORD <= log->len; at += RECORD, applied++) {
        const uint8_t *r = log->data + at;
        if (crc32(r, RECORD - 4) != (uint32_t)read_word(r + RECORD - 4, 4))
            break;
        uint64_t key = read_word(r + 1, 8);
        if (r[0] == OP_PUT)
            tree_put(t, key, (int64_t)read_word(r + 9, 8));
        else
            tree_delete(t, key);
    }
    return applied;
}

static void report(const char *name, const struct tree *t)
{
    struct scan all = {1000000000, 0, 14695981039346656037u};
    tree_scan(t, t->root, 0, &all);
    printf("%s: live %" PRId64 " scanned %" PRId64 " nodes %d height %d sum %" PRIu64 "\n", name,
           t->live, all.seen, t->len, tree_height(t), all.sum);
}

static uint64_t next(uint64_t *rng)
{
    *rng = *rng * 6364136223846793005u + 1442695040888963407u;
    return *rng >> 33;
}

static void workload(int64_t operations, struct tree *t, struct bytes *log)
{
    uint64_t rng = 1234, range = (uint64_t)(operations / 2 + 16), sum = 0;
    int64_t hits = 0, misses = 0, deleted = 0;
    for (int64_t i = 0; i < operations; i++) {
        uint64_t roll = next(&rng) % 100;
        uint64_t key = next(&rng) % range * 11400714819323198485u;
        if (roll < 50) {
            int slot;
            const struct node *n = find(t, key, &slot);
            if (n) {
                hits++;
                sum = sum * 31 + (uint64_t)n->values[slot];
            } else {
                misses++;
            }
        } else if (roll < 85) {
            log_append(log, OP_PUT, key, i * 7);
            tree_put(t, key, i * 7);
        } else if (roll < 95) {
            log_append(log, OP_DELETE, key, 0);
            deleted += tree_delete(t, key);
        } else {
            struct scan s = {50, 0, sum};
            tree_scan(t, t->root, key, &s);
            sum = s.sum + (uint64_t)s.seen;
        }
    }
    printf("hits %" PRId64 " misses %" PRId64 " deleted %" PRId64 " sum %" PRIu64 " log %zu\n", hits,
           misses, deleted, sum, log->len);
}

static void recover_store(const char *name, const struct bytes *log)
{
    struct tree t = {0};
    new_node(&t);
    printf("applied %" PRId64 " ", recover(log, &t));
    report(name, &t);
    free(t.nodes);
}

int main(int argc, char **argv)
{
    int64_t operations = argc > 1 ? atoll(argv[1]) : 4000;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++)
            c = (c & 1) ? (c >> 1) ^ 0xedb88320u : c >> 1;
        crc_table[i] = c;
    }
    struct bytes log = {0};
    struct tree t = {0};
    new_node(&t);
    workload(operations, &t, &log);
    report("store", &t);
    recover_store("recovered", &log);
    log.data[log.len / RECORD / 2 * RECORD + 5] ^= 1;
    recover_store("damaged", &log);
    free(log.data);
    free(t.nodes);
    return 0;
}
