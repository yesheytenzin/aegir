#include "driver/driver.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "ast/ast.h"
#include "codegen/emit_c.h"
#include "common/arena.h"
#include "common/diag.h"
#include "common/io.h"
#include "common/source.h"
#include "common/util.h"
#include "ir/bytecode.h"
#include "ir/lower.h"
#include "ir/optimize.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "verify/verify.h"
#include "vm/vm.h"

#define MAX_SOURCE_SIZE 16777216u
#define MAX_SOURCE_READ (MAX_SOURCE_SIZE + 1u)

#ifndef AEGIR_VERSION
#define AEGIR_VERSION "0.4.0-m3"
#endif
static const char *const VERSION_LINE = "aegir " AEGIR_VERSION "\n";
static const char *const USAGE_LINE =
    "usage: lang run <file.agr> [--release] [-- args...] | "
    "lang build <file.agr> [-o <path>] [--emit=c|ir] [-O0..-O3] "
    "[--release] [--no-check-elision] [--backend=c] [--link <obj>] | "
    "lang check <file.agr> | lang version | lang --help\n";
static const char *const HELP_TEXT =
    "lang - Aegir compiler, VM, and native C backend (M2)\n"
    "\n"
    "usage:\n"
    "  lang run <file.agr> [--release] [-- args...]\n"
    "  lang build <file.agr> [-o <path>] [--emit=c|ir] [-O0..-O3]\n"
    "             [--release] [--no-check-elision] [--backend=c]\n"
    "             [--link <obj-or-lib>]\n"
    "  lang check <file.agr>\n"
    "  lang version\n"
    "  lang --help\n"
    "\n"
    "commands:\n"
    "  run      compile and execute a single .agr file (VM by default;\n"
    "           --release builds and runs the native C backend)\n"
    "  build    compile a single .agr file to a native executable via C\n"
    "  check    parse and typecheck a single .agr file without executing it\n"
    "  version  print the compiler version\n"
    "  --help   print this help text\n";

typedef struct CompileResult {
    SourceFile src;
    Arena arena;
    TokenList tokens;
    Program *prog;
    uint8_t *data;
} CompileResult;

typedef enum StageId {
    STAGE_LEX = 0,
    STAGE_PARSE,
    STAGE_SEMA,
    STAGE_IR,
    STAGE_LOWER,
    STAGE_OPT,
    STAGE_VERIFY,
    STAGE_EMIT,
    STAGE_CC,
    STAGE_LINK,
    STAGE_COUNT
} StageId;

typedef struct StageTimes {
    double ms[STAGE_COUNT];
} StageTimes;

static void err_str(const char *s);

static const char *const STAGE_NAMES[STAGE_COUNT] = {
    "lex", "parse", "sema", "ir", "lower", "opt", "verify", "emit", "cc",
    "link"
};

static double timing_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0.0;
    }
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

static void timing_add(StageTimes *st, StageId id, double start_ms) {
    if (st != NULL) {
        st->ms[id] += timing_now_ms() - start_ms;
    }
}

static void timing_output(const StageTimes *st, bool verbose, bool json) {
    int i;
    if (!verbose || st == NULL) {
        return;
    }
    if (json) {
        err_str("{\"schema_version\":1,\"timings\":{");
        for (i = 0; i < (int)STAGE_COUNT; i++) {
            char buf[96];
            snprintf(buf, sizeof(buf), "%s\"%s_ms\":%.3f", i == 0 ? "" : ",",
                     STAGE_NAMES[i], st->ms[i]);
            err_str(buf);
        }
        err_str("}}\n");
    } else {
        for (i = 0; i < (int)STAGE_COUNT; i++) {
            char buf[96];
            snprintf(buf, sizeof(buf), "timing: %s %.3fms\n",
                     STAGE_NAMES[i], st->ms[i]);
            err_str(buf);
        }
    }
}

static bool g_json_diags = false;

static void err_str(const char *s) {
    (void)io_write_all(2, s, strlen(s));
}

static void emit_source_diag(const char *path, const SourceFile *src,
                             const Diag *diag) {
    if (g_json_diags) {
        diag_render_json(path, src, diag);
    } else {
        diag_render(path, src, diag);
    }
}

static int usage_error(const char *message) {
    err_str("lang: error: ");
    err_str(message);
    err_str("\n");
    err_str(USAGE_LINE);
    return 2;
}

static int usage_error_quoted(const char *prefix, const char *tok,
                              const char *suffix) {
    err_str("lang: error: ");
    err_str(prefix);
    err_str(tok);
    err_str(suffix);
    err_str("\n");
    err_str(USAGE_LINE);
    return 2;
}

static int usage_error_read(const char *path, int err_no) {
    const char *reason = strerror(err_no);
    err_str("lang: error: cannot read '");
    err_str(path);
    err_str("': ");
    err_str(reason != NULL ? reason : "unknown error");
    err_str("\n");
    err_str(USAGE_LINE);
    return 2;
}

static bool has_agr_extension(const char *path) {
    size_t n = strlen(path);
    return n >= 4 && memcmp(path + n - 4, ".agr", 4) == 0;
}

static bool read_source_file(const char *path, uint8_t **out_data,
                             size_t *out_len, bool *out_too_large,
                             int *err_no) {
    int fd = open(path, O_RDONLY);
    size_t cap = 8192;
    uint8_t *buf;
    size_t len = 0;
    bool too_large = false;

    *out_data = NULL;
    *out_len = 0;
    *out_too_large = false;
    *err_no = 0;
    if (fd < 0) {
        *err_no = errno;
        return false;
    }
    buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        (void)close(fd);
        internal_error_fatal("out of memory reading source");
    }
    for (;;) {
        ssize_t n;
        if (len == cap) {
            size_t new_cap;
            uint8_t *tmp;
            if (cap >= MAX_SOURCE_READ) {
                too_large = true;
                break;
            }
            new_cap = cap * 2u;
            if (new_cap > MAX_SOURCE_READ) {
                new_cap = MAX_SOURCE_READ;
            }
            tmp = (uint8_t *)realloc(buf, new_cap);
            if (tmp == NULL) {
                free(buf);
                (void)close(fd);
                internal_error_fatal("out of memory reading source");
            }
            buf = tmp;
            cap = new_cap;
        }
        n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            *err_no = errno;
            free(buf);
            (void)close(fd);
            return false;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
        if (len > MAX_SOURCE_SIZE) {
            too_large = true;
            break;
        }
    }
    (void)close(fd);
    *out_data = buf;
    *out_len = len;
    *out_too_large = too_large;
    return true;
}

static void report_too_large(const char *path, uint8_t *buf, size_t len) {
    size_t content_start = 0;
    size_t line_end;
    SourceFile src;
    Diag diag;
    size_t *line_starts;

    if (len >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) {
        content_start = 3;
    }
    line_end = content_start;
    while (line_end < len && buf[line_end] != (uint8_t)'\n') {
        line_end++;
    }
    memset(&src, 0, sizeof(src));
    src.data = buf;
    src.len = line_end;
    src.content_start = content_start;
    line_starts = (size_t *)xmalloc_or_fatal(sizeof(size_t));
    line_starts[0] = content_start;
    src.line_starts = line_starts;
    src.line_count = 1;
    src.line_cap = 1;
    diag_clear(&diag);
    (void)diag_set(&diag, E0205, content_start,
                   "source file exceeds 16777216 bytes");
    emit_source_diag(path, &src, &diag);
    free(src.line_starts);
}

static void compile_result_destroy(CompileResult *c) {
    token_list_free(&c->tokens);
    arena_destroy(&c->arena);
    source_destroy(&c->src);
    memset(c, 0, sizeof(*c));
}

/* Returns 0 on success, 1 on diagnostic, 2 on usage error. */
static int compile_source_path(const char *path, CompileResult *out,
                               StageTimes *st) {
    uint8_t *data = NULL;
    double t0;
    diag_set_input_path(path);
    size_t len = 0;
    bool too_large = false;
    int err_no = 0;
    Diag diag;

    memset(out, 0, sizeof(*out));
    if (!has_agr_extension(path)) {
        return usage_error("input file must have .agr extension");
    }
    if (!read_source_file(path, &data, &len, &too_large, &err_no)) {
        return usage_error_read(path, err_no);
    }
    if (too_large) {
        report_too_large(path, data, len);
        free(data);
        return 1;
    }
    out->data = data;
    source_init_take(&out->src, data, len);
    arena_init(&out->arena);
    diag_clear(&diag);
    memset(&out->tokens, 0, sizeof(out->tokens));
    t0 = timing_now_ms();
    if (!lex_source(&out->src, &out->arena, &out->tokens, &diag)) {
        timing_add(st, STAGE_LEX, t0);
        emit_source_diag(path, &out->src, &diag);
        compile_result_destroy(out);
        return 1;
    }
    timing_add(st, STAGE_LEX, t0);
    t0 = timing_now_ms();
    if (!parse_source(&out->src, &out->tokens, &out->arena, &diag,
                      &out->prog)) {
        timing_add(st, STAGE_PARSE, t0);
        emit_source_diag(path, &out->src, &diag);
        compile_result_destroy(out);
        return 1;
    }
    timing_add(st, STAGE_PARSE, t0);
    t0 = timing_now_ms();
    if (!sema_check(out->prog, &out->src, &out->arena, &diag)) {
        timing_add(st, STAGE_SEMA, t0);
        emit_source_diag(path, &out->src, &diag);
        compile_result_destroy(out);
        return 1;
    }
    timing_add(st, STAGE_SEMA, t0);
    return 0;
}

static int run_vm_program(const Program *prog, const SourceFile *src,
                          const char *path, StageTimes *st) {
    BcModule *m1 = NULL;
    double t0;
    BcModule m2;
    BcBuffer bytes;
    const char *err = NULL;
    int result = 1;

    memset(&bytes, 0, sizeof(bytes));
    bc_module_init(&m2);
    t0 = timing_now_ms();
    if (!ir_lower_program(prog, src, &m1, &err)) {
        timing_add(st, STAGE_IR, t0);
        internal_error_report(err != NULL ? err : "lowering failed");
        goto done;
    }
    timing_add(st, STAGE_IR, t0);
    t0 = timing_now_ms();
    if (!bc_encode(m1, &bytes, &err)) {
        timing_add(st, STAGE_LOWER, t0);
        internal_error_report(err != NULL ? err : "encoding failed");
        goto done;
    }
    if (!bc_decode(bytes.data, bytes.len, &m2, &err)) {
        timing_add(st, STAGE_LOWER, t0);
        internal_error_report(err != NULL ? err : "decoding failed");
        goto done;
    }
    timing_add(st, STAGE_LOWER, t0);
    t0 = timing_now_ms();
    if (!bc_verify(&m2, &err)) {
        timing_add(st, STAGE_VERIFY, t0);
        internal_error_report(err != NULL ? err : "verification failed");
        goto done;
    }
    timing_add(st, STAGE_VERIFY, t0);
    {
        VmResult vr = vm_run_ex(&m2, path);
        if (vr.trapped) {
            result = 101;
        } else {
            result = (int)((uint32_t)vr.exit_value & 0xFFu);
        }
    }
done:
    if (m1 != NULL) {
        bc_module_destroy(m1);
        free(m1);
    }
    bc_buffer_free(&bytes);
    bc_module_destroy(&m2);
    return result;
}

static int compile_check_only(const char *path, StageTimes *st) {
    CompileResult c;
    int rc = compile_source_path(path, &c, st);
    if (rc != 0) {
        return rc;
    }
    compile_result_destroy(&c);
    return 0;
}

static int run_vm_file(const char *path, StageTimes *st) {
    CompileResult c;
    int rc = compile_source_path(path, &c, st);
    if (rc != 0) {
        return rc;
    }
    rc = run_vm_program(c.prog, &c.src, path, st);
    compile_result_destroy(&c);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Native backend driver                                               */
/* ------------------------------------------------------------------ */

typedef struct BuildOptions {
    const char *input;
    const char *output;
    const char *emit; /* "c", "ir", or NULL */
    int opt_level;
    bool check_elision;
    bool release;
    bool verbose;
    bool json;
    const char *links[16];
    size_t nlinks;
} BuildOptions;

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1u;
    char *copy = (char *)xmalloc_or_fatal(n);
    memcpy(copy, s, n);
    return copy;
}

static bool path_exists(const char *path) {
    return access(path, R_OK) == 0;
}

static char *path_join(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    size_t need;
    char *out;
    bool slash = la > 0 && a[la - 1u] != '/';
    if (util_add_overflow(la, lb, &need) ||
        util_add_overflow(need, slash ? 2u : 1u, &need)) {
        internal_error_fatal("path length overflow");
    }
    out = (char *)xmalloc_or_fatal(need);
    memcpy(out, a, la);
    if (slash) {
        out[la] = '/';
        memcpy(out + la + 1u, b, lb + 1u);
    } else {
        memcpy(out + la, b, lb + 1u);
    }
    return out;
}

static char *path_dirname_dup(const char *path) {
    const char *slash = strrchr(path, '/');
    size_t len;
    char *out;
    if (slash == NULL) {
        return xstrdup(".");
    }
    len = (size_t)(slash - path);
    if (len == 0) {
        len = 1;
    }
    out = (char *)xmalloc_or_fatal(len + 1u);
    memcpy(out, path, len);
    out[len] = '\0';
    return out;
}

static char *self_dir(void) {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    if (n > 0) {
        buf[n] = '\0';
        return path_dirname_dup(buf);
    }
    return xstrdup(".");
}

static bool ensure_parent_dirs(const char *path) {
    size_t len = strlen(path);
    char *tmp = (char *)xmalloc_or_fatal(len + 1u);
    size_t i;
    memcpy(tmp, path, len + 1u);
    for (i = 1; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (tmp[0] != '\0') {
                if (mkdir(tmp, 0777) != 0 && errno != EEXIST) {
                    free(tmp);
                    return false;
                }
            }
            tmp[i] = '/';
        }
    }
    free(tmp);
    return true;
}

static bool write_file(const char *path, const char *data, size_t len) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = true;
    size_t off = 0;
    if (fd < 0) {
        return false;
    }
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            ok = false;
            break;
        }
        if (n == 0) {
            ok = false;
            break;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0) {
        ok = false;
    }
    return ok;
}

static int wait_child(pid_t pid) {
    int status = 0;
    for (;;) {
        pid_t r = waitpid(pid, &status, 0);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            return -1;
        }
        break;
    }
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        return 128 + WTERMSIG(status);
    }
    return 1;
}

static int run_process(char *const argv[]) {
    pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }
    return wait_child(pid);
}

static bool locate_runtime(const char *selfd, char **out_include_dir,
                           char **out_lib, char **out_rt_src) {
    const char *env_dir = getenv("AEGIR_RUNTIME_DIR");
    const char *env_lib = getenv("AEGIR_RT_LIB");
    char *inc = NULL;
    char *lib = NULL;
    char *src = NULL;
    char *cand;
    char *up;

    *out_include_dir = NULL;
    *out_lib = NULL;
    *out_rt_src = NULL;
    if (env_dir != NULL && env_dir[0] != '\0') {
        cand = path_join(env_dir, "rt.h");
        if (path_exists(cand)) {
            inc = xstrdup(env_dir);
            free(cand);
        } else {
            free(cand);
        }
    }
    if (inc == NULL) {
        cand = path_join(selfd, "..");
        up = cand;
        cand = path_join(up, "..");
        free(up);
        up = cand;
        cand = path_join(up, "src/runtime/rt.h");
        {
            char *incdir = path_join(up, "src/runtime");
            if (path_exists(cand)) {
                inc = incdir;
            } else {
                free(incdir);
            }
        }
        free(cand);
        free(up);
    }
    if (inc == NULL) {
        cand = path_join("src/runtime", "rt.h");
        if (path_exists(cand)) {
            inc = xstrdup("src/runtime");
        }
        free(cand);
    }
    if (inc == NULL) {
        return false;
    }
    if (env_lib != NULL && env_lib[0] != '\0' && path_exists(env_lib)) {
        lib = xstrdup(env_lib);
    }
    if (lib == NULL) {
        cand = path_join(selfd, "librt.a");
        if (path_exists(cand)) {
            lib = cand;
        } else {
            free(cand);
        }
    }
    if (lib == NULL) {
        cand = path_join(inc, "rt.c");
        if (path_exists(cand)) {
            src = cand;
        } else {
            free(cand);
        }
    }
    if (lib == NULL && src == NULL) {
        free(inc);
        return false;
    }
    *out_include_dir = inc;
    *out_lib = lib;
    *out_rt_src = src;
    return true;
}

static char *make_temp_dir(void) {
    const char *base = getenv("TMPDIR");
    char *tmpl;
    if (base == NULL || base[0] == '\0') {
        base = "/tmp";
    }
    tmpl = path_join(base, "aegir-cc-XXXXXX");
    if (mkdtemp(tmpl) == NULL) {
        free(tmpl);
        return NULL;
    }
    return tmpl;
}

static void remove_temp_dir3(const char *dir, const char *f1,
                             const char *f2, const char *f3) {
    if (dir != NULL) {
        const char *names[3];
        size_t i;
        names[0] = f1;
        names[1] = f2;
        names[2] = f3;
        for (i = 0; i < 3; i++) {
            if (names[i] != NULL) {
                char *p = path_join(dir, names[i]);
                (void)unlink(p);
                free(p);
            }
        }
        (void)rmdir(dir);
    }
}

static int invoke_cc_compile(const char *gen_c, const char *obj_path,
                             int opt_level, const char *include_dir,
                             const char *tmpdir) {
    enum { MAX_ARGS = 64 };
    char *argv[MAX_ARGS];
    int n = 0;
    int i;
    char *cc_env = getenv("CC");
    char *c_arg = xstrdup(cc_env != NULL && cc_env[0] != '\0' ? cc_env : "cc");
    char *opt = xstrdup(opt_level <= 0 ? "-O0" :
                        opt_level == 1 ? "-O1" :
                        opt_level == 2 ? "-O2" : "-O3");
    char *incflag = (char *)xmalloc_or_fatal(strlen(include_dir) + 3u);
    char *mapflag = (char *)xmalloc_or_fatal(strlen(tmpdir) + 64u);
    int rc;
    sprintf(incflag, "-I%s", include_dir);
    sprintf(mapflag, "-fdebug-prefix-map=%s=aegir-build", tmpdir);
    argv[n++] = c_arg;
    argv[n++] = xstrdup("-std=c11");
    argv[n++] = opt;
    argv[n++] = xstrdup("-Wall");
    argv[n++] = xstrdup("-Wextra");
    argv[n++] = xstrdup("-Werror");
    argv[n++] = xstrdup("-Wno-infinite-recursion");
    argv[n++] = xstrdup("-D_POSIX_C_SOURCE=200809L");
    argv[n++] = xstrdup("-g");
    argv[n++] = mapflag;
    argv[n++] = incflag;
#ifdef AEGIR_CONFIG_ASAN
    argv[n++] = xstrdup("-fsanitize=address,undefined");
    argv[n++] = xstrdup("-fno-sanitize-recover=all");
    argv[n++] = xstrdup("-fno-omit-frame-pointer");
#endif
#ifdef AEGIR_CONFIG_TSAN
    argv[n++] = xstrdup("-fsanitize=thread");
#endif
    argv[n++] = xstrdup("-c");
    argv[n++] = xstrdup(gen_c);
    argv[n++] = xstrdup("-o");
    argv[n++] = xstrdup(obj_path);
    argv[n] = NULL;
    rc = run_process(argv);
    for (i = 0; i < n; i++) {
        free(argv[i]);
    }
    return rc;
}

static int invoke_cc_link(const char *obj_path, const char *out_path,
                          const char *rt_lib, const char *rt_src,
                          const char *const *links, size_t nlinks) {
    enum { MAX_ARGS = 64 };
    char *argv[MAX_ARGS];
    int n = 0;
    int i;
    int rc;
    char *cc_env = getenv("CC");
    char *c_arg = xstrdup(cc_env != NULL && cc_env[0] != '\0' ? cc_env : "cc");
    argv[n++] = c_arg;
    argv[n++] = xstrdup("-std=c11");
#ifdef AEGIR_CONFIG_ASAN
    argv[n++] = xstrdup("-fsanitize=address,undefined");
    argv[n++] = xstrdup("-fno-sanitize-recover=all");
#endif
#ifdef AEGIR_CONFIG_TSAN
    argv[n++] = xstrdup("-fsanitize=thread");
#endif
    argv[n++] = xstrdup(obj_path);
    if (rt_lib != NULL) {
        argv[n++] = xstrdup(rt_lib);
    } else {
        argv[n++] = xstrdup(rt_src);
    }
    for (i = 0; (size_t)i < nlinks && n < MAX_ARGS - 6; i++) {
        argv[n++] = xstrdup(links[i]);
    }
    argv[n++] = xstrdup("-pthread");
    argv[n++] = xstrdup("-o");
    argv[n++] = xstrdup(out_path);
    argv[n] = NULL;
    rc = run_process(argv);
    for (i = 0; i < n; i++) {
        free(argv[i]);
    }
    return rc;
}

static char *default_output_path(const char *input, int opt_level) {
    const char *base = strrchr(input, '/');
    size_t len;
    char *stem;
    char *path;
    base = base == NULL ? input : base + 1;
    len = strlen(base);
    if (len >= 4 && strcmp(base + len - 4, ".agr") == 0) {
        len -= 4;
    }
    if (len == 0) {
        len = 1;
        base = "out";
    }
    stem = (char *)xmalloc_or_fatal(len + 1u);
    memcpy(stem, base, len);
    stem[len] = '\0';
    {
        const char *dir = opt_level <= 0 ? "build/debug" : "build/release";
        path = path_join(dir, stem);
    }
    free(stem);
    return path;
}

static int build_native(const BuildOptions *bo, bool run_after,
                        StageTimes *st) {
    CompileResult c;
    BcModule *mod = NULL;
    BcModule decoded;
    const char *err = NULL;
    OptStats stats;
    int rc;
    double t0;
    char *c_text = NULL;
    size_t c_len = 0;
    char *tmpdir = NULL;
    char *gen_c = NULL;
    char *gen_obj = NULL;
    char *out_path = NULL;
    char *selfd = NULL;
    char *inc_dir = NULL;
    char *rt_lib = NULL;
    char *rt_src = NULL;
    char *out_tmp = NULL;
    int result = 1;

    memset(&decoded, 0, sizeof(decoded));
    bc_module_init(&decoded);
    rc = compile_source_path(bo->input, &c, st);
    if (rc != 0) {
        return rc;
    }
    t0 = timing_now_ms();
    if (!ir_lower_program(c.prog, &c.src, &mod, &err)) {
        timing_add(st, STAGE_IR, t0);
        internal_error_report(err != NULL ? err : "lowering failed");
        goto done;
    }
    timing_add(st, STAGE_IR, t0);
    t0 = timing_now_ms();
    if (!bc_verify(mod, &err)) {
        timing_add(st, STAGE_VERIFY, t0);
        internal_error_report(err != NULL ? err : "verification failed");
        goto done;
    }
    timing_add(st, STAGE_VERIFY, t0);
    t0 = timing_now_ms();
    if (!optimize_module(mod, bo->opt_level, bo->check_elision, &stats,
                         &err)) {
        timing_add(st, STAGE_OPT, t0);
        internal_error_report(err != NULL ? err : "optimizer failed");
        goto done;
    }
    timing_add(st, STAGE_OPT, t0);
    t0 = timing_now_ms();
    if (!bc_verify(mod, &err)) {
        timing_add(st, STAGE_VERIFY, t0);
        internal_error_report(err != NULL ? err : "verification failed");
        goto done;
    }
    timing_add(st, STAGE_VERIFY, t0);
    t0 = timing_now_ms();
    if (bo->emit != NULL && strcmp(bo->emit, "ir") == 0) {
        if (!bc_format_ir(mod, &c_text, &c_len, &err)) {
            timing_add(st, STAGE_EMIT, t0);
            internal_error_report(err != NULL ? err : "IR dump failed");
            goto done;
        }
        timing_add(st, STAGE_EMIT, t0);
        if (!io_write_all(1, c_text, c_len)) {
            result = 1;
            goto done;
        }
        result = 0;
        goto done;
    }
    {
        EmitCOptions eo;
        memset(&eo, 0, sizeof(eo));
        eo.source_path = bo->input;
        if (!emit_c_module(mod, &eo, &c_text, &c_len, &err)) {
            timing_add(st, STAGE_EMIT, t0);
            internal_error_report(err != NULL ? err : "C emission failed");
            goto done;
        }
    }
    timing_add(st, STAGE_EMIT, t0);
    if (bo->emit != NULL && strcmp(bo->emit, "c") == 0) {
        if (!io_write_all(1, c_text, c_len)) {
            result = 1;
            goto done;
        }
        result = 0;
        goto done;
    }
    tmpdir = make_temp_dir();
    if (tmpdir == NULL) {
        err_str("lang: error: cannot create temporary directory\n");
        goto done;
    }
    gen_c = path_join(tmpdir, "gen.c");
    gen_obj = path_join(tmpdir, "gen.o");
    if (!write_file(gen_c, c_text, c_len)) {
        err_str("lang: error: cannot write generated C\n");
        goto done;
    }
    selfd = self_dir();
    if (!locate_runtime(selfd, &inc_dir, &rt_lib, &rt_src)) {
        err_str("lang: error: cannot locate Aegir runtime (librt.a/rt.h)\n");
        goto done;
    }
    if (run_after) {
        out_path = path_join(tmpdir, "aegir_prog");
        out_tmp = path_join(tmpdir, "aegir_prog.tmp");
    } else {
        out_path = bo->output != NULL ? xstrdup(bo->output)
                                      : default_output_path(bo->input,
                                                            bo->opt_level);
        size_t need;
        if (!ensure_parent_dirs(out_path)) {
            err_str("lang: error: cannot create output directory\n");
            goto done;
        }
        {
            const char *slash = strrchr(out_path, '/');
            if (slash != NULL) {
                size_t dlen = (size_t)(slash - out_path) + 1u;
                size_t tail = strlen(slash + 1);
                char *dirpart = (char *)xmalloc_or_fatal(dlen + 1u);
                char *tmpname;
                memcpy(dirpart, out_path, dlen);
                dirpart[dlen] = '\0';
                tmpname = (char *)xmalloc_or_fatal(dlen + 1u + tail + 16u);
                sprintf(tmpname, "%s.%s.tmp.%ld", dirpart, slash + 1,
                        (long)getpid());
                out_tmp = tmpname;
                free(dirpart);
            } else {
                size_t tail = strlen(out_path);
                out_tmp = (char *)xmalloc_or_fatal(tail + 24u);
                sprintf(out_tmp, "%s.tmp.%ld", out_path, (long)getpid());
            }
        }
        (void)need;
    }
    t0 = timing_now_ms();
    rc = invoke_cc_compile(gen_c, gen_obj, bo->opt_level, inc_dir, tmpdir);
    timing_add(st, STAGE_CC, t0);
    if (rc != 0) {
        err_str("lang: error: C compiler failed\n");
        goto done;
    }
    t0 = timing_now_ms();
    rc = invoke_cc_link(gen_obj, out_tmp, rt_lib, rt_src, bo->links,
                        bo->nlinks);
    timing_add(st, STAGE_LINK, t0);
    if (rc != 0) {
        err_str("lang: error: C compiler failed\n");
        goto done;
    }
    if (rename(out_tmp, out_path) != 0) {
        err_str("lang: error: cannot write output executable\n");
        goto done;
    }
    if (run_after) {
        char *child_argv[2];
        child_argv[0] = out_path;
        child_argv[1] = NULL;
        result = run_process(child_argv);
    } else {
        result = 0;
    }

done:
    if (mod != NULL) {
        bc_module_destroy(mod);
        free(mod);
    }
    bc_module_destroy(&decoded);
    free(c_text);
    if (out_tmp != NULL) {
        (void)unlink(out_tmp);
    }
    remove_temp_dir3(tmpdir, "gen.c", "gen.o",
                     run_after ? "aegir_prog" : NULL);
    free(tmpdir);
    free(gen_c);
    free(gen_obj);
    free(out_path);
    free(out_tmp);
    free(selfd);
    free(inc_dir);
    free(rt_lib);
    free(rt_src);
    compile_result_destroy(&c);
    return result;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static int cmd_build(int argc, char **argv) {
    BuildOptions bo;
    StageTimes st;
    int i = 2;
    int rc;
    memset(&bo, 0, sizeof(bo));
    memset(&st, 0, sizeof(st));
    bo.opt_level = 2;
    bo.check_elision = true;
    while (i < argc) {
        const char *tok = argv[i];
        if (strcmp(tok, "--release") == 0) {
            bo.release = true;
            if (bo.opt_level < 2) {
                bo.opt_level = 2;
            }
            i++;
        } else if (strcmp(tok, "-v") == 0) {
            bo.verbose = true;
            i++;
        } else if (strcmp(tok, "--json") == 0) {
            bo.json = true;
            i++;
        } else if (strncmp(tok, "-O", 2) == 0 && tok[2] != '\0' &&
                   tok[3] == '\0' && tok[2] >= '0' && tok[2] <= '3') {
            bo.opt_level = tok[2] - '0';
            i++;
        } else if (strcmp(tok, "--no-check-elision") == 0) {
            bo.check_elision = false;
            i++;
        } else if (strcmp(tok, "--backend=c") == 0) {
            i++;
        } else if (strncmp(tok, "--backend=", 10) == 0) {
            return usage_error_quoted("unknown backend '", tok + 10, "'");
        } else if (strcmp(tok, "--emit=c") == 0) {
            bo.emit = "c";
            i++;
        } else if (strcmp(tok, "--emit=ir") == 0) {
            bo.emit = "ir";
            i++;
        } else if (strcmp(tok, "--emit") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--emit'");
            }
            if (strcmp(argv[i + 1], "c") == 0) {
                bo.emit = "c";
            } else if (strcmp(argv[i + 1], "ir") == 0) {
                bo.emit = "ir";
            } else {
                return usage_error_quoted("unknown emit mode '", argv[i + 1],
                                          "'");
            }
            i += 2;
        } else if (strcmp(tok, "-o") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '-o'");
            }
            bo.output = argv[i + 1];
            i += 2;
        } else if (strcmp(tok, "--link") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--link'");
            }
            if (bo.nlinks >= sizeof(bo.links) / sizeof(bo.links[0])) {
                return usage_error("too many --link inputs");
            }
            bo.links[bo.nlinks++] = argv[i + 1];
            i += 2;
        } else if (tok[0] == '-') {
            return usage_error_quoted("unknown option '", tok, "'");
        } else if (bo.input == NULL) {
            bo.input = tok;
            i++;
        } else {
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
    }
    if (bo.input == NULL) {
        return usage_error("missing input file");
    }
    if (bo.emit != NULL && bo.output != NULL) {
        return usage_error("-o cannot be combined with --emit");
    }
    if (bo.json && bo.emit != NULL) {
        return usage_error("--json cannot be combined with --emit");
    }
    g_json_diags = bo.json;
    rc = build_native(&bo, false, &st);
    g_json_diags = false;
    if (rc == 0 && bo.json) {
        diag_render_json(bo.input, NULL, NULL);
    }
    timing_output(&st, bo.verbose, bo.json);
    return rc;
}

static int cmd_run(int argc, char **argv) {
    const char *path = NULL;
    bool release = false;
    bool verbose = false;
    bool json = false;
    StageTimes st;
    int i = 2;
    int rc;
    bool saw_dashdash = false;
    memset(&st, 0, sizeof(st));
    while (i < argc) {
        const char *tok = argv[i];
        if (saw_dashdash) {
            break;
        }
        if (strcmp(tok, "--") == 0) {
            saw_dashdash = true;
            break;
        }
        if (strcmp(tok, "--release") == 0) {
            release = true;
            i++;
            continue;
        }
        if (strcmp(tok, "-v") == 0) {
            verbose = true;
            i++;
            continue;
        }
        if (strcmp(tok, "--json") == 0) {
            json = true;
            i++;
            continue;
        }
        if (tok[0] == '-') {
            return usage_error_quoted("unknown option '", tok, "'");
        }
        if (path == NULL) {
            path = tok;
            i++;
        } else {
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
    }
    if (path == NULL) {
        return usage_error("missing input file");
    }
    if (release) {
        BuildOptions bo;
        memset(&bo, 0, sizeof(bo));
        bo.input = path;
        bo.opt_level = 2;
        bo.check_elision = true;
        bo.release = true;
        bo.verbose = verbose;
        bo.json = json;
        g_json_diags = json;
        rc = build_native(&bo, true, &st);
        g_json_diags = false;
        timing_output(&st, verbose, json);
        return rc;
    }
    if (saw_dashdash) {
        /* Remaining args are accepted and ignored (no argv builtin). */
    }
    g_json_diags = json;
    rc = run_vm_file(path, &st);
    g_json_diags = false;
    timing_output(&st, verbose, json);
    return rc;
}

static int cmd_check(int argc, char **argv) {
    const char *path = NULL;
    bool json = false;
    bool verbose = false;
    StageTimes st;
    int i = 2;
    int rc;
    memset(&st, 0, sizeof(st));
    while (i < argc) {
        const char *tok = argv[i];
        if (strcmp(tok, "--json") == 0) {
            json = true;
            i++;
        } else if (strcmp(tok, "-v") == 0) {
            verbose = true;
            i++;
        } else if (tok[0] == '-') {
            return usage_error_quoted("unknown option '", tok, "'");
        } else if (path == NULL) {
            path = tok;
            i++;
        } else {
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
    }
    if (path == NULL) {
        return usage_error("missing input file");
    }
    g_json_diags = json;
    rc = compile_check_only(path, &st);
    g_json_diags = false;
    if (json && rc == 0) {
        diag_render_json(path, NULL, NULL);
    }
    timing_output(&st, verbose, json);
    return rc;
}

static int cmd_verify(int argc, char **argv) {
    const char *path = NULL;
    VerifyOptions opts;
    VerifyReport *report = NULL;
    CompileResult c;
    StageTimes st;
    bool verbose = false;
    double t0;
    int i = 2;
    int rc;
    memset(&opts, 0, sizeof(opts));
    memset(&st, 0, sizeof(st));
    opts.timeout_ms = 2000;
    opts.build_dir = "build/verify";
    while (i < argc) {
        const char *tok = argv[i];
        if (strcmp(tok, "-v") == 0) {
            verbose = true;
            i++;
        } else if (strcmp(tok, "--list") == 0) {
            opts.list = true;
            i++;
        } else if (strcmp(tok, "--json") == 0) {
            opts.json = true;
            i++;
        } else if (strcmp(tok, "--no-cache") == 0) {
            opts.no_cache = true;
            i++;
        } else if (strcmp(tok, "--allow-runtime") == 0) {
            opts.allow_runtime = true;
            i++;
        } else if (strcmp(tok, "--timeout") == 0) {
            char *end = NULL;
            long v;
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--timeout'");
            }
            errno = 0;
            v = strtol(argv[i + 1], &end, 10);
            if (errno != 0 || end == argv[i + 1] || *end != '\0' || v <= 0) {
                return usage_error_quoted("invalid timeout '", argv[i + 1],
                                          "'");
            }
            opts.timeout_ms = v;
            i += 2;
        } else if (strncmp(tok, "--timeout=", 10) == 0) {
            const char *arg = tok + 10;
            char *end = NULL;
            long v;
            errno = 0;
            v = strtol(arg, &end, 10);
            if (errno != 0 || end == arg || *end != '\0' || v <= 0) {
                return usage_error_quoted("invalid timeout '", arg, "'");
            }
            opts.timeout_ms = v;
            i++;
        } else if (strcmp(tok, "--solver") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--solver'");
            }
            opts.solver = argv[i + 1];
            i += 2;
        } else if (strncmp(tok, "--solver=", 9) == 0) {
            opts.solver = tok + 9;
            i++;
        } else if (tok[0] == '-') {
            return usage_error_quoted("unknown option '", tok, "'");
        } else if (path == NULL) {
            path = tok;
            i++;
        } else {
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
    }
    if (path == NULL) {
        return usage_error("missing input file");
    }
    g_json_diags = opts.json;
    rc = compile_source_path(path, &c, &st);
    if (rc != 0) {
        g_json_diags = false;
        timing_output(&st, verbose, opts.json);
        return rc;
    }
    g_json_diags = false;
    t0 = timing_now_ms();
    rc = verify_run(c.prog, &c.src, path, &opts, &report);
    timing_add(&st, STAGE_VERIFY, t0);
    if (report != NULL) {
        if (opts.json) {
            verify_print_json(report, &opts);
        } else {
            verify_print_human(report, &opts);
        }
        verify_report_free(report);
    }
    compile_result_destroy(&c);
    timing_output(&st, verbose, opts.json);
    return rc;
}

int driver_main(int argc, char **argv) {
    const char *cmd;

    diag_set_context(AEGIR_VERSION, argc, argv);
    if (argc < 2) {
        return usage_error("missing command");
    }
    cmd = argv[1];

    if (strcmp(cmd, "version") == 0) {
        if (argc > 2) {
            const char *tok = argv[2];
            if (tok[0] == '-') {
                return usage_error_quoted("unknown option '", tok, "'");
            }
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
        if (!io_write_all(1, VERSION_LINE, strlen(VERSION_LINE))) {
            return 1;
        }
        return 0;
    }
    if (strcmp(cmd, "--help") == 0) {
        if (argc > 2) {
            const char *tok = argv[2];
            if (tok[0] == '-') {
                return usage_error_quoted("unknown option '", tok, "'");
            }
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
        if (!io_write_all(1, HELP_TEXT, strlen(HELP_TEXT))) {
            return 1;
        }
        return 0;
    }
    if (strcmp(cmd, "run") == 0) {
        return cmd_run(argc, argv);
    }
    if (strcmp(cmd, "build") == 0) {
        return cmd_build(argc, argv);
    }
    if (strcmp(cmd, "check") == 0) {
        return cmd_check(argc, argv);
    }
    if (strcmp(cmd, "verify") == 0) {
        return cmd_verify(argc, argv);
    }
    return usage_error_quoted("unknown command '", cmd, "'");
}
