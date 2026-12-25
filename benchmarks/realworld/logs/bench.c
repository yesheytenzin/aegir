/* Web server log analyser. See bench.agr. C has no standard hash map, so this
 * version carries a small open-addressing one. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct str {
    const char *ptr;
    size_t len;
};

struct slot {
    struct str key;
    int64_t value;
    bool used;
};

struct map {
    struct slot *slots;
    size_t cap, len;
};

struct entry {
    struct str client, method, path;
    int64_t hour, status, bytes, micros;
};

struct cursor {
    struct str line;
    size_t pos;
    const char *failed;
};

static void *check(void *p)
{
    if (!p)
        abort();
    return p;
}

static struct slot *find(struct slot *slots, size_t cap, struct str key)
{
    uint64_t h = 14695981039346656037u;
    for (size_t i = 0; i < key.len; i++)
        h = (h ^ (uint8_t)key.ptr[i]) * 1099511628211u;
    size_t i = (h ^ h >> 32) & (cap - 1);
    while (slots[i].used &&
           (slots[i].key.len != key.len || memcmp(slots[i].key.ptr, key.ptr, key.len) != 0))
        i = (i + 1) & (cap - 1);
    return &slots[i];
}

static void add(struct map *m, struct str key, int64_t amount)
{
    if (m->len * 4 >= m->cap * 3) {
        size_t cap = m->cap ? m->cap * 2 : 16;
        struct slot *slots = check(calloc(cap, sizeof *slots));
        for (size_t i = 0; i < m->cap; i++)
            if (m->slots[i].used)
                *find(slots, cap, m->slots[i].key) = m->slots[i];
        free(m->slots);
        m->slots = slots;
        m->cap = cap;
    }
    struct slot *s = find(m->slots, m->cap, key);
    if (!s->used) {
        *s = (struct slot){key, 0, true};
        m->len++;
    }
    s->value += amount;
}

static uint64_t rng_state = 99;

static uint64_t below(uint64_t n)
{
    rng_state = rng_state * 6364136223846793005u + 1442695040888963407u;
    return (rng_state >> 33) % n;
}

static void make_path(char *out, size_t cap)
{
    uint64_t kind = below(10);
    if (kind < 4)
        snprintf(out, cap, "/api/v1/users/%" PRIu64, below(20));
    else if (kind < 7)
        snprintf(out, cap, "/static/img/banner-%" PRIu64 ".png", below(25));
    else if (kind < 9)
        snprintf(out, cap, "/docs/chapter%" PRIu64 "/index.html", below(12));
    else
        snprintf(out, cap, "/healthz");
}

static struct str make_line(void)
{
    char line[256], path[64];
    uint64_t c = below(20);
    uint64_t client = c * c + below(40);
    uint64_t hour = below(24);
    uint64_t minute = below(60);
    const char *method = below(5) == 0 ? "POST" : "GET";
    make_path(path, sizeof path);
    uint64_t roll = below(100);
    int status = roll < 3 ? 500 : roll < 10 ? 404 : roll < 20 ? 304 : 200;
    uint64_t bytes = below(50000);
    uint64_t micros = 100 + below(90000);
    int n;
    if (below(500) == 0)
        n = snprintf(line, sizeof line, "10.0.%" PRIu64 ".%" PRIu64 " corrupt line", client / 256,
                     client % 256);
    else
        n = snprintf(line, sizeof line,
                     "10.0.%" PRIu64 ".%" PRIu64 " [2026-05-14T%02" PRIu64 ":%02" PRIu64
                     ":00Z] \"%s %s HTTP/1.1\" %d %" PRIu64 " %" PRIu64,
                     client / 256, client % 256, hour, minute, method, path, status, bytes, micros);
    char *copy = check(malloc((size_t)n + 1));
    memcpy(copy, line, (size_t)n + 1);
    return (struct str){copy, (size_t)n};
}

static struct str take_until(struct cursor *c, char stop, const char *field)
{
    size_t begin = c->pos;
    if (c->failed)
        return (struct str){"", 0};
    for (; c->pos < c->line.len; c->pos++) {
        if (c->line.ptr[c->pos] == stop) {
            struct str part = {c->line.ptr + begin, c->pos - begin};
            c->pos++;
            return part;
        }
    }
    c->failed = field;
    return (struct str){"", 0};
}

static int64_t number(struct cursor *c, struct str text, const char *field)
{
    int64_t v = 0;
    if (c->failed)
        return 0;
    if (text.len == 0)
        c->failed = field;
    for (size_t i = 0; i < text.len; i++) {
        int d = text.ptr[i] - '0';
        if (d < 0 || d > 9 || v > (INT64_MAX - d) / 10) {
            c->failed = field;
            return 0;
        }
        v = v * 10 + d;
    }
    return v;
}

static const char *parse_line(struct str line, struct entry *e)
{
    struct cursor c = {line, 0, NULL};
    e->client = take_until(&c, ' ', "client");
    take_until(&c, 'T', "date");
    e->hour = number(&c, take_until(&c, ':', "hour"), "hour");
    take_until(&c, '"', "time");
    e->method = take_until(&c, ' ', "method");
    e->path = take_until(&c, ' ', "path");
    take_until(&c, ' ', "protocol");
    e->status = number(&c, take_until(&c, ' ', "status"), "status");
    e->bytes = number(&c, take_until(&c, ' ', "bytes"), "bytes");
    e->micros = number(&c, (struct str){line.ptr + c.pos, line.len - c.pos}, "micros");
    return c.failed;
}

static int by_rank(const void *pa, const void *pb)
{
    const struct slot *a = pa, *b = pb;
    if (a->value != b->value)
        return a->value > b->value ? -1 : 1;
    size_t n = a->key.len < b->key.len ? a->key.len : b->key.len;
    int c = memcmp(a->key.ptr, b->key.ptr, n);
    return c ? c : (a->key.len > b->key.len) - (a->key.len < b->key.len);
}

static void print_top(const char *title, const struct map *m, size_t limit)
{
    struct slot *order = check(malloc((m->len + 1) * sizeof *order));
    size_t n = 0;
    for (size_t i = 0; i < m->cap; i++)
        if (m->slots[i].used)
            order[n++] = m->slots[i];
    qsort(order, n, sizeof *order, by_rank);
    printf("%s (%zu)\n", title, n);
    for (size_t i = 0; i < limit && i < n; i++)
        printf("  %12" PRId64 " %.*s\n", order[i].value, (int)order[i].key.len, order[i].key.ptr);
    free(order);
}

int main(int argc, char **argv)
{
    size_t count = argc > 1 ? (size_t)atoll(argv[1]) : 2000;
    struct str *lines = check(malloc((count + 1) * sizeof *lines));
    for (size_t i = 0; i < count; i++)
        lines[i] = make_line();
    struct map hits = {0}, volume = {0}, clients = {0}, errors = {0};
    int64_t statuses[600] = {0}, hours[24] = {0};
    int64_t posts = 0, slowest = 0, micros = 0;
    for (size_t i = 0; i < count; i++) {
        struct entry e;
        const char *failed = parse_line(lines[i], &e);
        if (failed) {
            add(&errors, (struct str){failed, strlen(failed)}, 1);
            continue;
        }
        add(&hits, e.path, 1);
        add(&volume, e.path, e.bytes);
        add(&clients, e.client, 1);
        if (e.status < 600)
            statuses[e.status]++;
        if (e.hour < 24)
            hours[e.hour]++;
        micros += e.micros;
        if (e.micros > slowest)
            slowest = e.micros;
        if (e.method.len == 4 && memcmp(e.method.ptr, "POST", 4) == 0)
            posts++;
    }
    print_top("hits", &hits, 8);
    print_top("bytes", &volume, 5);
    print_top("clients", &clients, 8);
    print_top("rejected", &errors, 5);
    for (int s = 0; s < 600; s++)
        if (statuses[s] > 0)
            printf("status %d %" PRId64 "\n", s, statuses[s]);
    int peak = 0;
    for (int h = 1; h < 24; h++)
        if (hours[h] > hours[peak])
            peak = h;
    printf("posts %" PRId64 " slowest %" PRId64 " total %" PRId64 " peak %d %" PRId64 "\n", posts,
           slowest, micros, peak, hours[peak]);
    for (size_t i = 0; i < count; i++)
        free((char *)lines[i].ptr);
    free(lines);
    free(hits.slots);
    free(volume.slots);
    free(clients.slots);
    free(errors.slots);
    return 0;
}
