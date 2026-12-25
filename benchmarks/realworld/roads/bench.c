/* Route finder: Dijkstra and A* on a generated road network. See bench.agr. */
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define INFINITE INT64_C(1000000000000)

struct road {
    int32_t a, b, cost;
};

struct roads {
    struct road *data;
    size_t len, cap;
};

struct edge {
    int32_t target, cost;
};

struct graph {
    int64_t side, nodes;
    int32_t *first;
    struct edge *edges;
};

struct entry {
    int64_t key;
    int32_t node;
};

struct heap {
    struct entry *data;
    size_t len, cap;
};

struct result {
    int64_t settled, pushed;
};

static void *check(void *p)
{
    if (!p)
        abort();
    return p;
}

static int64_t below(uint64_t *rng, int64_t n)
{
    *rng = *rng * 6364136223846793005u + 1442695040888963407u;
    return (int64_t)(*rng >> 33) % n;
}

static void add_road(struct roads *r, int64_t a, int64_t b, int64_t cost)
{
    if (r->len == r->cap) {
        r->cap = r->cap ? r->cap * 2 : 64;
        r->data = check(realloc(r->data, r->cap * sizeof *r->data));
    }
    r->data[r->len++] = (struct road){(int32_t)a, (int32_t)b, (int32_t)cost};
}

static struct roads generate(int64_t side)
{
    struct roads roads = {0};
    uint64_t rng = 5;
    for (int64_t y = 0; y < side; y++) {
        for (int64_t x = 0; x < side; x++) {
            int64_t n = y * side + x;
            if (x + 1 < side && below(&rng, 100) < 88)
                add_road(&roads, n, n + 1, 10 + below(&rng, 90));
            if (y + 1 < side && below(&rng, 100) < 88)
                add_road(&roads, n, n + side, 10 + below(&rng, 90));
        }
    }
    for (int64_t i = 0; i < side; i++) {
        int64_t y = below(&rng, side);
        int64_t x = below(&rng, side);
        int64_t length = 1 + below(&rng, side - x);
        if (length < side - x)
            add_road(&roads, y * side + x, y * side + x + length, length * 10 + 5);
    }
    return roads;
}

static struct graph build(int64_t side, const struct roads *roads)
{
    struct graph g = {side, side * side, NULL, NULL};
    g.first = check(calloc((size_t)g.nodes + 1, sizeof *g.first));
    g.edges = check(malloc((roads->len * 2 + 1) * sizeof *g.edges));
    for (size_t i = 0; i < roads->len; i++) {
        g.first[roads->data[i].a]++;
        g.first[roads->data[i].b]++;
    }
    int32_t total = 0;
    for (int64_t i = 0; i <= g.nodes; i++)
        g.first[i] = total += g.first[i];
    for (size_t i = roads->len; i-- > 0;) {
        struct road r = roads->data[i];
        g.edges[--g.first[r.a]] = (struct edge){r.b, r.cost};
        g.edges[--g.first[r.b]] = (struct edge){r.a, r.cost};
    }
    return g;
}

static void heap_push(struct heap *h, int64_t key, int32_t node)
{
    if (h->len == h->cap) {
        h->cap = h->cap ? h->cap * 2 : 64;
        h->data = check(realloc(h->data, h->cap * sizeof *h->data));
    }
    size_t i = h->len++;
    while (i > 0) {
        size_t up = (i - 1) / 2;
        if (h->data[up].key <= key)
            break;
        h->data[i] = h->data[up];
        i = up;
    }
    h->data[i] = (struct entry){key, node};
}

static struct entry heap_pop(struct heap *h)
{
    struct entry top = h->data[0], last = h->data[--h->len];
    size_t i = 0, n = h->len;
    if (n == 0)
        return top;
    for (;;) {
        size_t child = i * 2 + 1;
        if (child >= n)
            break;
        if (child + 1 < n && h->data[child + 1].key < h->data[child].key)
            child++;
        if (last.key <= h->data[child].key)
            break;
        h->data[i] = h->data[child];
        i = child;
    }
    h->data[i] = last;
    return top;
}

static int64_t estimate(const struct graph *g, int64_t n, int64_t goal)
{
    if (goal < 0)
        return 0;
    return 10 * (llabs(n % g->side - goal % g->side) + llabs(n / g->side - goal / g->side));
}

static struct result search(const struct graph *g, int64_t source, int64_t goal, int64_t *dist,
                            int32_t *parent)
{
    struct result r = {0, 1};
    struct heap h = {0};
    for (int64_t i = 0; i < g->nodes; i++) {
        dist[i] = INFINITE;
        parent[i] = -1;
    }
    dist[source] = 0;
    heap_push(&h, estimate(g, source, goal), (int32_t)source);
    while (h.len > 0) {
        struct entry top = heap_pop(&h);
        int32_t n = top.node;
        int64_t base = dist[n];
        if (top.key > base + estimate(g, n, goal))
            continue;
        r.settled++;
        if (n == goal)
            break;
        for (int32_t e = g->first[n]; e < g->first[n + 1]; e++) {
            int32_t next = g->edges[e].target;
            int64_t through = base + g->edges[e].cost;
            if (through < dist[next]) {
                dist[next] = through;
                parent[next] = n;
                heap_push(&h, through + estimate(g, next, goal), next);
                r.pushed++;
            }
        }
    }
    free(h.data);
    return r;
}

static int64_t path_length(const int32_t *parent, int64_t goal)
{
    int64_t hops = 0;
    for (int32_t n = parent[goal]; n >= 0; n = parent[n])
        hops++;
    return hops;
}

int main(int argc, char **argv)
{
    int64_t side = argc > 1 ? atoll(argv[1]) : 60, nodes = side * side;
    struct roads roads = generate(side);
    struct graph g = build(side, &roads);
    printf("nodes %" PRId64 " roads %zu\n", nodes, roads.len);
    free(roads.data);
    int64_t *dist = check(malloc((size_t)nodes * sizeof *dist));
    int32_t *parent = check(malloc((size_t)nodes * sizeof *parent));
    struct result all = search(&g, 0, -1, dist, parent);
    int64_t unreachable = 0, farthest = 0;
    uint64_t sum = 0;
    for (int64_t i = 0; i < nodes; i++) {
        if (dist[i] == INFINITE) {
            unreachable++;
        } else {
            sum = sum * 31 + (uint64_t)dist[i];
            if (dist[i] > dist[farthest])
                farthest = i;
        }
    }
    printf("dijkstra settled %" PRId64 " pushed %" PRId64 " unreachable %" PRId64 " sum %" PRIu64 "\n",
           all.settled, all.pushed, unreachable, sum);
    printf("farthest %" PRId64 " cost %" PRId64 " hops %" PRId64 "\n", farthest, dist[farthest],
           path_length(parent, farthest));
    uint64_t rng = 77;
    for (int q = 0; q < 8; q++) {
        int64_t from = below(&rng, nodes);
        int64_t to = below(&rng, nodes);
        struct result one = search(&g, from, to, dist, parent);
        if (dist[to] == INFINITE)
            printf("route %" PRId64 " to %" PRId64 ": none, settled %" PRId64 "\n", from, to, one.settled);
        else
            printf("route %" PRId64 " to %" PRId64 ": cost %" PRId64 " hops %" PRId64 " settled %" PRId64 "\n",
                   from, to, dist[to], path_length(parent, to), one.settled);
    }
    free(g.first);
    free(g.edges);
    free(dist);
    free(parent);
    return 0;
}
