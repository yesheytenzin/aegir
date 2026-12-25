/* Script language: tokenizer, one-pass compiler and stack machine. See bench.agr. */
#include <inttypes.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum op {
    OP_PUSH, OP_LOAD, OP_STORE, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_LT, OP_LE,
    OP_EQ, OP_NE, OP_JMP, OP_JZ, OP_CALL, OP_RET, OP_PRINT, OP_GET, OP_SET, OP_POP
};
enum token { T_END, T_INT, T_NAME, T_OP };
enum { STACK_SIZE = 4096, MEMORY_SIZE = 65536, MAX_SYMBOLS = 64 };

struct text {
    const char *ptr;
    int len;
};

struct table {
    struct text names[MAX_SYMBOLS];
    int64_t values[MAX_SYMBOLS];
    int len;
};

struct compiler {
    const char *src;
    size_t pos;
    enum token kind;
    struct text text;
    int64_t value;
    int64_t *code;
    size_t len, cap;
    struct table functions, locals;
};

static jmp_buf on_error;
static char error_text[256];

__attribute__((noreturn, format(printf, 1, 2))) static void fail(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(error_text, sizeof error_text, fmt, ap);
    va_end(ap);
    longjmp(on_error, 1);
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }

static bool is_name(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || is_digit(c);
}

static void advance(struct compiler *c)
{
    while (c->src[c->pos] == ' ' || c->src[c->pos] == '\n')
        c->pos++;
    size_t begin = c->pos;
    char ch = c->src[c->pos];
    if (ch == 0) {
        c->kind = T_END;
        c->text = (struct text){"end of script", 13};
        return;
    }
    if (is_digit(ch)) {
        c->kind = T_INT;
        c->value = 0;
        while (is_digit(c->src[c->pos]))
            c->value = c->value * 10 + (c->src[c->pos++] - '0');
    } else if (is_name(ch)) {
        c->kind = T_NAME;
        while (is_name(c->src[c->pos]))
            c->pos++;
    } else {
        c->kind = T_OP;
        c->pos++;
        if ((ch == '<' || ch == '=' || ch == '!') && c->src[c->pos] == '=')
            c->pos++;
    }
    c->text = (struct text){c->src + begin, (int)(c->pos - begin)};
}

static bool same(struct text a, struct text b)
{
    return a.len == b.len && memcmp(a.ptr, b.ptr, (size_t)a.len) == 0;
}

static bool is_text(struct text a, const char *s) { return same(a, (struct text){s, (int)strlen(s)}); }

static bool accept(struct compiler *c, const char *s)
{
    if (c->kind != T_INT && is_text(c->text, s)) {
        advance(c);
        return true;
    }
    return false;
}

static void expect(struct compiler *c, const char *s)
{
    if (!accept(c, s))
        fail("expected '%s' before '%.*s' at %zu", s, c->text.len, c->text.ptr, c->pos);
}

static struct text expect_name(struct compiler *c)
{
    if (c->kind != T_NAME)
        fail("expected a name before '%.*s' at %zu", c->text.len, c->text.ptr, c->pos);
    struct text name = c->text;
    advance(c);
    return name;
}

static size_t emit(struct compiler *c, enum op op, int64_t operand)
{
    if (c->len == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 64;
        c->code = realloc(c->code, c->cap * sizeof *c->code);
        if (!c->code)
            abort();
    }
    c->code[c->len] = op;
    c->code[c->len + 1] = operand;
    c->len += 2;
    return c->len - 2;
}

static void patch(struct compiler *c, size_t at) { c->code[at + 1] = (int64_t)c->len; }

static int find(const struct table *t, struct text name)
{
    for (int i = 0; i < t->len; i++)
        if (same(t->names[i], name))
            return i;
    return -1;
}

static void insert(struct table *t, struct text name, int64_t value)
{
    int i = find(t, name);
    if (i < 0) {
        if (t->len == MAX_SYMBOLS)
            fail("too many names");
        i = t->len++;
    }
    t->names[i] = name;
    t->values[i] = value;
}

static int64_t lookup(const struct table *t, struct text name, const char *what)
{
    int i = find(t, name);
    if (i < 0)
        fail("unknown %s '%.*s'", what, name.len, name.ptr);
    return t->values[i];
}

static void expression(struct compiler *c);
static void statement(struct compiler *c);

static void primary(struct compiler *c)
{
    if (c->kind == T_INT) {
        emit(c, OP_PUSH, c->value);
        advance(c);
        return;
    }
    if (accept(c, "(")) {
        expression(c);
        expect(c, ")");
        return;
    }
    struct text name = expect_name(c);
    if (is_text(name, "mem")) {
        expect(c, "[");
        expression(c);
        expect(c, "]");
        emit(c, OP_GET, 0);
        return;
    }
    if (accept(c, "(")) {
        int64_t args = 0;
        while (!accept(c, ")")) {
            if (args > 0)
                expect(c, ",");
            expression(c);
            args++;
        }
        emit(c, OP_CALL, lookup(&c->functions, name, "function") * 16 + args);
        return;
    }
    emit(c, OP_LOAD, lookup(&c->locals, name, "variable"));
}

static void term(struct compiler *c)
{
    primary(c);
    for (;;) {
        enum op op;
        if (accept(c, "*"))
            op = OP_MUL;
        else if (accept(c, "/"))
            op = OP_DIV;
        else if (accept(c, "%"))
            op = OP_MOD;
        else
            return;
        primary(c);
        emit(c, op, 0);
    }
}

static void sum(struct compiler *c)
{
    term(c);
    for (;;) {
        enum op op;
        if (accept(c, "+"))
            op = OP_ADD;
        else if (accept(c, "-"))
            op = OP_SUB;
        else
            return;
        term(c);
        emit(c, op, 0);
    }
}

static void expression(struct compiler *c)
{
    enum op op;
    sum(c);
    if (accept(c, "<"))
        op = OP_LT;
    else if (accept(c, "<="))
        op = OP_LE;
    else if (accept(c, "=="))
        op = OP_EQ;
    else if (accept(c, "!="))
        op = OP_NE;
    else
        return;
    sum(c);
    emit(c, op, 0);
}

static void block(struct compiler *c)
{
    expect(c, "{");
    while (!accept(c, "}"))
        statement(c);
}

static void statement(struct compiler *c)
{
    if (accept(c, "while")) {
        size_t top = c->len;
        expression(c);
        size_t exit_jump = emit(c, OP_JZ, 0);
        block(c);
        emit(c, OP_JMP, (int64_t)top);
        patch(c, exit_jump);
        return;
    }
    if (accept(c, "if")) {
        expression(c);
        size_t skip = emit(c, OP_JZ, 0);
        block(c);
        if (accept(c, "else")) {
            size_t done = emit(c, OP_JMP, 0);
            patch(c, skip);
            block(c);
            patch(c, done);
        } else {
            patch(c, skip);
        }
        return;
    }
    if (accept(c, "return")) {
        expression(c);
        emit(c, OP_RET, 0);
    } else if (accept(c, "print")) {
        expression(c);
        emit(c, OP_PRINT, 0);
    } else {
        struct text name = expect_name(c);
        if (is_text(name, "mem")) {
            expect(c, "[");
            expression(c);
            expect(c, "]");
            expect(c, "=");
            expression(c);
            emit(c, OP_SET, 0);
        } else {
            expect(c, "=");
            expression(c);
            if (find(&c->locals, name) < 0)
                insert(&c->locals, name, c->locals.len);
            emit(c, OP_STORE, lookup(&c->locals, name, "variable"));
        }
    }
    expect(c, ";");
}

static void function(struct compiler *c)
{
    expect(c, "fn");
    struct text name = expect_name(c);
    size_t entry = emit(c, OP_POP, 0);
    insert(&c->functions, name, (int64_t)entry);
    c->locals.len = 0;
    expect(c, "(");
    while (!accept(c, ")")) {
        if (c->locals.len > 0)
            expect(c, ",");
        struct text param = expect_name(c);
        insert(&c->locals, param, c->locals.len);
    }
    block(c);
    emit(c, OP_PUSH, 0);
    emit(c, OP_RET, 0);
    c->code[entry + 1] = c->locals.len;
}

static int64_t *cell(int64_t *memory, int64_t i)
{
    if (i < 0 || i >= MEMORY_SIZE)
        fail("address %" PRId64 " out of range", i);
    return &memory[i];
}

static int64_t run(const int64_t *code, int64_t entry, int64_t argument, int64_t *stack, int64_t *memory)
{
    int64_t steps = 0, fp = 0;
    int64_t locals = code[entry + 1];
    stack[0] = argument;
    stack[locals] = -1;
    int64_t sp = locals + 3;
    int64_t pc = entry + 2;
    while (pc >= 0) {
        int64_t op = code[pc], arg = code[pc + 1];
        pc += 2;
        steps++;
        if (sp + 32 >= STACK_SIZE)
            fail("stack overflow");
        switch (op) {
        case OP_PUSH: stack[sp++] = arg; break;
        case OP_LOAD: stack[sp++] = stack[fp + arg]; break;
        case OP_STORE: stack[fp + arg] = stack[--sp]; break;
        case OP_ADD: sp--; stack[sp - 1] += stack[sp]; break;
        case OP_SUB: sp--; stack[sp - 1] -= stack[sp]; break;
        case OP_MUL: sp--; stack[sp - 1] *= stack[sp]; break;
        case OP_DIV:
            if (stack[--sp] == 0)
                fail("division by zero");
            stack[sp - 1] /= stack[sp];
            break;
        case OP_MOD:
            if (stack[--sp] == 0)
                fail("division by zero");
            stack[sp - 1] %= stack[sp];
            break;
        case OP_LT: sp--; stack[sp - 1] = stack[sp - 1] < stack[sp]; break;
        case OP_LE: sp--; stack[sp - 1] = stack[sp - 1] <= stack[sp]; break;
        case OP_EQ: sp--; stack[sp - 1] = stack[sp - 1] == stack[sp]; break;
        case OP_NE: sp--; stack[sp - 1] = stack[sp - 1] != stack[sp]; break;
        case OP_JMP: pc = arg; break;
        case OP_JZ:
            if (stack[--sp] == 0)
                pc = arg;
            break;
        case OP_CALL: {
            int64_t target = arg / 16, base = sp - arg % 16, count = code[target + 1];
            if (base + count + 32 >= STACK_SIZE)
                fail("stack overflow");
            stack[base + count] = pc;
            stack[base + count + 1] = fp;
            stack[base + count + 2] = locals;
            fp = base;
            locals = count;
            sp = base + count + 3;
            pc = target + 2;
            break;
        }
        case OP_RET: {
            int64_t result = stack[sp - 1], link = fp + locals;
            pc = stack[link];
            stack[fp] = result;
            sp = fp + 1;
            fp = stack[link + 1];
            locals = stack[link + 2];
            break;
        }
        case OP_PRINT: printf("%" PRId64 "\n", stack[--sp]); break;
        case OP_GET: stack[sp - 1] = *cell(memory, stack[sp - 1]); break;
        case OP_SET:
            sp -= 2;
            *cell(memory, stack[sp]) = stack[sp + 1];
            break;
        default: fail("bad opcode %" PRId64, op);
        }
    }
    return steps;
}

static void execute(const char *src, int64_t argument, int64_t *stack, int64_t *memory)
{
    static struct compiler c;
    c = (struct compiler){.src = src};
    if (setjmp(on_error) == 0) {
        advance(&c);
        while (c.kind != T_END)
            function(&c);
        int64_t entry = lookup(&c.functions, (struct text){"main", 4}, "function");
        int64_t steps = run(c.code, entry, argument, stack, memory);
        printf("code %zu steps %" PRId64 "\n", c.len, steps);
    } else {
        printf("error: %s\n", error_text);
    }
    free(c.code);
}

static const char PROGRAM[] =
    "fn collatz(n) {\n"
    "  steps = 0;\n"
    "  while n != 1 {\n"
    "    if n % 2 == 0 { n = n / 2; } else { n = 3 * n + 1; }\n"
    "    steps = steps + 1;\n"
    "  }\n"
    "  return steps;\n"
    "}\n"
    "fn fib(n) {\n"
    "  if n < 2 { return n; }\n"
    "  return fib(n - 1) + fib(n - 2);\n"
    "}\n"
    "fn sieve(limit) {\n"
    "  i = 0;\n"
    "  while i < limit { mem[i] = 1; i = i + 1; }\n"
    "  i = 2;\n"
    "  count = 0;\n"
    "  while i < limit {\n"
    "    if mem[i] == 1 {\n"
    "      count = count + 1;\n"
    "      j = i * i;\n"
    "      while j < limit { mem[j] = 0; j = j + i; }\n"
    "    }\n"
    "    i = i + 1;\n"
    "  }\n"
    "  return count;\n"
    "}\n"
    "fn main(n) {\n"
    "  best = 0; at = 0; i = 1;\n"
    "  while i <= n {\n"
    "    steps = collatz(i);\n"
    "    if best < steps { best = steps; at = i; }\n"
    "    i = i + 1;\n"
    "  }\n"
    "  print at;\n"
    "  print best;\n"
    "  k = 0; total = 0;\n"
    "  while k < n { total = total + fib(k % 21); k = k + 11; }\n"
    "  print total;\n"
    "  print sieve(n * 2);\n"
    "}\n";

int main(int argc, char **argv)
{
    int64_t n = argc > 1 ? atoll(argv[1]) : 300;
    int64_t *stack = calloc(STACK_SIZE, sizeof *stack);
    int64_t *memory = calloc(MEMORY_SIZE, sizeof *memory);
    if (!stack || !memory)
        return 1;
    execute(PROGRAM, n, stack, memory);
    execute("fn main(n) { return n / (n - n); }", n, stack, memory);
    execute("fn f(n) { return f(n + 1); } fn main(n) { return f(n); }", n, stack, memory);
    execute("fn main(n) { mem[0 - 1] = n; }", n, stack, memory);
    execute("fn main(n) { return x; }", n, stack, memory);
    execute("fn main(n) { print (n + 1; }", n, stack, memory);
    execute("fn main(n) { while n {", n, stack, memory);
    execute("fn helper() { }", n, stack, memory);
    free(stack);
    free(memory);
    return 0;
}
