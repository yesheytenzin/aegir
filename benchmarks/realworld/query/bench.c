/* SQL-like query engine over an in-memory shop database. See bench.agr. */
#include <inttypes.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum aggregate { PLAIN, COUNT, SUM, MIN, MAX, AVG };
enum { MAX_WORDS = 64, MAX_COLUMNS = 32, MAX_TABLES = 4, MAX_ITEMS = 8, MAX_JOINS = 3, MAX_CODE = 128 };

struct str {
    const char *p;
    size_t len;
};

struct cells {
    int64_t *data;
    size_t len, cap;
};

struct table {
    const char *name;
    int64_t rows, width;
    struct cells cells;
};

struct column {
    struct str name;
    int table, offset;
    bool is_text;
};

struct database {
    struct table tables[MAX_TABLES];
    struct column columns[MAX_COLUMNS];
    char words[MAX_WORDS][24];
    int ntables, ncolumns, nwords;
};

/* Expressions are postfix code. */
struct instruction {
    int operation;
    int64_t operand;
};

struct range {
    int begin, end;
};

struct item {
    enum aggregate kind;
    struct range code;
};

struct join {
    int table, left, right;
};

struct query {
    struct str text;
    size_t pos;
    struct instruction code[MAX_CODE];
    int ncode, nitems, njoins, order;
    struct item items[MAX_ITEMS];
    struct join joins[MAX_JOINS];
    struct range where, group;
    bool descending;
    int64_t limit;
    jmp_buf failed;
    char error[128];
};

struct hash_table {
    int64_t *keys, *values;
    size_t cap, used;
};

static void *check(void *p)
{
    if (!p)
        abort();
    return p;
}

static void push(struct cells *c, int64_t v)
{
    if (c->len == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 64;
        c->data = check(realloc(c->data, c->cap * sizeof *c->data));
    }
    c->data[c->len++] = v;
}

_Noreturn __attribute__((format(printf, 2, 3)))
static void fail(struct query *q, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(q->error, sizeof q->error, format, args);
    va_end(args);
    longjmp(q->failed, 1);
}

static bool same(struct str s, const char *text)
{
    return strlen(text) == s.len && memcmp(s.p, text, s.len) == 0;
}

static int find_word(const struct database *db, struct str word)
{
    for (int i = 0; i < db->nwords; i++)
        if (same(word, db->words[i]))
            return i;
    return -1;
}

static int intern(struct database *db, const char *word)
{
    int i = find_word(db, (struct str){word, strlen(word)});
    if (i < 0) {
        if (db->nwords == MAX_WORDS)
            abort();
        i = db->nwords++;
        snprintf(db->words[i], sizeof db->words[i], "%s", word);
    }
    return i;
}

static int64_t below(uint64_t *rng, int64_t n)
{
    *rng = *rng * 6364136223846793005u + 1442695040888963407u;
    return (int64_t)(*rng >> 33) % n;
}

static struct cells *add_table(struct database *db, const char *name, const char *columns, int64_t rows)
{
    struct table *t = &db->tables[db->ntables];
    *t = (struct table){.name = name, .rows = rows};
    for (const char *p = columns; *p;) {
        size_t len = strcspn(p, ",");
        bool is_text = p[len - 1] == '*';
        db->columns[db->ncolumns++] =
            (struct column){{p, len - is_text}, db->ntables, (int)t->width++, is_text};
        p += len + (p[len] == ',');
    }
    db->ntables++;
    return &t->cells;
}

static void fill(struct database *db, int64_t orders)
{
    uint64_t rng = 606;
    int64_t customers = orders / 20 + 10, products = 500;
    int first_region = intern(db, "north");
    intern(db, "south");
    intern(db, "east");
    intern(db, "west");
    int first_segment = intern(db, "retail");
    intern(db, "wholesale");
    intern(db, "online");
    int first_category = db->nwords;
    for (int i = 0; i < 12; i++) {
        char name[24];
        snprintf(name, sizeof name, "category-%d", i);
        intern(db, name);
    }
    struct cells *c = add_table(db, "orders", "o_id,o_customer,o_product,o_qty,o_price,o_day", orders);
    for (int64_t i = 0; i < orders; i++) {
        push(c, i);
        push(c, below(&rng, customers) * 3 + 1);
        push(c, below(&rng, products) * 7 + 5);
        push(c, 1 + below(&rng, 20));
        push(c, 100 + below(&rng, 5000));
        push(c, below(&rng, 365));
    }
    c = add_table(db, "customers", "c_id,c_region*,c_segment*,c_credit", customers);
    for (int64_t i = 0; i < customers; i++) {
        push(c, i * 3 + 1);
        push(c, first_region + below(&rng, 4));
        push(c, first_segment + below(&rng, 3));
        push(c, below(&rng, 10000));
    }
    c = add_table(db, "products", "p_id,p_category*,p_cost", products);
    for (int64_t i = 0; i < products; i++) {
        push(c, i * 7 + 5);
        push(c, first_category + below(&rng, 12));
        push(c, 50 + below(&rng, 2000));
    }
}

static bool is_word(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
}

static struct str peek(struct query *q)
{
    const char *s = q->text.p;
    size_t n = q->text.len;
    while (q->pos < n && s[q->pos] == ' ')
        q->pos++;
    if (q->pos >= n)
        return (struct str){"", 0};
    size_t end = q->pos + 1;
    char c = s[q->pos];
    if (is_word(c)) {
        while (end < n && is_word(s[end]))
            end++;
    } else if (c == '\'') {
        while (end < n && s[end] != '\'')
            end++;
        if (end == n)
            fail(q, "unterminated text");
        end++;
    } else if ((c == '<' || c == '>') && end < n && (s[end] == '=' || s[end] == '>')) {
        end++;
    }
    return (struct str){s + q->pos, end - q->pos};
}

static struct str take(struct query *q)
{
    struct str token = peek(q);
    q->pos += token.len;
    return token;
}

static bool accept(struct query *q, const char *token)
{
    if (!same(peek(q), token))
        return false;
    q->pos += strlen(token);
    return true;
}

static void expect(struct query *q, const char *token)
{
    if (!accept(q, token)) {
        struct str found = peek(q);
        fail(q, "expected %s but found '%.*s'", token, (int)found.len, found.p);
    }
}

static int find_table(struct query *q, const struct database *db, struct str name)
{
    for (int i = 0; i < db->ntables; i++)
        if (same(name, db->tables[i].name))
            return i;
    fail(q, "unknown table %.*s", (int)name.len, name.p);
}

static int find_column(struct query *q, const struct database *db, struct str name)
{
    for (int i = 0; i < db->ncolumns; i++)
        if (db->columns[i].name.len == name.len && memcmp(db->columns[i].name.p, name.p, name.len) == 0)
            return i;
    fail(q, "unknown column '%.*s'", (int)name.len, name.p);
}

static void emit(struct query *q, int operation, int64_t operand)
{
    if (q->ncode == MAX_CODE)
        fail(q, "query too long");
    q->code[q->ncode++] = (struct instruction){operation, operand};
}

static bool parse_number(struct str s, int64_t *value)
{
    *value = 0;
    for (size_t i = 0; i < s.len; i++) {
        if (s.p[i] < '0' || s.p[i] > '9')
            return false;
        *value = *value * 10 + (s.p[i] - '0');
    }
    return s.len > 0;
}

static const struct {
    const char *token;
    int operation, precedence;
} operators[] = {
    {"OR", 2, 1}, {"AND", 3, 2}, {"=", 4, 4}, {"<>", 5, 4}, {"<", 6, 4},  {"<=", 7, 4},
    {">", 8, 4},  {">=", 9, 4},  {"+", 10, 5}, {"-", 11, 5}, {"*", 12, 6}, {"/", 13, 6},
};

static void parse_expression(struct query *q, const struct database *db, int lowest);

static void parse_operand(struct query *q, const struct database *db)
{
    struct str token = take(q);
    int64_t value;
    if (same(token, "(")) {
        parse_expression(q, db, 1);
        expect(q, ")");
    } else if (same(token, "NOT")) {
        parse_expression(q, db, 4);
        emit(q, 14, 0);
    } else if (token.len > 0 && token.p[0] == '\'') {
        emit(q, 0, find_word(db, (struct str){token.p + 1, token.len - 2}));
    } else if (parse_number(token, &value)) {
        emit(q, 0, value);
    } else {
        emit(q, 1, find_column(q, db, token));
    }
}

static void parse_expression(struct query *q, const struct database *db, int lowest)
{
    parse_operand(q, db);
    for (;;) {
        struct str token = peek(q);
        size_t i = 0, n = sizeof operators / sizeof *operators;
        while (i < n && !same(token, operators[i].token))
            i++;
        if (i == n || operators[i].precedence < lowest)
            return;
        take(q);
        parse_expression(q, db, operators[i].precedence + 1);
        emit(q, operators[i].operation, 0);
    }
}

static void parse_item(struct query *q, const struct database *db)
{
    static const char *const names[] = {"", "COUNT", "SUM", "MIN", "MAX", "AVG"};
    struct item item = {PLAIN, {q->ncode, q->ncode}};
    struct str token = peek(q);
    for (int k = COUNT; k <= AVG; k++)
        if (same(token, names[k]))
            item.kind = (enum aggregate)k;
    if (item.kind != PLAIN) {
        take(q);
        expect(q, "(");
    }
    if (item.kind != COUNT || !accept(q, "*"))
        parse_expression(q, db, 1);
    if (item.kind != PLAIN)
        expect(q, ")");
    item.code.end = q->ncode;
    if (q->nitems == MAX_ITEMS)
        fail(q, "too many items");
    q->items[q->nitems++] = item;
}

static int64_t parse_count(struct query *q)
{
    int64_t value;
    if (!parse_number(take(q), &value))
        fail(q, "expected a number");
    return value;
}

static void check_columns(struct query *q, const struct database *db)
{
    for (int i = 0; i < q->ncode; i++) {
        if (q->code[i].operation != 1)
            continue;
        const struct column *c = &db->columns[q->code[i].operand];
        bool found = c->table == 0;
        for (int j = 0; j < q->njoins; j++)
            found |= q->joins[j].table == c->table;
        if (!found)
            fail(q, "table of %.*s is not joined", (int)c->name.len, c->name.p);
    }
}

static void parse_query(struct query *q, const struct database *db)
{
    expect(q, "SELECT");
    do
        parse_item(q, db);
    while (accept(q, ","));
    expect(q, "FROM");
    if (find_table(q, db, take(q)) != 0)
        fail(q, "queries must start from orders");
    while (accept(q, "JOIN")) {
        struct join join;
        join.table = find_table(q, db, take(q));
        expect(q, "ON");
        join.left = find_column(q, db, take(q));
        expect(q, "=");
        join.right = find_column(q, db, take(q));
        if (db->columns[join.left].table != 0 || db->columns[join.right].table != join.table)
            fail(q, "a join must compare an orders column with the new table");
        if (q->njoins == MAX_JOINS)
            fail(q, "too many joins");
        q->joins[q->njoins++] = join;
    }
    q->where.begin = q->ncode;
    if (accept(q, "WHERE"))
        parse_expression(q, db, 1);
    q->where.end = q->group.begin = q->ncode;
    if (accept(q, "GROUP")) {
        expect(q, "BY");
        parse_expression(q, db, 1);
    }
    q->group.end = q->ncode;
    if (accept(q, "ORDER")) {
        expect(q, "BY");
        int64_t order = parse_count(q);
        if (order < 1 || order > q->nitems)
            fail(q, "ORDER BY position out of range");
        q->order = (int)order - 1;
        q->descending = accept(q, "DESC");
    }
    if (accept(q, "LIMIT"))
        q->limit = parse_count(q);
    struct str extra = peek(q);
    if (extra.len > 0)
        fail(q, "unexpected '%.*s'", (int)extra.len, extra.p);
    check_columns(q, db);
}

/* Run postfix code for the current row of every table. */
static int64_t evaluate(const struct query *q, struct range code, const struct database *db,
                        const int64_t *const *rows)
{
    int64_t stack[MAX_CODE];
    int top = 0;
    for (int i = code.begin; i < code.end; i++) {
        const struct instruction *in = &q->code[i];
        if (in->operation == 0) {
            stack[top++] = in->operand;
            continue;
        }
        if (in->operation == 1) {
            const struct column *c = &db->columns[in->operand];
            stack[top++] = rows[c->table][c->offset];
            continue;
        }
        int64_t b = stack[--top];
        if (in->operation == 14) {
            stack[top++] = b == 0;
            continue;
        }
        int64_t *a = &stack[top - 1];
        switch (in->operation) {
        case 2: *a = *a != 0 || b != 0; break;
        case 3: *a = *a != 0 && b != 0; break;
        case 4: *a = *a == b; break;
        case 5: *a = *a != b; break;
        case 6: *a = *a < b; break;
        case 7: *a = *a <= b; break;
        case 8: *a = *a > b; break;
        case 9: *a = *a >= b; break;
        case 10: *a += b; break;
        case 11: *a -= b; break;
        case 12: *a *= b; break;
        case 13:
            if (b == 0)
                abort();
            *a /= b;
            break;
        default: abort();
        }
    }
    return stack[top - 1];
}

static void table_init(struct hash_table *h, size_t cap)
{
    h->cap = cap;
    h->used = 0;
    h->keys = check(malloc(cap * sizeof *h->keys));
    h->values = check(malloc(cap * sizeof *h->values));
    for (size_t i = 0; i < cap; i++)
        h->values[i] = -1;
}

static size_t table_slot(const struct hash_table *h, int64_t key)
{
    size_t slot = ((uint64_t)key * 11400714819323198485u >> 32) % h->cap;
    while (h->values[slot] >= 0 && h->keys[slot] != key)
        if (++slot == h->cap)
            slot = 0;
    return slot;
}

static void table_insert(struct hash_table *h, int64_t key, int64_t value)
{
    if (h->used * 2 >= h->cap) {
        struct hash_table old = *h;
        table_init(h, old.cap * 2);
        for (size_t i = 0; i < old.cap; i++)
            if (old.values[i] >= 0)
                table_insert(h, old.keys[i], old.values[i]);
        free(old.keys);
        free(old.values);
    }
    size_t slot = table_slot(h, key);
    h->keys[slot] = key;
    h->values[slot] = value;
    h->used++;
}

static void sort_rows(const int64_t *output, const struct query *q, int64_t *order, size_t n)
{
    int64_t *spare = check(malloc((n + 1) * sizeof *spare));
    for (size_t run = 1; run < n; run *= 2) {
        size_t out = 0;
        for (size_t left = 0; left < n; left += run * 2) {
            size_t middle = left + run < n ? left + run : n, end = left + run * 2 < n ? left + run * 2 : n;
            size_t a = left, b = middle;
            while (a < middle || b < end) {
                bool from_left = b >= end;
                if (a < middle && b < end) {
                    int64_t x = output[order[a] * q->nitems + q->order];
                    int64_t y = output[order[b] * q->nitems + q->order];
                    from_left = q->descending ? x >= y : x <= y;
                }
                spare[out++] = order[from_left ? a++ : b++];
            }
        }
        memcpy(order, spare, n * sizeof *order);
    }
    free(spare);
}

static void accumulate(const struct query *q, const struct database *db, const int64_t *const *rows,
                       int64_t *output, bool fresh)
{
    for (int k = 0; k < q->nitems; k++) {
        const struct item *item = &q->items[k];
        int64_t value = item->kind == COUNT ? 1 : evaluate(q, item->code, db, rows);
        if (fresh)
            output[k] = value;
        else if (item->kind == MIN)
            output[k] = value < output[k] ? value : output[k];
        else if (item->kind == MAX)
            output[k] = value > output[k] ? value : output[k];
        else if (item->kind != PLAIN)
            output[k] += value;
    }
}

static void print_row(const struct query *q, const struct database *db, const int64_t *row, int64_t count)
{
    for (int k = 0; k < q->nitems; k++) {
        const struct item *item = &q->items[k];
        const struct instruction *in = &q->code[item->code.begin];
        if (k > 0)
            fputs(" | ", stdout);
        if (item->kind != COUNT && item->code.end == item->code.begin + 1 && in->operation == 1 &&
            db->columns[in->operand].is_text)
            fputs(db->words[row[k]], stdout);
        else
            printf("%" PRId64, item->kind == AVG ? row[k] / count : row[k]);
    }
    putchar('\n');
}

static void execute(const struct query *q, const struct database *db)
{
    bool by_key = q->group.end > q->group.begin, grouped = by_key;
    for (int k = 0; k < q->nitems; k++)
        grouped |= q->items[k].kind != PLAIN;
    struct hash_table joins, groups;
    struct cells output = {0}, counts = {0}, order = {0};
    const int64_t *rows[MAX_TABLES] = {0};
    table_init(&joins, 64);
    table_init(&groups, 64);
    for (int j = 0; j < q->njoins; j++) {
        const struct table *t = &db->tables[q->joins[j].table];
        int offset = db->columns[q->joins[j].right].offset;
        for (int64_t r = 0; r < t->rows; r++)
            table_insert(&joins, t->cells.data[r * t->width + offset] * 8 + j, r * t->width);
    }
    const struct table *orders = &db->tables[0];
    for (int64_t r = 0; r < orders->rows; r++) {
        rows[0] = orders->cells.data + r * orders->width;
        bool keep = true;
        for (int j = 0; j < q->njoins && keep; j++) {
            int64_t key = rows[0][db->columns[q->joins[j].left].offset];
            int64_t found = joins.values[table_slot(&joins, key * 8 + j)];
            keep = found >= 0;
            if (keep)
                rows[q->joins[j].table] = db->tables[q->joins[j].table].cells.data + found;
        }
        if (keep && q->where.end > q->where.begin)
            keep = evaluate(q, q->where, db, rows) != 0;
        if (!keep)
            continue;
        int64_t group = (int64_t)counts.len;
        if (grouped) {
            int64_t key = by_key ? evaluate(q, q->group, db, rows) : 0;
            int64_t known = groups.values[table_slot(&groups, key)];
            if (known < 0)
                table_insert(&groups, key, group);
            else
                group = known;
        }
        bool fresh = group == (int64_t)counts.len;
        if (fresh) {
            push(&counts, 0);
            push(&order, group);
            for (int k = 0; k < q->nitems; k++)
                push(&output, 0);
        }
        counts.data[group]++;
        accumulate(q, db, rows, output.data + group * q->nitems, fresh);
    }
    if (q->order >= 0)
        sort_rows(output.data, q, order.data, order.len);
    for (size_t i = 0; i < order.len && (int64_t)i < q->limit; i++)
        print_row(q, db, output.data + order.data[i] * q->nitems, counts.data[order.data[i]]);
    printf("(%zu rows)\n", order.len);
    free(joins.keys);
    free(joins.values);
    free(groups.keys);
    free(groups.values);
    free(output.data);
    free(counts.data);
    free(order.data);
}

static void run(const struct database *db, const char *text)
{
    struct query *q = check(calloc(1, sizeof *q));
    printf("> %s\n", text);
    q->text = (struct str){text, strlen(text)};
    q->order = -1;
    q->limit = 1000000000;
    if (setjmp(q->failed) == 0) {
        parse_query(q, db);
        execute(q, db);
    } else {
        printf("error: %s\n", q->error);
    }
    free(q);
}

int main(int argc, char **argv)
{
    struct database *db = check(calloc(1, sizeof *db));
    fill(db, argc > 1 ? atoll(argv[1]) : 2000);
    run(db, "SELECT c_region, COUNT(*), SUM(o_qty * o_price) FROM orders JOIN customers ON o_customer = c_id GROUP BY c_region ORDER BY 3 DESC");
    run(db, "SELECT p_category, AVG(o_price), MAX(o_qty), SUM(o_qty * (o_price - p_cost)) FROM orders JOIN products ON o_product = p_id WHERE o_day >= 90 AND o_day < 180 GROUP BY p_category ORDER BY 4 DESC LIMIT 5");
    run(db, "SELECT o_id, o_qty * o_price, c_region FROM orders JOIN customers ON o_customer = c_id WHERE c_segment = 'retail' AND o_qty * o_price > 40000 ORDER BY 2 DESC LIMIT 6");
    run(db, "SELECT o_customer, COUNT(*), SUM(o_qty) FROM orders WHERE NOT o_day = 13 GROUP BY o_customer ORDER BY 3 DESC LIMIT 5");
    run(db, "SELECT o_day / 30, MIN(o_price), MAX(o_price), COUNT(*) FROM orders JOIN products ON o_product = p_id JOIN customers ON o_customer = c_id WHERE p_category = 'category-3' OR c_region = 'north' AND c_credit > 5000 GROUP BY o_day / 30 ORDER BY 1");
    run(db, "SELECT o_id, o_price FROM orders WHERE o_qty + 1 > 15 ORDER BY 2 LIMIT 3");
    run(db, "SELECT o_nope FROM orders");
    run(db, "SELECT o_id FROM orders WHERE");
    run(db, "SELECT o_id FROM archive");
    run(db, "SELECT c_region FROM orders");
    run(db, "SELECT o_id FROM orders ORDER 2");
    run(db, "SELECT o_id FROM orders WHERE c_region = 'north");
    for (int i = 0; i < db->ntables; i++)
        free(db->tables[i].cells.data);
    free(db);
    return 0;
}
