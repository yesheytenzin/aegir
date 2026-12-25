/* LZ77 compressor with hash chains. See bench.agr. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HASH_SIZE = 32768, WINDOW = 65535, MIN_MATCH = 4, MAX_CHAIN = 32 };

struct bytes {
    uint8_t *data;
    size_t len, cap;
};

static void push(struct bytes *b, int c)
{
    if (b->len == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 64;
        b->data = realloc(b->data, b->cap);
        if (!b->data)
            abort();
    }
    b->data[b->len++] = (uint8_t)c;
}

static uint64_t rng_state = 31;

static size_t below(uint64_t n)
{
    rng_state = rng_state * 6364136223846793005u + 1442695040888963407u;
    return (size_t)((rng_state >> 33) % n);
}

static struct bytes generate(size_t size)
{
    struct bytes letters = {0}, out = {0};
    size_t starts[1025];
    for (int w = 0; w < 1024; w++) {
        starts[w] = letters.len;
        size_t n = 3 + below(8);
        for (size_t i = 0; i < n; i++)
            push(&letters, 'a' + (int)below(26));
        push(&letters, ' ');
    }
    starts[1024] = letters.len;
    while (out.len < size) {
        size_t kind = below(100);
        if (kind < 2 && out.len > 1000) {
            size_t from = out.len - 1 - below(900);
            size_t n = 20 + below(200);
            for (size_t i = 0; i < n; i++)
                push(&out, out.data[from + i]);
        } else if (kind < 4) {
            for (int i = 0; i < 24; i++)
                push(&out, (int)below(256));
        } else {
            size_t a = below(32);
            size_t word = a * below(32);
            for (size_t i = starts[word]; i < starts[word + 1]; i++)
                push(&out, letters.data[i]);
        }
    }
    free(letters.data);
    return out;
}

static uint32_t hash4(const uint8_t *p)
{
    uint32_t word = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
    return word * 2654435761u >> 17;
}

static void put_length(struct bytes *out, size_t extra)
{
    for (; extra >= 255; extra -= 255)
        push(out, 255);
    push(out, (int)extra);
}

static void put_sequence(struct bytes *out, const uint8_t *src, size_t begin, size_t end,
                         size_t offset, size_t length)
{
    size_t literals = end - begin, extra = length > 0 ? length - MIN_MATCH : 0;
    size_t high = literals < 15 ? literals : 15, low = extra < 15 ? extra : 15;
    push(out, (int)(high * 16 + low));
    if (high == 15)
        put_length(out, literals - 15);
    for (size_t i = begin; i < end; i++)
        push(out, src[i]);
    if (length > 0) {
        push(out, (int)(offset & 255));
        push(out, (int)(offset >> 8));
        if (low == 15)
            put_length(out, extra - 15);
    }
}

static struct bytes compress(const uint8_t *src, size_t len)
{
    struct bytes out = {0};
    int32_t *head = malloc(HASH_SIZE * sizeof *head);
    int32_t *prev = malloc((WINDOW + 1) * sizeof *prev);
    if (!head || !prev)
        abort();
    memset(head, -1, HASH_SIZE * sizeof *head);
    memset(prev, -1, (WINDOW + 1) * sizeof *prev);
    int64_t n = (int64_t)len, limit = n - MIN_MATCH, anchor = 0, pos = 0;
    while (pos <= limit) {
        int64_t candidate = head[hash4(src + pos)], best = 0, best_at = 0;
        for (int tries = MAX_CHAIN; candidate >= 0 && pos - candidate <= WINDOW && tries > 0; tries--) {
            if (pos + best < n && src[candidate + best] == src[pos + best]) {
                int64_t m = 0;
                while (pos + m < n && src[candidate + m] == src[pos + m])
                    m++;
                if (m > best) {
                    best = m;
                    best_at = candidate;
                }
            }
            candidate = prev[candidate & WINDOW];
        }
        int64_t step = 1;
        if (best >= MIN_MATCH) {
            put_sequence(&out, src, (size_t)anchor, (size_t)pos, (size_t)(pos - best_at), (size_t)best);
            step = best;
            anchor = pos + best;
        }
        for (int64_t stop = pos + step; pos < stop; pos++) {
            if (pos <= limit) {
                uint32_t slot = hash4(src + pos);
                prev[pos & WINDOW] = head[slot];
                head[slot] = (int32_t)pos;
            }
        }
    }
    put_sequence(&out, src, (size_t)anchor, len, 0, 0);
    free(head);
    free(prev);
    return out;
}

struct reader {
    const struct bytes *src;
    size_t pos;
};

static size_t read_byte(struct reader *r)
{
    if (r->pos >= r->src->len)
        abort();
    return r->src->data[r->pos++];
}

static size_t read_length(struct reader *r, size_t base)
{
    size_t total = base, b = base < 15 ? 0 : 255;
    while (b == 255) {
        b = read_byte(r);
        total += b;
    }
    return total;
}

static struct bytes decompress(const struct bytes *src)
{
    struct bytes out = {0};
    struct reader r = {src, 0};
    while (r.pos < src->len) {
        size_t token = read_byte(&r);
        size_t literals = read_length(&r, token >> 4);
        for (size_t i = 0; i < literals; i++)
            push(&out, (int)read_byte(&r));
        if (r.pos >= src->len)
            break;
        size_t offset = read_byte(&r);
        offset += read_byte(&r) << 8;
        size_t length = read_length(&r, token & 15) + MIN_MATCH;
        if (offset > out.len)
            abort();
        size_t from = out.len - offset;
        for (size_t i = 0; i < length; i++)
            push(&out, out.data[from + i]);
    }
    return out;
}

static uint64_t fnv(const struct bytes *b)
{
    uint64_t h = 14695981039346656037u;
    for (size_t i = 0; i < b->len; i++)
        h = (h ^ b->data[i]) * 1099511628211u;
    return h;
}

int main(int argc, char **argv)
{
    struct bytes src = generate((argc > 1 ? (size_t)atoll(argv[1]) : 32) * 1024);
    struct bytes packed = compress(src.data, src.len);
    struct bytes back = decompress(&packed);
    int same = src.len == back.len && memcmp(src.data, back.data, src.len) == 0;
    printf("input %zu packed %zu hash %llu\n", src.len, packed.len, (unsigned long long)fnv(&packed));
    printf("round trip %s\n", same ? "true" : "false");
    free(src.data);
    free(packed.data);
    free(back.data);
    return 0;
}
