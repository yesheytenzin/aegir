/* HTTP/1.1 request parser, trie router and handlers. See bench.agr. */
#include <inttypes.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_HEADERS = 32, MAX_PARAMS = 8, MAX_NODES = 64, TEXT = 1024 };

enum error { OK, BAD_REQUEST_LINE, BAD_VERSION, BAD_HEADER, BAD_LENGTH, BAD_ESCAPE };

struct str {
    const char *p;
    size_t len;
};

#define S(lit) ((struct str){lit, sizeof(lit) - 1})
#define ARG(s) (int)(s).len, (s).p
#define NOT_FOUND SIZE_MAX

struct header {
    struct str name, value;
};

struct request {
    struct str text, method, path, query, body;
    size_t pos, nheaders;
    struct header headers[MAX_HEADERS];
};

struct params {
    struct str items[MAX_PARAMS];
    size_t len;
};

enum kind { LITERAL, PARAM, REST };

struct node {
    struct str segment;
    enum kind kind;
    int child, sibling, route;
};

struct router {
    struct node nodes[MAX_NODES];
    int len;
};

struct reply {
    int status;
    const char *kind;
    char body[TEXT];
};

static uint64_t rng = 8080;

static int64_t below(int64_t n)
{
    rng = rng * 6364136223846793005u + 1442695040888963407u;
    return (int64_t)(rng >> 33) % n;
}

static struct str slice(struct str s, size_t begin, size_t len)
{
    return (struct str){s.p + begin, len};
}

static struct str tail(struct str s, size_t from)
{
    return slice(s, from, s.len - from);
}

static bool equal(struct str a, struct str b)
{
    return a.len == b.len && memcmp(a.p, b.p, a.len) == 0;
}

static bool ends_with(struct str s, struct str suffix)
{
    return s.len >= suffix.len && equal(tail(s, s.len - suffix.len), suffix);
}

static size_t find_from(struct str s, char ch, size_t from)
{
    const char *hit = from < s.len ? memchr(s.p + from, ch, s.len - from) : NULL;
    return hit ? (size_t)(hit - s.p) : NOT_FOUND;
}

static int64_t parse_number(struct str s, int64_t fallback)
{
    size_t i = s.len > 0 && s.p[0] == '-';
    int64_t v = 0;
    if (i == s.len)
        return fallback;
    for (; i < s.len; i++) {
        if (s.p[i] < '0' || s.p[i] > '9')
            return fallback;
        v = v * 10 + (s.p[i] - '0');
    }
    return s.p[0] == '-' ? -v : v;
}

static int make_target(char *out, size_t cap)
{
    int64_t id = below(5000), kind = below(12);
    if (kind < 3)
        return snprintf(out, cap, "/api/users/%" PRId64, id);
    if (kind < 5)
        return snprintf(out, cap, "/api/users/%" PRId64 "/posts/%" PRId64, id, below(40));
    if (kind < 8) {
        const char *escape = below(30) == 0 ? "%G1" : "%C3%A9";
        return snprintf(out, cap, "/api/search?q=caf%s+number%%20%" PRId64 "&page=%" PRId64 "&sort=asc",
                        escape, id, below(9));
    }
    if (kind < 10) {
        if (id % 2 == 0)
            return snprintf(out, cap, "/static/css/theme-%" PRId64 "/main.css?v=%" PRId64, id % 10, id);
        return snprintf(out, cap, "/static/js/app.%" PRId64 ".js", id % 100);
    }
    if (kind == 10)
        return snprintf(out, cap, "/health");
    return snprintf(out, cap, "/unknown/%" PRId64, id);
}

static struct str make_request(char *out, size_t cap)
{
    int64_t roll = below(100);
    const char *version = roll == 0 ? "HTTP/3" : "HTTP/1.1";
    const char *host = roll == 1 ? "Host shop.example.com\r\n"
                                 : "Host: shop.example.com\r\nUser-Agent: load/1.0 (x86_64)\r\nAccept: */*\r\n";
    char order[64], cookie[64] = "", tag[64] = "", target[128];
    int n;
    if (roll < 20) {
        int64_t sku = below(900), quantity = below(12);
        int len = roll < 4 ? snprintf(order, sizeof order, "sku=missing")
                           : snprintf(order, sizeof order, "sku=A-%" PRId64 "&qty=%" PRId64 "&note=gift", sku, quantity);
        n = snprintf(out, cap, "POST /api/orders %s\r\n%scontent-length: %d\r\n\r\n%s", version, host,
                     roll == 5 ? len + 7 : len, order);
        return (struct str){out, (size_t)n};
    }
    if (roll % 3 == 0)
        snprintf(cookie, sizeof cookie, "Cookie: theme=dark; session=s%" PRId64 "\r\n", below(10000));
    if (roll < 26) {
        n = snprintf(out, cap, "DELETE /api/users/%" PRId64 " %s\r\n%s%s\r\n", below(5000), version, host, cookie);
    } else if (roll == 26) {
        n = snprintf(out, cap, "GET\r\n%s\r\n", host);
    } else {
        if (roll % 5 == 0)
            snprintf(tag, sizeof tag, "If-None-Match: \"%" PRId64 "\"\r\n", roll);
        make_target(target, sizeof target);
        n = snprintf(out, cap, "GET %s %s\r\n%s%s%s\r\n", target, version, host, tag, cookie);
    }
    return (struct str){out, (size_t)n};
}

static bool next_line(struct request *r, struct str *line)
{
    size_t end = find_from(r->text, '\r', r->pos);
    if (end == NOT_FOUND || end + 1 >= r->text.len || r->text.p[end + 1] != '\n')
        return false;
    *line = slice(r->text, r->pos, end - r->pos);
    r->pos = end + 2;
    return true;
}

static enum error parse_request_line(struct request *r)
{
    struct str line;
    if (!next_line(r, &line))
        return BAD_REQUEST_LINE;
    size_t first = find_from(line, ' ', 0);
    if (first == NOT_FOUND || first < 1)
        return BAD_REQUEST_LINE;
    size_t second = find_from(line, ' ', first + 1);
    if (second == NOT_FOUND || line.p[first + 1] != '/')
        return BAD_REQUEST_LINE;
    if (!equal(tail(line, second + 1), S("HTTP/1.1")))
        return BAD_VERSION;
    r->method = slice(line, 0, first);
    struct str target = slice(line, first + 1, second - first - 1);
    size_t mark = find_from(target, '?', 0);
    r->path = mark == NOT_FOUND ? target : slice(target, 0, mark);
    r->query = mark == NOT_FOUND ? S("") : tail(target, mark + 1);
    return OK;
}

static struct str trim(struct str s)
{
    while (s.len > 0 && (s.p[0] == ' ' || s.p[0] == '\t'))
        s = tail(s, 1);
    while (s.len > 0 && (s.p[s.len - 1] == ' ' || s.p[s.len - 1] == '\t'))
        s.len--;
    return s;
}

static enum error parse_headers(struct request *r)
{
    struct str line;
    r->nheaders = 0;
    for (;;) {
        if (!next_line(r, &line))
            return BAD_HEADER;
        if (line.len == 0)
            return OK;
        size_t colon = find_from(line, ':', 0);
        if (colon == NOT_FOUND || colon < 1 || r->nheaders == MAX_HEADERS)
            return BAD_HEADER;
        r->headers[r->nheaders++] = (struct header){slice(line, 0, colon), trim(tail(line, colon + 1))};
    }
}

static int lower(int c)
{
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static bool same_ignoring_case(struct str a, struct str b)
{
    if (a.len != b.len)
        return false;
    for (size_t i = 0; i < a.len; i++)
        if (lower(a.p[i]) != lower(b.p[i]))
            return false;
    return true;
}

static const struct str *header(const struct request *r, struct str name)
{
    for (size_t i = 0; i < r->nheaders; i++)
        if (same_ignoring_case(r->headers[i].name, name))
            return &r->headers[i].value;
    return NULL;
}

static enum error parse(struct request *r)
{
    enum error e = parse_request_line(r);
    if (e == OK)
        e = parse_headers(r);
    if (e != OK)
        return e;
    struct str rest = tail(r->text, r->pos);
    const struct str *length = header(r, S("Content-Length"));
    if ((length ? parse_number(*length, -1) : 0) != (int64_t)rest.len)
        return BAD_LENGTH;
    r->body = rest;
    return OK;
}

static bool form_value(struct str form, struct str key, struct str *value)
{
    for (size_t begin = 0; begin < form.len;) {
        size_t end = find_from(form, '&', begin), equals = find_from(form, '=', begin);
        if (end == NOT_FOUND)
            end = form.len;
        if (equals < end && equal(slice(form, begin, equals - begin), key)) {
            *value = slice(form, equals + 1, end - equals - 1);
            return true;
        }
        begin = end + 1;
    }
    *value = S("");
    return false;
}

static int hex_digit(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    c = lower(c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

static bool decoded_sum(struct str s, int64_t *sum)
{
    *sum = 0;
    for (size_t i = 0; i < s.len; i++) {
        int c = (unsigned char)s.p[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%') {
            if (i + 2 >= s.len)
                return false;
            int high = hex_digit(s.p[i + 1]), low = hex_digit(s.p[i + 2]);
            if (high < 0 || low < 0)
                return false;
            c = high * 16 + low;
            i += 2;
        }
        *sum = (*sum * 33 + c) % 1000003;
    }
    return true;
}

static int add_node(struct router *t, int parent, struct str segment)
{
    int *link = parent >= 0 ? &t->nodes[parent].child : NULL;
    while (link && *link >= 0) {
        if (equal(t->nodes[*link].segment, segment))
            return *link;
        link = &t->nodes[*link].sibling;
    }
    if (t->len == MAX_NODES)
        abort();
    enum kind kind = segment.len && segment.p[0] == ':' ? PARAM : segment.len && segment.p[0] == '*' ? REST : LITERAL;
    t->nodes[t->len] = (struct node){segment, kind, -1, -1, -1};
    if (link)
        *link = t->len;
    return t->len++;
}

static void add_route(struct router *t, struct str method, struct str path, int route)
{
    int node = add_node(t, 0, method);
    for (size_t begin = 1; begin <= path.len;) {
        size_t end = find_from(path, '/', begin);
        if (end == NOT_FOUND)
            end = path.len;
        node = add_node(t, node, slice(path, begin, end - begin));
        begin = end + 1;
    }
    t->nodes[node].route = route;
}

static int find_route(const struct router *t, int parent, struct str path, size_t begin, struct params *params)
{
    if (begin > path.len)
        return t->nodes[parent].route;
    size_t end = find_from(path, '/', begin);
    if (end == NOT_FOUND)
        end = path.len;
    struct str segment = slice(path, begin, end - begin);
    for (int n = t->nodes[parent].child; n >= 0; n = t->nodes[n].sibling) {
        const struct node *node = &t->nodes[n];
        if (node->kind != LITERAL && params->len == MAX_PARAMS)
            return -1;
        if (node->kind == REST) {
            params->items[params->len++] = tail(path, begin);
            return node->route;
        }
        if (node->kind == PARAM || equal(node->segment, segment)) {
            size_t saved = params->len;
            if (node->kind == PARAM)
                params->items[params->len++] = segment;
            int found = find_route(t, n, path, end + 1, params);
            if (found >= 0)
                return found;
            params->len = saved;
        }
    }
    return -1;
}

static int lookup(const struct router *t, const struct request *r, struct params *params)
{
    params->len = 0;
    for (int n = t->nodes[0].child; n >= 0; n = t->nodes[n].sibling)
        if (equal(t->nodes[n].segment, r->method))
            return find_route(t, n, r->path, 1, params);
    return -1;
}

__attribute__((format(printf, 3, 4)))
static void reply(struct reply *out, int status, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    out->status = status;
    out->kind = "application/json";
    vsnprintf(out->body, sizeof out->body, format, args);
    va_end(args);
}

static void reject(struct reply *out, enum error e)
{
    static const char *const reasons[] = {"", "bad request line", "", "bad header", "bad length", "bad escape"};
    if (e == BAD_VERSION)
        reply(out, 505, "{\"error\":\"version not supported\"}");
    else
        reply(out, 400, "{\"error\":\"%s\"}", reasons[e]);
}

static const char *content_type(struct str path)
{
    return ends_with(path, S(".css"))  ? "text/css"
           : ends_with(path, S(".js")) ? "text/javascript"
                                       : "application/octet-stream";
}

static bool contains(struct str s, struct str needle)
{
    for (size_t i = 0; i + needle.len <= s.len; i++)
        if (memcmp(s.p + i, needle.p, needle.len) == 0)
            return true;
    return false;
}

static void handle(int route, const struct request *r, const struct params *params, struct reply *out)
{
    int64_t id = params->len > 0 ? parse_number(params->items[0], -1) : -1, sum;
    struct str value, sku;
    const struct str *cookie;
    switch (route) {
    case 0:
        reply(out, 200, "{\"status\":\"ok\"}");
        break;
    case 1:
        if (id % 7 == 0)
            reply(out, 404, "{\"error\":\"no such user\"}");
        else
            reply(out, 200, "{\"id\":%" PRId64 ",\"name\":\"user-%" PRId64 "\",\"active\":%s}", id,
                  id * 31 % 977, id % 2 == 0 ? "true" : "false");
        break;
    case 2: {
        int64_t post = parse_number(params->items[1], -1);
        reply(out, 200, "{\"user\":%" PRId64 ",\"post\":%" PRId64 ",\"likes\":%" PRId64 "}", id, post, id * post % 113);
        break;
    }
    case 3:
        cookie = header(r, S("cookie"));
        if (!cookie || !contains(*cookie, S("session=")))
            reply(out, 401, "{\"error\":\"sign in first\"}");
        else
            reply(out, 204, "%s", "");
        break;
    case 4: {
        form_value(r->body, S("qty"), &value);
        form_value(r->body, S("sku"), &sku);
        int64_t quantity = parse_number(value, 0);
        if (quantity < 1)
            reply(out, 422, "{\"error\":\"bad quantity\",\"sku\":\"%.*s\"}", ARG(sku));
        else
            reply(out, 201, "{\"sku\":\"%.*s\",\"qty\":%" PRId64 ",\"total\":%" PRId64 "}", ARG(sku), quantity,
                  quantity * 1995);
        break;
    }
    case 5: {
        form_value(r->query, S("page"), &value);
        int64_t page = parse_number(value, 0);
        form_value(r->query, S("q"), &value);
        if (decoded_sum(value, &sum))
            reply(out, 200, "{\"page\":%" PRId64 ",\"hits\":%" PRId64 ",\"token\":\"%06" PRIx64 "\"}", page, sum % 50,
                  (uint64_t)sum);
        else
            reject(out, BAD_ESCAPE);
        break;
    }
    case 6:
        if (header(r, S("if-none-match"))) {
            reply(out, 304, "%s", "");
        } else {
            reply(out, 200, "/* %.*s */", ARG(params->items[0]));
            out->kind = content_type(params->items[0]);
        }
        break;
    default:
        reply(out, 404, "{\"error\":\"no route for %.*s\"}", ARG(r->path));
    }
}

static uint64_t hash_text(uint64_t h, const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++)
        h = (h ^ (unsigned char)s[i]) * 1099511628211u;
    return h;
}

int main(int argc, char **argv)
{
    static struct router t;
    static struct request r;
    static struct reply out;
    static int64_t statuses[600];
    int64_t count = argc > 1 ? atoll(argv[1]) : 2000;
    uint64_t h = 14695981039346656037u;
    size_t received = 0, sent = 0;
    add_node(&t, -1, S(""));
    add_route(&t, S("GET"), S("/health"), 0);
    add_route(&t, S("GET"), S("/api/users/:id"), 1);
    add_route(&t, S("GET"), S("/api/users/:id/posts/:post"), 2);
    add_route(&t, S("DELETE"), S("/api/users/:id"), 3);
    add_route(&t, S("POST"), S("/api/orders"), 4);
    add_route(&t, S("GET"), S("/api/search"), 5);
    add_route(&t, S("GET"), S("/static/*file"), 6);
    for (int64_t i = 0; i < count; i++) {
        char text[TEXT], head[256];
        struct params params = {0};
        r.text = make_request(text, sizeof text);
        r.pos = 0;
        received += r.text.len;
        enum error e = parse(&r);
        if (e == OK)
            handle(lookup(&t, &r, &params), &r, &params, &out);
        else
            reject(&out, e);
        size_t body = strlen(out.body);
        int n = snprintf(head, sizeof head, "HTTP/1.1 %d\r\nContent-Type: %s\r\nContent-Length: %zu\r\n\r\n",
                         out.status, out.kind, body);
        h = hash_text(hash_text(h, head, (size_t)n), out.body, body);
        sent += (size_t)n + body;
        statuses[out.status]++;
    }
    printf("received %zu sent %zu hash %" PRIu64 "\n", received, sent, h);
    for (int status = 0; status < 600; status++)
        if (statuses[status] > 0)
            printf("%d %" PRId64 "\n", status, statuses[status]);
    return 0;
}
