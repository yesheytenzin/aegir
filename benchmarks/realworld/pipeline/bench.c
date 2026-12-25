/* Payment pipeline: threads connected by bounded channels. See bench.agr. */
#include <inttypes.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ACCOUNTS = 4096, SHARDS = 4, CHECKERS = 3, QUEUE = 256, ROUNDS = 24 };

struct record {
    int64_t sequence, from, to, cents;
    uint64_t seal;
};

struct payment {
    bool accepted;
    int64_t from, to, cents, fee;
};

struct entry {
    int64_t account, cents;
};

struct summary {
    int64_t entries, total, richest;
    uint64_t hash;
};

/* Bounded channel of fixed-size messages. */
struct channel {
    pthread_mutex_t lock;
    pthread_cond_t readable, writable;
    size_t size, head, len;
    bool closed;
    unsigned char *items;
};

struct shard {
    int64_t id;
    struct channel entries;
    struct summary summary;
};

struct pipeline {
    int64_t payments;
    struct channel raw, checked;
    struct shard shards[SHARDS];
};

static void channel_init(struct channel *c, size_t size)
{
    pthread_mutex_init(&c->lock, NULL);
    pthread_cond_init(&c->readable, NULL);
    pthread_cond_init(&c->writable, NULL);
    c->size = size;
    c->items = malloc(QUEUE * size);
    if (!c->items)
        abort();
}

static void channel_send(struct channel *c, const void *item)
{
    pthread_mutex_lock(&c->lock);
    while (c->len == QUEUE)
        pthread_cond_wait(&c->writable, &c->lock);
    memcpy(c->items + (c->head + c->len++) % QUEUE * c->size, item, c->size);
    pthread_cond_signal(&c->readable);
    pthread_mutex_unlock(&c->lock);
}

static bool channel_recv(struct channel *c, void *item)
{
    pthread_mutex_lock(&c->lock);
    while (c->len == 0 && !c->closed)
        pthread_cond_wait(&c->readable, &c->lock);
    bool ok = c->len > 0;
    if (ok) {
        memcpy(item, c->items + c->head * c->size, c->size);
        c->head = (c->head + 1) % QUEUE;
        c->len--;
        pthread_cond_signal(&c->writable);
    }
    pthread_mutex_unlock(&c->lock);
    return ok;
}

static void channel_close(struct channel *c)
{
    pthread_mutex_lock(&c->lock);
    c->closed = true;
    pthread_cond_broadcast(&c->readable);
    pthread_mutex_unlock(&c->lock);
}

static int64_t below(uint64_t *rng, int64_t n)
{
    *rng = *rng * 6364136223846793005u + 1442695040888963407u;
    return (int64_t)(*rng >> 33) % n;
}

static uint64_t seal_of(int64_t sequence, int64_t from, int64_t to, int64_t cents)
{
    uint64_t h = 14695981039346656037u ^ (uint64_t)sequence;
    for (int i = 0; i < ROUNDS; i++) {
        h = (h ^ (uint64_t)from) * 1099511628211u;
        h = (h ^ (uint64_t)to) * 1099511628211u;
        h = (h ^ (uint64_t)cents) * 1099511628211u;
        h ^= h >> 29;
    }
    return h;
}

static void *read_records(void *arg)
{
    struct pipeline *p = arg;
    uint64_t rng = 314;
    for (int64_t i = 0; i < p->payments; i++) {
        struct record r = {.sequence = i};
        r.from = below(&rng, ACCOUNTS);
        r.to = below(&rng, ACCOUNTS);
        r.cents = 1 + below(&rng, 100000);
        r.seal = seal_of(i, r.from, r.to, r.cents) ^ (below(&rng, 50) == 0);
        channel_send(&p->raw, &r);
    }
    channel_close(&p->raw);
    return NULL;
}

static void *check_records(void *arg)
{
    struct pipeline *p = arg;
    struct record r;
    while (channel_recv(&p->raw, &r)) {
        uint64_t seal = seal_of(r.sequence, r.from, r.to, r.cents);
        bool risky = r.cents > 90000 && seal % 16 == 0;
        struct payment out = {seal == r.seal && r.from != r.to && !risky, r.from, r.to, r.cents,
                              r.cents / 200 + (int64_t)(seal % 5)};
        channel_send(&p->checked, &out);
    }
    return NULL;
}

static void *keep_ledger(void *arg)
{
    struct shard *shard = arg;
    int64_t balances[ACCOUNTS / SHARDS] = {0}, best = 0;
    struct summary *s = &shard->summary;
    struct entry e;
    s->hash = 14695981039346656037u;
    while (channel_recv(&shard->entries, &e)) {
        balances[e.account / SHARDS] += e.cents;
        s->entries++;
    }
    for (int i = 0; i < ACCOUNTS / SHARDS; i++) {
        s->total += balances[i];
        s->hash = (s->hash ^ (uint64_t)balances[i]) * 1099511628211u;
        if (i == 0 || balances[i] > best) {
            best = balances[i];
            s->richest = i * SHARDS + shard->id;
        }
    }
    return NULL;
}

static void post(struct pipeline *p, int64_t account, int64_t cents)
{
    struct entry e = {account, cents};
    channel_send(&p->shards[account % SHARDS].entries, &e);
}

static void start(pthread_t *thread, void *(*run)(void *), void *arg)
{
    if (pthread_create(thread, NULL, run, arg) != 0)
        abort();
}

int main(int argc, char **argv)
{
    static struct pipeline p;
    pthread_t threads[1 + CHECKERS + SHARDS];
    int n = 0;
    p.payments = argc > 1 ? atoll(argv[1]) : 3000;
    channel_init(&p.raw, sizeof(struct record));
    channel_init(&p.checked, sizeof(struct payment));
    start(&threads[n++], read_records, &p);
    for (int i = 0; i < CHECKERS; i++)
        start(&threads[n++], check_records, &p);
    for (int i = 0; i < SHARDS; i++) {
        p.shards[i].id = i;
        channel_init(&p.shards[i].entries, sizeof(struct entry));
        start(&threads[n++], keep_ledger, &p.shards[i]);
    }
    int64_t rejected = 0, fees = 0, entries = 0, total = 0;
    for (int64_t i = 0; i < p.payments; i++) {
        struct payment in;
        channel_recv(&p.checked, &in);
        if (!in.accepted) {
            rejected++;
            continue;
        }
        fees += in.fee;
        post(&p, in.from, -in.cents - in.fee);
        post(&p, in.to, in.cents);
    }
    for (int i = 0; i < SHARDS; i++)
        channel_close(&p.shards[i].entries);
    for (int i = 0; i < n; i++)
        pthread_join(threads[i], NULL);
    printf("payments %" PRId64 " rejected %" PRId64 " fees %" PRId64 "\n", p.payments, rejected, fees);
    uint64_t mix = 0;
    for (int i = 0; i < SHARDS; i++) {
        const struct summary *s = &p.shards[i].summary;
        entries += s->entries;
        total += s->total;
        mix += (s->hash ^ (uint64_t)s->richest) * ((uint64_t)i * 2 + 1);
        free(p.shards[i].entries.items);
    }
    printf("entries %" PRId64 " total %" PRId64 " balanced %s mix %" PRIu64 "\n", entries, total,
           total == -fees ? "true" : "false", mix);
    free(p.raw.items);
    free(p.checked.items);
    return 0;
}
