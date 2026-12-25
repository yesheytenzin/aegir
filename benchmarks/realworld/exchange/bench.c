/* Order matching engine: price-time priority limit order book. See bench.agr. */
#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

enum { LEVELS = 4096, NONE = -1 };

struct order {
    int32_t price, left, next, prev;
    bool buy;
};

struct level {
    int32_t head, tail;
    int64_t depth;
};

struct book {
    int64_t best_bid, best_ask, open, trades, volume, notional;
    uint64_t tape;
    struct order *orders;
    int64_t len, cap;
    struct level levels[LEVELS];
};

struct stats {
    int64_t limits, markets, cancels, amends, stale;
};

static int64_t min(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

static int64_t max(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static void rest(struct book *b, bool buy, int64_t price, int32_t quantity)
{
    if (b->len == b->cap) {
        b->cap = b->cap ? b->cap * 2 : 64;
        b->orders = realloc(b->orders, (size_t)b->cap * sizeof *b->orders);
        if (!b->orders)
            abort();
    }
    int32_t id = (int32_t)b->len++;
    struct level *l = &b->levels[price];
    b->orders[id] = (struct order){(int32_t)price, quantity, NONE, l->tail, buy};
    if (l->tail == NONE)
        l->head = id;
    else
        b->orders[l->tail].next = id;
    l->tail = id;
    l->depth += quantity;
    b->open++;
    if (buy)
        b->best_bid = max(b->best_bid, price);
    else
        b->best_ask = min(b->best_ask, price);
}

static void remove_order(struct book *b, int64_t id)
{
    struct order *o = &b->orders[id];
    struct level *l = &b->levels[o->price];
    if (o->prev == NONE)
        l->head = o->next;
    else
        b->orders[o->prev].next = o->next;
    if (o->next == NONE)
        l->tail = o->prev;
    else
        b->orders[o->next].prev = o->prev;
    l->depth -= o->left;
    o->left = 0;
    b->open--;
    while (o->buy && b->best_bid >= 0 && b->levels[b->best_bid].head == NONE)
        b->best_bid--;
    while (!o->buy && b->best_ask < LEVELS && b->levels[b->best_ask].head == NONE)
        b->best_ask++;
}

static bool crosses(const struct book *b, bool buy, int64_t limit)
{
    if (buy)
        return b->best_ask < LEVELS && b->best_ask <= limit;
    return b->best_bid >= 0 && b->best_bid >= limit;
}

static int32_t match(struct book *b, bool buy, int64_t limit, int32_t quantity)
{
    while (quantity > 0 && crosses(b, buy, limit)) {
        int64_t price = buy ? b->best_ask : b->best_bid;
        int32_t maker = b->levels[price].head;
        struct order *o = &b->orders[maker];
        int32_t fill = (int32_t)min(o->left, quantity);
        quantity -= fill;
        b->trades++;
        b->volume += fill;
        b->notional += fill * price;
        b->tape = (b->tape ^ ((uint64_t)maker << 24 ^ (uint64_t)price << 10 ^ (uint64_t)fill)) * 1099511628211u;
        if (fill == o->left) {
            remove_order(b, maker);
        } else {
            o->left -= fill;
            b->levels[price].depth -= fill;
        }
    }
    return quantity;
}

static void submit(struct book *b, bool buy, int64_t price, int32_t quantity)
{
    int32_t unfilled = match(b, buy, price, quantity);
    if (unfilled > 0)
        rest(b, buy, price, unfilled);
}

static int64_t below(uint64_t *rng, int64_t n)
{
    *rng = *rng * 6364136223846793005u + 1442695040888963407u;
    return (int64_t)(*rng >> 33) % n;
}

static struct stats replay(struct book *b, int64_t messages)
{
    uint64_t rng = 2024;
    struct stats s = {0};
    int64_t middle = LEVELS / 2;
    for (int64_t m = 0; m < messages; m++) {
        middle += below(&rng, 3) - 1;
        middle = max(200, min(LEVELS - 200, middle));
        int64_t roll = below(&rng, 100);
        bool buy = below(&rng, 2) == 0;
        int32_t quantity = 1 + (int32_t)below(&rng, 100);
        int64_t spread = below(&rng, 12);
        int64_t offset = spread * below(&rng, 12);
        int64_t price = buy ? middle - offset + 6 : middle + offset - 6;
        if (roll < 50) {
            s.limits++;
            submit(b, buy, price, quantity);
        } else if (roll < 56) {
            s.markets++;
            match(b, buy, buy ? LEVELS - 1 : 0, quantity * 3);
        } else if (roll < 60) {
            s.markets++;
            match(b, buy, price, quantity);
        } else {
            int64_t id = b->len - 1 - below(&rng, 2000);
            if (id < 0 || b->orders[id].left == 0) {
                s.stale++;
            } else if (roll < 90) {
                s.cancels++;
                remove_order(b, id);
            } else {
                s.amends++;
                bool side = b->orders[id].buy;
                int64_t moved = b->orders[id].price + below(&rng, 5) - 2;
                remove_order(b, id);
                submit(b, side, moved, quantity);
            }
        }
    }
    return s;
}

static bool audit(const struct book *b)
{
    int64_t seen = 0;
    for (int level = 0; level < LEVELS; level++) {
        const struct level *l = &b->levels[level];
        int64_t total = 0;
        int32_t before = NONE;
        for (int32_t id = l->head; id != NONE; id = b->orders[id].next) {
            const struct order *o = &b->orders[id];
            if (o->prev != before || o->price != level || o->left <= 0)
                return false;
            total += o->left;
            seen++;
            before = id;
        }
        if (l->tail != before || l->depth != total)
            return false;
    }
    return seen == b->open && b->best_bid < b->best_ask;
}

static void print_side(const struct book *b, const char *name, int64_t level, int step)
{
    for (int shown = 0; level >= 0 && level < LEVELS && shown < 5; level += step) {
        if (b->levels[level].depth > 0) {
            printf("  %s %5" PRId64 " %8" PRId64 "\n", name, level, b->levels[level].depth);
            shown++;
        }
    }
}

int main(int argc, char **argv)
{
    struct book *b = calloc(1, sizeof *b);
    if (!b)
        abort();
    b->best_bid = -1;
    b->best_ask = LEVELS;
    b->tape = 14695981039346656037u;
    for (int i = 0; i < LEVELS; i++)
        b->levels[i].head = b->levels[i].tail = NONE;
    struct stats s = replay(b, argc > 1 ? atoll(argv[1]) : 5000);
    printf("limits %" PRId64 " markets %" PRId64 " cancels %" PRId64 " amends %" PRId64 " stale %" PRId64 "\n",
           s.limits, s.markets, s.cancels, s.amends, s.stale);
    printf("trades %" PRId64 " volume %" PRId64 " notional %" PRId64 " tape %" PRIu64 "\n", b->trades,
           b->volume, b->notional, b->tape);
    printf("open %" PRId64 " audit %s\n", b->open, audit(b) ? "true" : "false");
    print_side(b, "ask", b->best_ask, 1);
    print_side(b, "bid", b->best_bid, -1);
    free(b->orders);
    free(b);
    return 0;
}
