/* Ray tracer with a worker pool. See bench.agr. */
#include <inttypes.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WORKERS = 4, SPAN = 16, SPHERES = 48, MAX_BOUNCES = 4, QUEUE = 256 };
#define FAR_AWAY 1000000000.0

struct vec3 {
    double x, y, z;
};

struct sphere {
    struct vec3 center;
    double radius;
    struct vec3 color;
    double mirror;
};

struct span {
    int64_t start;
    uint32_t pixels[SPAN];
};

struct hit {
    double distance;
    int sphere;
};

/* Bounded queue of spans; rows use the start field only. */
struct queue {
    pthread_mutex_t lock;
    pthread_cond_t readable, writable;
    size_t head, len, cap;
    bool closed;
    struct span items[QUEUE];
};

struct job {
    int64_t width, height;
    struct queue rows, spans;
};

static void queue_init(struct queue *q, size_t cap)
{
    pthread_mutex_init(&q->lock, NULL);
    pthread_cond_init(&q->readable, NULL);
    pthread_cond_init(&q->writable, NULL);
    q->head = q->len = 0;
    q->cap = cap;
    q->closed = false;
}

static void queue_send(struct queue *q, const struct span *item)
{
    pthread_mutex_lock(&q->lock);
    while (q->len == q->cap)
        pthread_cond_wait(&q->writable, &q->lock);
    q->items[(q->head + q->len++) % q->cap] = *item;
    pthread_cond_signal(&q->readable);
    pthread_mutex_unlock(&q->lock);
}

static bool queue_recv(struct queue *q, struct span *item)
{
    pthread_mutex_lock(&q->lock);
    while (q->len == 0 && !q->closed)
        pthread_cond_wait(&q->readable, &q->lock);
    bool ok = q->len > 0;
    if (ok) {
        *item = q->items[q->head];
        q->head = (q->head + 1) % q->cap;
        q->len--;
        pthread_cond_signal(&q->writable);
    }
    pthread_mutex_unlock(&q->lock);
    return ok;
}

static void queue_close(struct queue *q)
{
    pthread_mutex_lock(&q->lock);
    q->closed = true;
    pthread_cond_broadcast(&q->readable);
    pthread_mutex_unlock(&q->lock);
}

static double dot(struct vec3 a, struct vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static struct vec3 along(struct vec3 a, struct vec3 b, double k)
{
    return (struct vec3){a.x + b.x * k, a.y + b.y * k, a.z + b.z * k};
}

static double square_root(double x)
{
    if (x <= 0.0)
        return 0.0;
    double guess = x > 1.0 ? x : 1.0;
    for (int i = 0; i < 64; i++) {
        double better = 0.5 * (guess + x / guess);
        if (better >= guess)
            break;
        guess = better;
    }
    return guess;
}

static struct vec3 normalize(struct vec3 v)
{
    double k = 1.0 / square_root(dot(v, v));
    return (struct vec3){v.x * k, v.y * k, v.z * k};
}

static double random_unit(uint64_t *rng)
{
    *rng = *rng * 6364136223846793005u + 1442695040888963407u;
    return (double)((*rng >> 33) % 1000000) / 1000000.0;
}

static void build_scene(struct sphere *scene)
{
    uint64_t rng = 42;
    for (int i = 0; i < SPHERES; i++) {
        struct sphere *s = &scene[i];
        s->radius = 0.3 + random_unit(&rng) * 0.5;
        s->center.x = (i % 8) * 1.7 - 6.0 + random_unit(&rng);
        s->center.y = s->radius;
        s->center.z = (i / 8) * 1.9 + random_unit(&rng);
        s->color.x = 0.2 + random_unit(&rng) * 0.8;
        s->color.y = 0.2 + random_unit(&rng) * 0.8;
        s->color.z = 0.2 + random_unit(&rng) * 0.8;
        s->mirror = random_unit(&rng) * 0.7;
    }
}

static struct hit nearest(const struct sphere *scene, struct vec3 origin, struct vec3 dir)
{
    struct hit hit = {FAR_AWAY, -1};
    for (int i = 0; i < SPHERES; i++) {
        const struct sphere *s = &scene[i];
        struct vec3 to = {s->center.x - origin.x, s->center.y - origin.y, s->center.z - origin.z};
        double middle = dot(to, dir);
        double inside = middle * middle - dot(to, to) + s->radius * s->radius;
        if (inside > 0.0) {
            double half = square_root(inside), distance = middle - half;
            if (distance < 0.0001)
                distance = middle + half;
            if (distance > 0.0001 && distance < hit.distance)
                hit = (struct hit){distance, i};
        }
    }
    return hit;
}

static uint32_t channel_byte(double v)
{
    return v >= 1.0 ? 255 : (uint32_t)(v * 255.0);
}

static uint32_t trace(const struct sphere *scene, struct vec3 origin, struct vec3 dir, struct vec3 light)
{
    struct vec3 sum = {0.0, 0.0, 0.0};
    double weight = 1.0;
    for (int bounce = 0; bounce < MAX_BOUNCES; bounce++) {
        struct hit hit = nearest(scene, origin, dir);
        double floor = dir.y < -0.0001 ? -origin.y / dir.y : FAR_AWAY;
        if (hit.sphere < 0 && floor >= 1000.0) {
            double sky = 0.5 * (dir.y + 1.0);
            sum = along(sum, (struct vec3){1.0 - sky * 0.5, 1.0 - sky * 0.3, 1.0}, weight);
            break;
        }
        struct vec3 normal = {0.0, 1.0, 0.0}, color = {0.9, 0.9, 0.9}, point;
        double mirror = 0.1;
        if (floor < hit.distance) {
            point = along(origin, dir, floor);
            int64_t square = (int64_t)(point.x + 1000.0) + (int64_t)(point.z + 1000.0);
            if (square % 2 == 0)
                color = (struct vec3){0.2, 0.3, 0.2};
        } else {
            const struct sphere *s = &scene[hit.sphere];
            point = along(origin, dir, hit.distance);
            normal = normalize(along(point, s->center, -1.0));
            color = s->color;
            mirror = s->mirror;
        }
        struct vec3 start = along(point, normal, 0.001);
        double bright = 0.15, facing = dot(normal, light);
        if (facing > 0.0 && nearest(scene, start, light).sphere < 0)
            bright += 0.85 * facing;
        double local = weight * bright * (1.0 - mirror);
        sum.x += local * color.x;
        sum.y += local * color.y;
        sum.z += local * color.z;
        weight *= mirror;
        if (weight < 0.01)
            break;
        dir = along(dir, normal, -2.0 * dot(dir, normal));
        origin = start;
    }
    return channel_byte(sum.x) << 16 | channel_byte(sum.y) << 8 | channel_byte(sum.z);
}

static void *worker(void *arg)
{
    struct job *job = arg;
    struct sphere scene[SPHERES];
    struct vec3 light = normalize((struct vec3){-0.5, 0.8, -0.4});
    struct span row, out;
    build_scene(scene);
    while (queue_recv(&job->rows, &row)) {
        int64_t y = row.start;
        for (int64_t left = 0; left < job->width; left += SPAN) {
            for (int i = 0; i < SPAN; i++) {
                double u = ((double)(left + i) + 0.5) / (double)job->width - 0.5;
                double v = 0.5 - ((double)y + 0.5) / (double)job->height;
                struct vec3 aim = {u * 1.6, v * 0.9 - 0.25, 1.0};
                out.pixels[i] = trace(scene, (struct vec3){0.0, 2.6, -6.0}, normalize(aim), light);
            }
            out.start = y * job->width + left;
            queue_send(&job->spans, &out);
        }
    }
    return NULL;
}

static void *feed_rows(void *arg)
{
    struct job *job = arg;
    struct span row = {0};
    for (; row.start < job->height; row.start++)
        queue_send(&job->rows, &row);
    queue_close(&job->rows);
    return NULL;
}

static void preview(const uint32_t *image, int64_t width, int64_t height)
{
    for (int64_t row = 0; row < 18; row++) {
        for (int64_t column = 0; column < 64; column++) {
            uint32_t p = image[row * height / 18 * width + column * width / 64];
            putchar(" .:-=+*#%@"[((p >> 16) + (p >> 8 & 255) + (p & 255)) * 10 / 766]);
        }
        putchar('\n');
    }
}

int main(int argc, char **argv)
{
    struct job *job = malloc(sizeof *job);
    if (!job)
        abort();
    job->width = (argc > 1 ? atoll(argv[1]) : 64) / SPAN * SPAN;
    job->height = job->width * 9 / 16;
    queue_init(&job->rows, 16);
    queue_init(&job->spans, QUEUE);
    int64_t pixels = job->width * job->height;
    uint32_t *image = calloc((size_t)pixels, sizeof *image);
    if (!image)
        abort();
    pthread_t threads[WORKERS + 1];
    for (int i = 0; i <= WORKERS; i++)
        if (pthread_create(&threads[i], NULL, i == WORKERS ? feed_rows : worker, job) != 0)
            abort();
    for (int64_t n = 0; n < pixels / SPAN; n++) {
        struct span span;
        queue_recv(&job->spans, &span);
        memcpy(image + span.start, span.pixels, sizeof span.pixels);
    }
    for (int i = 0; i <= WORKERS; i++)
        pthread_join(threads[i], NULL);
    uint64_t h = 14695981039346656037u;
    for (int64_t i = 0; i < pixels; i++)
        h = (h ^ image[i]) * 1099511628211u;
    printf("%" PRId64 "x%" PRId64 " workers %d hash %" PRIu64 "\n", job->width, job->height, WORKERS, h);
    preview(image, job->width, job->height);
    free(image);
    free(job);
    return 0;
}
