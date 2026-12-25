/* JSON parser, validator and serializer. See bench.agr. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum kind { K_NULL, K_FALSE, K_TRUE, K_NUMBER, K_STRING, K_ARRAY, K_OBJECT };
enum error { E_NONE, E_EOF, E_BYTE, E_ESCAPE, E_NUMBER, E_DEEP, E_TRAILING };
#define MAX_DEPTH 64

struct node {
    int32_t kind, first, next, start, len;
};

struct bytes {
    uint8_t *data;
    size_t len, cap;
};

struct parser {
    const struct bytes *src;
    size_t pos;
    struct node *nodes;
    size_t nnodes, cap;
    struct bytes text;
    enum error err;
    size_t err_pos;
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

static void push_str(struct bytes *b, const char *s)
{
    while (*s)
        push(b, *s++);
}

static int32_t add_node(struct parser *p, enum kind kind)
{
    if (p->nnodes == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 64;
        p->nodes = realloc(p->nodes, p->cap * sizeof *p->nodes);
        if (!p->nodes)
            abort();
    }
    p->nodes[p->nnodes] = (struct node){(int32_t)kind, -1, -1, (int32_t)p->text.len, 0};
    return (int32_t)p->nnodes++;
}

static int peek(const struct parser *p) { return p->pos < p->src->len ? p->src->data[p->pos] : -1; }

static void skip_ws(struct parser *p)
{
    int c;
    while ((c = peek(p)) == ' ' || c == '\n' || c == '\r' || c == '\t')
        p->pos++;
}

static int32_t fail(struct parser *p, enum error e, size_t pos)
{
    p->err = e;
    p->err_pos = pos;
    return -1;
}

static int32_t unexpected(struct parser *p) { return fail(p, peek(p) < 0 ? E_EOF : E_BYTE, p->pos); }

static int32_t parse_word(struct parser *p, const char *word, enum kind kind)
{
    for (; *word; word++) {
        if (peek(p) != *word)
            return unexpected(p);
        p->pos++;
    }
    return add_node(p, kind);
}

static bool is_digit(int c) { return c >= '0' && c <= '9'; }

static size_t digits(struct parser *p)
{
    size_t from = p->pos;
    while (is_digit(peek(p)))
        p->pos++;
    return p->pos - from;
}

static int32_t parse_number(struct parser *p)
{
    size_t begin = p->pos;
    if (peek(p) == '-')
        p->pos++;
    int lead = peek(p);
    size_t n = digits(p);
    if (n == 0 || (lead == '0' && n > 1))
        return fail(p, E_NUMBER, begin);
    if (peek(p) == '.') {
        p->pos++;
        if (digits(p) == 0)
            return fail(p, E_NUMBER, begin);
    }
    if (peek(p) == 'e' || peek(p) == 'E') {
        p->pos++;
        if (peek(p) == '+' || peek(p) == '-')
            p->pos++;
        if (digits(p) == 0)
            return fail(p, E_NUMBER, begin);
    }
    int32_t id = add_node(p, K_NUMBER);
    for (size_t i = begin; i < p->pos; i++)
        push(&p->text, p->src->data[i]);
    p->nodes[id].len = (int32_t)(p->pos - begin);
    return id;
}

static int hex_value(int c)
{
    if (is_digit(c))
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static void push_utf8(struct bytes *b, int cp)
{
    if (cp < 0x80) {
        push(b, cp);
    } else if (cp < 0x800) {
        push(b, 0xc0 | cp >> 6);
        push(b, 0x80 | (cp & 63));
    } else {
        push(b, 0xe0 | cp >> 12);
        push(b, 0x80 | (cp >> 6 & 63));
        push(b, 0x80 | (cp & 63));
    }
}

static int32_t parse_escape(struct parser *p)
{
    size_t begin = p->pos++;
    int c = peek(p), plain = -1;
    p->pos++;
    switch (c) {
    case '"':
    case '\\':
    case '/': plain = c; break;
    case 'n': plain = 10; break;
    case 't': plain = 9; break;
    case 'r': plain = 13; break;
    case 'b': plain = 8; break;
    case 'f': plain = 12; break;
    case 'u':
        plain = 0;
        for (int i = 0; i < 4; i++) {
            int h = hex_value(peek(p));
            if (h < 0)
                return fail(p, E_ESCAPE, begin);
            plain = plain * 16 + h;
            p->pos++;
        }
        break;
    default: return fail(p, E_ESCAPE, begin);
    }
    push_utf8(&p->text, plain);
    return plain;
}

static int32_t parse_string(struct parser *p)
{
    if (peek(p) != '"')
        return unexpected(p);
    p->pos++;
    int32_t id = add_node(p, K_STRING);
    for (;;) {
        int c = peek(p);
        if (c == '"')
            break;
        if (c < 32)
            return unexpected(p);
        if (c == '\\') {
            if (parse_escape(p) < 0)
                return -1;
        } else {
            push(&p->text, c);
            p->pos++;
        }
    }
    p->pos++;
    p->nodes[id].len = (int32_t)p->text.len - p->nodes[id].start;
    return id;
}

static int32_t link_child(struct parser *p, int32_t parent, int32_t last, int32_t child)
{
    if (last < 0)
        p->nodes[parent].first = child;
    else
        p->nodes[last].next = child;
    return child;
}

static int32_t parse_value(struct parser *p, int depth);

static int32_t parse_array(struct parser *p, int depth)
{
    int32_t id = add_node(p, K_ARRAY), last = -1;
    p->pos++;
    skip_ws(p);
    if (peek(p) == ']') {
        p->pos++;
        return id;
    }
    for (;;) {
        int32_t child = parse_value(p, depth + 1);
        if (child < 0)
            return -1;
        last = link_child(p, id, last, child);
        skip_ws(p);
        int c = peek(p);
        if (c != ',' && c != ']')
            return unexpected(p);
        p->pos++;
        if (c == ']')
            return id;
    }
}

static int32_t parse_object(struct parser *p, int depth)
{
    int32_t id = add_node(p, K_OBJECT), last = -1;
    p->pos++;
    skip_ws(p);
    if (peek(p) == '}') {
        p->pos++;
        return id;
    }
    for (;;) {
        skip_ws(p);
        int32_t key = parse_string(p);
        if (key < 0)
            return -1;
        last = link_child(p, id, last, key);
        skip_ws(p);
        if (peek(p) != ':')
            return unexpected(p);
        p->pos++;
        int32_t value = parse_value(p, depth + 1);
        if (value < 0)
            return -1;
        last = link_child(p, id, last, value);
        skip_ws(p);
        int c = peek(p);
        if (c != ',' && c != '}')
            return unexpected(p);
        p->pos++;
        if (c == '}')
            return id;
    }
}

static int32_t parse_value(struct parser *p, int depth)
{
    if (depth > MAX_DEPTH)
        return fail(p, E_DEEP, p->pos);
    skip_ws(p);
    int c = peek(p);
    switch (c) {
    case '{': return parse_object(p, depth);
    case '[': return parse_array(p, depth);
    case '"': return parse_string(p);
    case 't': return parse_word(p, "true", K_TRUE);
    case 'f': return parse_word(p, "false", K_FALSE);
    case 'n': return parse_word(p, "null", K_NULL);
    default:
        if (c == '-' || is_digit(c))
            return parse_number(p);
        return unexpected(p);
    }
}

static int32_t parse_document(struct parser *p)
{
    int32_t root = parse_value(p, 0);
    if (root < 0)
        return -1;
    skip_ws(p);
    return peek(p) >= 0 ? fail(p, E_TRAILING, p->pos) : root;
}

static void write_value(const struct parser *p, int32_t id, struct bytes *out)
{
    const struct node *n = &p->nodes[id];
    const uint8_t *text = p->text.data + n->start;
    switch (n->kind) {
    case K_STRING:
        push(out, '"');
        for (int32_t i = 0; i < n->len; i++) {
            int c = text[i];
            if (c == '"' || c == '\\') {
                push(out, '\\');
                push(out, c);
            } else if (c == '\n') {
                push_str(out, "\\n");
            } else if (c == '\t') {
                push_str(out, "\\t");
            } else if (c < 32) {
                push_str(out, "\\u00");
                push(out, "0123456789abcdef"[c >> 4]);
                push(out, "0123456789abcdef"[c & 15]);
            } else {
                push(out, c);
            }
        }
        push(out, '"');
        break;
    case K_NUMBER:
        for (int32_t i = 0; i < n->len; i++)
            push(out, text[i]);
        break;
    case K_ARRAY:
    case K_OBJECT: {
        bool object = n->kind == K_OBJECT;
        int count = 0;
        push(out, object ? '{' : '[');
        for (int32_t c = n->first; c >= 0; c = p->nodes[c].next, count++) {
            if (count > 0)
                push(out, object && count % 2 == 1 ? ':' : ',');
            write_value(p, c, out);
        }
        push(out, object ? '}' : ']');
        break;
    }
    case K_TRUE: push_str(out, "true"); break;
    case K_FALSE: push_str(out, "false"); break;
    default: push_str(out, "null"); break;
    }
}

static void push_int(struct bytes *b, int64_t v)
{
    if (v >= 10)
        push_int(b, v / 10);
    push(b, '0' + (int)(v % 10));
}

static uint64_t rng_state = 7;

static int64_t below(uint64_t n)
{
    rng_state = rng_state * 6364136223846793005u + 1442695040888963407u;
    return (int64_t)((rng_state >> 33) % n);
}

static void generate(struct bytes *out, int64_t records)
{
    static const char *const flags[] = {"true", "false", "null"};
    push_str(out, "[\n");
    for (int64_t i = 0; i < records; i++) {
        if (i > 0)
            push_str(out, ",\n");
        push_str(out, "  {\"id\": ");
        push_int(out, i);
        push_str(out, ", \"name\": \"user-");
        push_int(out, below(100000));
        push_str(out, "\", \"bio\": \"likes \\\"tea\\\"\\n\\u00e9t\\u00E9 \\u20ac\\t");
        for (int64_t w = below(8); w > 0; w--)
            push_str(out, "lorem ipsum ");
        push_str(out, "\\\\\", \"score\": -");
        push_int(out, below(1000));
        push_str(out, ".");
        push_int(out, below(1000));
        push_str(out, "e-3, \"active\": ");
        push_str(out, flags[below(3)]);
        push_str(out, ", \"tags\": [");
        int64_t tags = below(5);
        for (int64_t t = 0; t < tags; t++) {
            if (t > 0)
                push_str(out, ", ");
            push_int(out, below(1000000));
        }
        push_str(out, "], \"geo\": {\"lat\": 27.4, \"lon\": {\"deg\": 89, \"min\": []}, \"x\": {}}}");
    }
    push_str(out, "\n]\n");
}

static uint64_t fnv(const struct bytes *b)
{
    uint64_t h = 14695981039346656037u;
    for (size_t i = 0; i < b->len; i++)
        h = (h ^ b->data[i]) * 1099511628211u;
    return h;
}

static void round_trip(const struct bytes *src, struct bytes *out)
{
    struct parser p = {.src = src};
    int32_t root = parse_document(&p);
    if (root >= 0) {
        write_value(&p, root, out);
        printf("ok nodes %zu text %zu out %zu hash %llu\n", p.nnodes, p.text.len, out->len,
               (unsigned long long)fnv(out));
    } else {
        switch (p.err) {
        case E_EOF: printf("unexpected end at %zu\n", p.err_pos); break;
        case E_BYTE: printf("unexpected byte %d at %zu\n", src->data[p.err_pos], p.err_pos); break;
        case E_ESCAPE: printf("bad escape at %zu\n", p.err_pos); break;
        case E_NUMBER: printf("bad number at %zu\n", p.err_pos); break;
        case E_DEEP: printf("nested too deeply at %zu\n", p.err_pos); break;
        default: printf("trailing data at %zu\n", p.err_pos); break;
        }
    }
    free(p.nodes);
    free(p.text.data);
}

static void reject(const char *text)
{
    struct bytes src = {0}, out = {0};
    push_str(&src, text);
    round_trip(&src, &out);
    free(src.data);
    free(out.data);
}

int main(int argc, char **argv)
{
    struct bytes src = {0}, once = {0}, twice = {0};
    generate(&src, argc > 1 ? atoll(argv[1]) : 100);
    printf("%zu\n", src.len);
    round_trip(&src, &once);
    round_trip(&once, &twice);
    puts(fnv(&once) == fnv(&twice) ? "true" : "false");
    free(src.data);
    free(once.data);
    free(twice.data);
    reject("{\"a\": [1, 2, }");
    reject("[1, 2");
    reject("[01]");
    reject("[1.]");
    reject("\"bad \\q\"");
    reject("{\"a\" 1}");
    reject("[tru]");
    reject("[] x");
    char deep[101];
    memset(deep, '[', 100);
    deep[100] = 0;
    reject(deep);
    return 0;
}
