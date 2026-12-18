#include "driver/driver.h"
#include "driver/frontend.h"

#include <dirent.h>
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
#include "ir/proof.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "verify/verify.h"
#include "runtime/rt.h"
#include "tools/fmt.h"
#include "tools/lint.h"
#include "tools/doc.h"
#include "tools/testcmd.h"
#include "tools/lsp.h"
#include "tools/pkg.h"
#include "vm/vm.h"

#ifndef AEGIR_VERSION
#define AEGIR_VERSION "0.6.0-m5"
#endif
static const char *const VERSION_LINE = "aegir " AEGIR_VERSION "\n";
static const char *const USAGE_LINE =
    "usage: lang <command> [options] [args] (see 'lang --help')\n"
    "commands: run build check verify fmt lint fix doc test lsp bench version "
    "add remove update tree fetch vendor audit\n";
static const char *const HELP_TEXT =
    "lang - Aegir compiler, VM, native C backend, and toolchain (M5)\n"
    "\n"
    "usage:\n"
    "  lang run <file.agr> [--release] [--json] [-v] [--locked]\n"
    "           [--offline] [--no-cache] [--features a,b] [-- args...]\n"
    "  lang build [<file.agr>] [-o <path>] [--emit=c|ir|header|proof] [-O0..-O3]\n"
    "             [--release] [--trap-frames] [--no-check-elision] [--backend=c]\n"
    "             [--link <obj-or-lib>] [--json] [-v] [--locked]\n"
    "             [--offline] [--no-cache] [--features a,b] [-j N]\n"
    "  lang check [<file.agr>] [--json] [-v] [--locked] [--offline]\n"
    "             [--features a,b]\n"
    "  lang verify <file.agr> [--list] [--json] [--no-cache]\n"
    "              [--timeout <ms>] [--solver <path>] [--allow-runtime] [-v]\n"
    "  lang fmt [files...] [--check] [--stdin] [--json] [--line-width=N]\n"
    "  lang lint <files...> [--json] [--fix] [--allow W####] [--deny W####]\n"
    "  lang fix [files...] [--rule <name>] [--check] [--json] [--write]\n"
    "  lang audit [paths...] [--json] [--waivers <path>]\n"
    "  lang doc [check|build] [--check] [--build] [--json]\n"
    "  lang test [paths...] [-run <regex>] [--docs] [--native] [--json]\n"
    "  lang lsp [--stdio]\n"
    "  lang bench [--check] [--strict] [--compile] [--json] [--iterations N] [--out P]\n"
    "  lang add <name> --path <dir> | --git <url> [--rev r] | --registry <url> [--version v] [--features a,b] [--json]\n"
    "  lang remove <name> [--json]\n"
    "  lang update [--json] [--offline] [--locked]\n"
    "  lang fetch [--json] [--offline] [--locked]\n"
    "  lang vendor [--json] [--check] [--offline]\n"
    "  lang audit [--json] [--offline]\n"
    "  lang tree [--json] [--offline]\n"
    "  lang version\n"
    "  lang --help\n"
    "\n"
    "commands:\n"
    "  run      compile and execute an .agr file or package (VM by default;\n"
    "           --release builds and runs the native C backend)\n"
    "  build    compile an .agr file or package to a native executable\n"
    "  check    parse and typecheck without lowering or executing\n"
    "  verify   extract and discharge contract proof obligations\n"
    "  fmt      format sources to the canonical style (--check/--stdin)\n"
    "  lint     run typed-AST lint/deprecation rules W0101-W0106/W0199/W0200 (--fix)\n"
    "  fix      apply deterministic migration/codemod rules (--check/--json)\n"
    "  audit    report unchecked boundary sites and validate waiver registry\n"
    "  doc      validate/generate docs/reference/stdlib from doc comments\n"
    "  test     run conformance/stdlib/example tests and doc examples\n"
    "  lsp      JSON-RPC 2.0 language server over stdio\n"
    "  bench    run Aegir/C/Rust benchmark corpus and compile budgets\n"
    "  add/remove/update/tree/fetch/vendor/audit   manage packages, lock/vendor integrity\n"
    "  version  print the compiler version\n"
    "  --help   print this help text\n"
    "\n"
    "global options:\n"
    "  --color=auto|always|never, --no-color   color diagnostics (NO_COLOR)\n"
    "  --max-errors <N>                        accepted (single-diagnostic mode)\n";

typedef AegirCompile CompileResult;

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
static char *xstrdup(const char *s);
static bool path_exists(const char *path);
static char *self_dir(void);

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

static void optimizer_stats_output(const BcModule *mod, const OptStats *stats,
                                   bool verbose, bool json) {
    char line[768];
    uint32_t fi;
    int n;
    if (!verbose || json || mod == NULL || stats == NULL) {
        return;
    }
    n = snprintf(line, sizeof(line),
                 "optimizer: total inlined=%u folded=%u identity_elided=%u "
                 "removed=%u overflow_elided=%u div_elided=%u "
                 "bounds_elided=%u copies_removed=%u scalar_replaced=%u\n",
                 (unsigned)stats->inlined, (unsigned)stats->folded,
                 (unsigned)stats->elided, (unsigned)stats->removed,
                 (unsigned)stats->overflow_elided,
                 (unsigned)stats->div_elided,
                 (unsigned)stats->bounds_elided,
                 (unsigned)stats->copies_removed,
                 (unsigned)stats->scalar_replaced);
    if (n > 0 && (size_t)n < sizeof(line)) {
        err_str(line);
    }
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        n = snprintf(line, sizeof(line),
                     "optimizer: fn=%.*s inlined=%u folded=%u "
                     "identity_elided=%u removed=%u overflow_elided=%u "
                     "div_elided=%u bounds_elided=%u copies_removed=%u "
                     "scalar_replaced=%u\n",
                     (int)fn->name_len,
                     fn->name != NULL ? (const char *)fn->name : "",
                     (unsigned)fn->opt_inlined, (unsigned)fn->opt_folded,
                     (unsigned)fn->opt_elided, (unsigned)fn->opt_removed,
                     (unsigned)fn->opt_overflow_elided,
                     (unsigned)fn->opt_div_elided,
                     (unsigned)fn->opt_bounds_elided,
                     (unsigned)fn->opt_copies_removed,
                     (unsigned)fn->opt_scalar_replaced);
        if (n > 0 && (size_t)n < sizeof(line)) {
            err_str(line);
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

static bool parse_positive_int(const char *s, int *out) {
    char *end = NULL;
    long v;
    if (s == NULL || s[0] == '\0') {
        return false;
    }
    errno = 0;
    v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v < 1 ||
        v > (long)INT_MAX) {
        return false;
    }
    *out = (int)v;
    return true;
}

static int usage_error(const char *message) {
    err_str("lang: error: ");
    err_str(message);
    err_str("\n");
    err_str(USAGE_LINE);
    return 2;
}

static unsigned levenshtein_ed(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    unsigned prev[64];
    unsigned cur[64];
    size_t i;
    size_t j;
    if (la >= 64 || lb >= 64) {
        return 99;
    }
    for (j = 0; j <= lb; j++) {
        prev[j] = (unsigned)j;
    }
    for (i = 1; i <= la; i++) {
        cur[0] = (unsigned)i;
        for (j = 1; j <= lb; j++) {
            unsigned c = a[i - 1] == b[j - 1] ? 0u : 1u;
            unsigned x = prev[j] + 1u;
            unsigned y = cur[j - 1] + 1u;
            unsigned z = prev[j - 1] + c;
            unsigned m = x < y ? x : y;
            cur[j] = m < z ? m : z;
        }
        for (j = 0; j <= lb; j++) {
            prev[j] = cur[j];
        }
    }
    return prev[lb];
}

static const char *suggest_among(const char *tok, const char *const *opts,
                                 size_t n) {
    size_t i;
    const char *best = NULL;
    unsigned best_d = 3;
    for (i = 0; i < n; i++) {
        unsigned d = levenshtein_ed(tok, opts[i]);
        if (d < best_d) {
            best_d = d;
            best = opts[i];
        }
    }
    return best;
}

static int usage_error_quoted(const char *prefix, const char *tok,
                              const char *suffix) {
    static const char *const flags[] = {
        "--release", "--json", "-v", "--locked", "--offline", "--no-cache",
        "--features", "--emit", "--emit=c", "--emit=ir", "--emit=header",
        "--emit=proof", "-o", "--link",
        "--backend=c", "--trap-frames", "--no-check-elision", "--check", "--stdin",
        "--line-width", "--fix", "--allow", "--deny", "--rule", "--write",
        "--docs", "--native", "--run", "--list", "--timeout", "--solver",
        "--allow-runtime", "--iterations", "--out", "--path", "--build",
        "--stdio", "--compile", "--strict", "--color", "--no-color", "--max-errors",
        "-O0", "-O1", "-O2", "-O3", "-h", "--help"
    };
    err_str("lang: error: ");
    err_str(prefix);
    err_str(tok);
    err_str(suffix);
    if (strcmp(prefix, "unknown option '") == 0 &&
        strcmp(suffix, "'") == 0) {
        const char *sug = suggest_among(tok, flags,
                                        sizeof(flags) / sizeof(flags[0]));
        if (sug != NULL) {
            err_str(" (did you mean '");
            err_str(sug);
            err_str("'?)");
        }
    }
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

static void compile_result_destroy(CompileResult *c) {
    aegir_compile_destroy(c);
}

/* Returns 0 on success, 1 on diagnostic, 2 on usage error. */
static int compile_source_path(const char *path, CompileResult *out,
                               StageTimes *st) {
    Diag diag;
    int err_no = 0;
    int rc;
    double t0;

    memset(out, 0, sizeof(*out));
    if (!has_agr_extension(path)) {
        return usage_error("input file must have .agr extension");
    }
    diag_set_input_path(path);
    memset(&diag, 0, sizeof(diag));
    t0 = timing_now_ms();
    rc = aegir_compile_load_path(path, out, &diag, &err_no, true);
    timing_add(st, STAGE_LEX, t0);
    timing_add(st, STAGE_PARSE, t0);
    /* Replace the combined wall time with the loader's own stage split. */
    if (st != NULL) {
        st->ms[STAGE_LEX] = out->lex_ms;
        st->ms[STAGE_PARSE] = out->parse_ms;
    }
    if (rc == 2) {
        compile_result_destroy(out);
        return usage_error_read(path, err_no);
    }
    if (rc == 1) {
        if (out->map.nmods > 0) {
            if (g_json_diags) {
                diag_render_json(path, NULL, NULL);
            }
            aegir_compile_render_diag(out, path, &diag, false);
        } else {
            emit_source_diag(path, &out->src, &diag);
        }
        compile_result_destroy(out);
        return 1;
    }
    t0 = timing_now_ms();
    if (aegir_compile_check(out, &diag) != 0) {
        timing_add(st, STAGE_SEMA, t0);
        aegir_compile_render_diag(out, path, &diag, g_json_diags);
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
    rc = run_vm_program(c.prog, c.vsrc != NULL ? c.vsrc : &c.src, path, st);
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
    bool trap_frames;
    bool release;
    bool verbose;
    bool json;
    const char *links[16];
    size_t nlinks;
    bool no_cache;
    PkgContext *pkg;
    char *const *prog_args;
    size_t nprog_args;
    bool capture;
    bool ran;
    char *cap_out;
    size_t cap_out_len;
    char *cap_err;
    size_t cap_err_len;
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
        memcpy(out + la + 1u, b, lb);
    } else {
        memcpy(out + la, b, lb);
    }
    out[need - 1u] = '\0';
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

static int run_process_cwd(char *const argv[], const char *cwd) {
    pid_t pid = fork();
    if (pid < 0) {
        return -1;
    }
    if (pid == 0) {
        if (cwd != NULL && chdir(cwd) != 0) {
            _exit(126);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    return wait_child(pid);
}

static int run_process(char *const argv[]) {
    return run_process_cwd(argv, NULL);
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
    char *abs_inc;
    char *incflag;
    char *mapflag = (char *)xmalloc_or_fatal(strlen(tmpdir) + 64u);
    const char *gen_name = strrchr(gen_c, '/');
    const char *obj_name = strrchr(obj_path, '/');
    int rc;
    if (include_dir[0] == '/') {
        abs_inc = xstrdup(include_dir);
    } else {
        char cwd_buf[PATH_MAX];
        if (getcwd(cwd_buf, sizeof(cwd_buf)) != NULL) {
            abs_inc = path_join(cwd_buf, include_dir);
        } else {
            abs_inc = xstrdup(include_dir);
        }
    }
    incflag = (char *)xmalloc_or_fatal(strlen(abs_inc) + 3u);
    sprintf(incflag, "-I%s", abs_inc);
    sprintf(mapflag, "-ffile-prefix-map=%s=aegir-build", tmpdir);
    gen_name = gen_name != NULL ? gen_name + 1 : gen_c;
    obj_name = obj_name != NULL ? obj_name + 1 : obj_path;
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
    argv[n++] = xstrdup(gen_name);
    argv[n++] = xstrdup("-o");
    argv[n++] = xstrdup(obj_name);
    argv[n] = NULL;
    rc = run_process_cwd(argv, tmpdir);
    free(abs_inc);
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

static bool copy_binary_atomic(const char *src, const char *dst) {
    int in_fd = open(src, O_RDONLY);
    int out_fd;
    char buf[16384];
    ssize_t n;
    size_t plen = strlen(dst);
    char *tmp = (char *)xmalloc_or_fatal(plen + 32u);
    if (in_fd < 0) return false;
    snprintf(tmp, plen + 32u, "%s.cache.tmp.%ld", dst, (long)getpid());
    out_fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0755);
    if (out_fd < 0) {
        close(in_fd);
        free(tmp);
        return false;
    }
    while ((n = read(in_fd, buf, sizeof(buf))) > 0) {
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(out_fd, buf + off, (size_t)(n - off));
            if (w < 0) {
                if (errno == EINTR) continue;
                close(in_fd);
                close(out_fd);
                unlink(tmp);
                free(tmp);
                return false;
            }
            off += w;
        }
    }
    close(in_fd);
    if (close(out_fd) != 0 || rename(tmp, dst) != 0) {
        unlink(tmp);
        free(tmp);
        return false;
    }
    free(tmp);
    return n == 0;
}

static bool read_fd_all_buf(int fd, char **out, size_t *out_len) {
    size_t cap = 4096;
    size_t len = 0;
    char *buf = (char *)malloc(cap);
    if (buf == NULL) {
        return false;
    }
    for (;;) {
        ssize_t n;
        if (len == cap) {
            char *tmp;
            if (cap > (1u << 26)) {
                break;
            }
            cap *= 2u;
            tmp = (char *)realloc(buf, cap);
            if (tmp == NULL) {
                free(buf);
                return false;
            }
            buf = tmp;
        }
        n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            return false;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
    }
    *out = buf;
    *out_len = len;
    return true;
}

static int open_capture_files(int *fd_out, int *fd_err, char **path_out,
                              char **path_err) {
    char tmpl_out[] = "/tmp/aegir-cap-o-XXXXXX";
    char tmpl_err[] = "/tmp/aegir-cap-e-XXXXXX";
    int fo = mkstemp(tmpl_out);
    int fe;
    if (fo < 0) {
        return -1;
    }
    fe = mkstemp(tmpl_err);
    if (fe < 0) {
        close(fo);
        unlink(tmpl_out);
        return -1;
    }
    *fd_out = fo;
    *fd_err = fe;
    *path_out = xstrdup(tmpl_out);
    *path_err = xstrdup(tmpl_err);
    return 0;
}

static int run_process_capture(char *const argv[], char **out,
                               size_t *out_len, char **err, size_t *err_len) {
    int fo = -1;
    int fe = -1;
    char *po = NULL;
    char *pe = NULL;
    pid_t pid;
    int status = 0;
    int result;
    int rfd;
    *out = NULL;
    *err = NULL;
    *out_len = 0;
    *err_len = 0;
    if (open_capture_files(&fo, &fe, &po, &pe) != 0) {
        return -1;
    }
    pid = fork();
    if (pid < 0) {
        close(fo);
        close(fe);
        unlink(po);
        unlink(pe);
        free(po);
        free(pe);
        return -1;
    }
    if (pid == 0) {
        dup2(fo, 1);
        dup2(fe, 2);
        close(fo);
        close(fe);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(fo);
    close(fe);
    for (;;) {
        pid_t r = waitpid(pid, &status, 0);
        if (r < 0) {
            if (errno == EINTR) {
                continue;
            }
            result = -1;
            goto done;
        }
        break;
    }
    if (WIFEXITED(status)) {
        result = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        result = 128 + WTERMSIG(status);
    } else {
        result = 1;
    }
    rfd = open(po, O_RDONLY);
    if (rfd >= 0) {
        (void)read_fd_all_buf(rfd, out, out_len);
        close(rfd);
    }
    rfd = open(pe, O_RDONLY);
    if (rfd >= 0) {
        (void)read_fd_all_buf(rfd, err, err_len);
        close(rfd);
    }
done:
    unlink(po);
    unlink(pe);
    free(po);
    free(pe);
    return result;
}

static void print_json_bytes(const char *data, size_t len) {
    size_t i;
    putchar('"');
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)data[i];
        if (c == '"' || c == '\\') {
            putchar('\\');
            putchar((int)c);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\r') {
            fputs("\\r", stdout);
        } else if (c == '\t') {
            fputs("\\t", stdout);
        } else if (c < 0x20u) {
            printf("\\u%04x", (unsigned)c);
        } else {
            putchar((int)c);
        }
    }
    putchar('"');
}

static void print_run_json(int exit_code, bool trapped, const char *out,
                           size_t out_len, const char *err, size_t err_len) {
    printf("{\"schema_version\":1,\"diagnostics\":[],\"exit_code\":%d,"
           "\"ok\":%s,\"trapped\":%s,\"stdout\":",
           exit_code, (exit_code == 0 && !trapped) ? "true" : "false",
           trapped ? "true" : "false");
    print_json_bytes(out != NULL ? out : "", out_len);
    printf(",\"stderr\":");
    print_json_bytes(err != NULL ? err : "", err_len);
    printf("}\n");
    fflush(stdout);
}

static int run_vm_file_capture(const char *path, StageTimes *st, char **out,
                               size_t *out_len, char **err, size_t *err_len,
                               bool *ran) {
    CompileResult c;
    int rc;
    int fo = -1;
    int fe = -1;
    int save_o = -1;
    int save_e = -1;
    char *po = NULL;
    char *pe = NULL;
    *out = NULL;
    *err = NULL;
    *out_len = 0;
    *err_len = 0;
    *ran = false;
    rc = compile_source_path(path, &c, st);
    if (rc != 0) {
        return rc;
    }
    if (open_capture_files(&fo, &fe, &po, &pe) != 0) {
        compile_result_destroy(&c);
        return 1;
    }
    fflush(stdout);
    fflush(stderr);
    save_o = dup(1);
    save_e = dup(2);
    if (save_o < 0 || save_e < 0 || dup2(fo, 1) < 0 || dup2(fe, 2) < 0) {
        if (save_o >= 0) close(save_o);
        if (save_e >= 0) close(save_e);
        close(fo);
        close(fe);
        unlink(po);
        unlink(pe);
        free(po);
        free(pe);
        compile_result_destroy(&c);
        return 1;
    }
    close(fo);
    close(fe);
    *ran = true;
    rc = run_vm_program(c.prog, c.vsrc != NULL ? c.vsrc : &c.src, path, st);
    fflush(stdout);
    fflush(stderr);
    dup2(save_o, 1);
    dup2(save_e, 2);
    close(save_o);
    close(save_e);
    {
        int rfd = open(po, O_RDONLY);
        if (rfd >= 0) {
            (void)read_fd_all_buf(rfd, out, out_len);
            close(rfd);
        }
        rfd = open(pe, O_RDONLY);
        if (rfd >= 0) {
            (void)read_fd_all_buf(rfd, err, err_len);
            close(rfd);
        }
    }
    unlink(po);
    unlink(pe);
    free(po);
    free(pe);
    compile_result_destroy(&c);
    return rc;
}

static int build_native(BuildOptions *bo, bool run_after,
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
    if (bo->pkg != NULL && !bo->no_cache && bo->emit == NULL &&
        bo->pkg->cache_key != NULL && pkg_root_artifact_valid(bo->pkg)) {
        char *cached = pkg_cache_try_load(bo->pkg);
        if (cached != NULL) {
            if (run_after) {
                char *child_argv[2];
                child_argv[0] = cached;
                child_argv[1] = NULL;
                result = run_process(child_argv);
                free(cached);
                return result;
            } else {
                char *dest = bo->output != NULL
                                 ? xstrdup(bo->output)
                                 : default_output_path(bo->input,
                                                       bo->opt_level);
                bool ok;
                if (!ensure_parent_dirs(dest)) {
                    free(dest);
                    free(cached);
                    err_str("lang: error: cannot create output directory\n");
                    return 1;
                }
                ok = copy_binary_atomic(cached, dest);
                free(dest);
                free(cached);
                if (!ok) {
                    err_str("lang: error: cannot install cached binary\n");
                    return 1;
                }
                return 0;
            }
        }
    }
    rc = compile_source_path(bo->input, &c, st);
    if (rc != 0) {
        return rc;
    }
    t0 = timing_now_ms();
    if (!ir_lower_program(c.prog, c.vsrc != NULL ? c.vsrc : &c.src, &mod, &err)) {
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
    if (!optimize_module_ex(mod, bo->opt_level, bo->check_elision,
                            !bo->trap_frames, &stats, &err)) {
        timing_add(st, STAGE_OPT, t0);
        internal_error_report(err != NULL ? err : "optimizer failed");
        goto done;
    }
    timing_add(st, STAGE_OPT, t0);
    optimizer_stats_output(mod, &stats, bo->verbose, bo->json);
    t0 = timing_now_ms();
    if (!bc_verify(mod, &err)) {
        timing_add(st, STAGE_VERIFY, t0);
        internal_error_report(err != NULL ? err : "verification failed");
        goto done;
    }
    timing_add(st, STAGE_VERIFY, t0);
    if (bo->pkg != NULL && bo->pkg->active && bo->emit == NULL &&
        bo->pkg->artifact_key != NULL) {
        if (!pkg_record_root_artifact(bo->pkg, &c, mod) && bo->verbose) {
            err_str("lang: warning: failed to record package IR artifact\n");
        }
    }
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
    if (bo->emit != NULL && strcmp(bo->emit, "header") == 0) {
        if (!emit_c_header(c.prog, mod, &c_text, &c_len, &err)) {
            timing_add(st, STAGE_EMIT, t0);
            internal_error_report(err != NULL ? err : "header emission failed");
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
    if (bo->emit != NULL && strcmp(bo->emit, "proof") == 0) {
        ProofCertificateOptions pco;
        memset(&pco, 0, sizeof(pco));
        pco.compiler_version = AEGIR_VERSION;
        pco.opt_level = bo->opt_level;
        pco.check_elision = bo->check_elision;
        if (!bc_format_proof_certificate(mod, &pco, &c_text, &c_len, &err)) {
            timing_add(st, STAGE_EMIT, t0);
            internal_error_report(err != NULL ? err
                                              : "proof certificate emission failed");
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
        eo.trap_frames = bo->trap_frames;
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
    if (bo->pkg != NULL && !bo->no_cache && bo->emit == NULL &&
        bo->pkg->cache_key != NULL) {
        (void)pkg_cache_store_file(bo->pkg, out_path);
    }
    if (run_after) {
        char *child_argv[260];
        size_t ci = 0;
        size_t pi;
        child_argv[ci++] = out_path;
        for (pi = 0; pi < bo->nprog_args && ci + 2u < sizeof(child_argv) / sizeof(child_argv[0]); pi++) {
            child_argv[ci++] = bo->prog_args[pi];
        }
        child_argv[ci] = NULL;
        if (bo->capture) {
            result = run_process_capture(child_argv, &bo->cap_out,
                                         &bo->cap_out_len, &bo->cap_err,
                                         &bo->cap_err_len);
        } else {
            result = run_process(child_argv);
        }
        bo->ran = true;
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
    int jobs = 0;
    PkgOptions po;
    PkgContext pkg;
    memset(&bo, 0, sizeof(bo));
    memset(&st, 0, sizeof(st));
    memset(&po, 0, sizeof(po));
    pkg_context_init(&pkg);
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
        } else if (strcmp(tok, "--trap-frames") == 0) {
            bo.trap_frames = true;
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
        } else if (strcmp(tok, "--emit=header") == 0) {
            bo.emit = "header";
            i++;
        } else if (strcmp(tok, "--emit=proof") == 0) {
            bo.emit = "proof";
            i++;
        } else if (strcmp(tok, "--emit") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--emit'");
            }
            if (strcmp(argv[i + 1], "c") == 0) {
                bo.emit = "c";
            } else if (strcmp(argv[i + 1], "ir") == 0) {
                bo.emit = "ir";
            } else if (strcmp(argv[i + 1], "header") == 0) {
                bo.emit = "header";
            } else if (strcmp(argv[i + 1], "proof") == 0) {
                bo.emit = "proof";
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
        } else if (strcmp(tok, "--locked") == 0) {
            po.locked = true; i++;
        } else if (strcmp(tok, "--offline") == 0) {
            po.offline = true; i++;
        } else if (strcmp(tok, "--no-cache") == 0) {
            po.no_cache = true; i++;
        } else if (strcmp(tok, "--features") == 0 && i + 1 < argc) {
            po.features = argv[i + 1]; i += 2;
        } else if (strncmp(tok, "--features=", 11) == 0) {
            po.features = tok + 11; i++;
        } else if (strncmp(tok, "-j", 2) == 0 && tok[2] != '\0') {
            if (!parse_positive_int(tok + 2, &jobs)) {
                return usage_error("invalid -j value");
            }
            i++;
        } else if (strcmp(tok, "-j") == 0 && i + 1 < argc) {
            if (!parse_positive_int(argv[i + 1], &jobs)) {
                return usage_error("invalid -j value");
            }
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
    if (bo.input == NULL && !path_exists("lang.toml")) {
        return usage_error("missing input file");
    }
    if (bo.emit != NULL && bo.output != NULL) {
        return usage_error("-o cannot be combined with --emit");
    }
    if (bo.json && bo.emit != NULL) {
        return usage_error("--json cannot be combined with --emit");
    }
    if (bo.opt_level == 0) {
        bo.trap_frames = true;
    }
    po.json = bo.json;
    po.opt_level = bo.opt_level;
    po.native = true;
    po.trap_frames = bo.trap_frames;
    po.check_elision = bo.check_elision;
    po.jobs = jobs;
    po.artifacts = bo.emit == NULL;
    po.no_cache = po.no_cache || (bo.emit != NULL);
    po.config = (bo.release || bo.opt_level >= 2) ? "release"
                 : (bo.opt_level == 0 ? "debug" : "release");
    rc = pkg_prepare(bo.input, &po, &pkg, false);
    if (rc != 0) {
        pkg_context_free(&pkg);
        return rc;
    }
    if (pkg.entry != NULL) {
        bo.input = pkg.entry;
    }
    if (bo.emit == NULL && !po.no_cache && pkg.active) {
        pkg_compute_cache_key(&pkg, &po, AEGIR_VERSION);
        bo.pkg = &pkg;
        bo.no_cache = false;
    } else {
        bo.no_cache = true;
    }
    g_json_diags = bo.json;
    rc = build_native(&bo, false, &st);
    g_json_diags = false;
    if (rc == 0 && bo.json) {
        diag_render_json(bo.input, NULL, NULL);
    }
    timing_output(&st, bo.verbose, bo.json);
    pkg_context_free(&pkg);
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
    char *prog_args[256];
    size_t nprog_args = 0;
    PkgOptions po;
    PkgContext pkg;
    memset(&st, 0, sizeof(st));
    memset(&po, 0, sizeof(po));
    pkg_context_init(&pkg);
    while (i < argc) {
        const char *tok = argv[i];
        if (strcmp(tok, "--") == 0) {
            int ai;
            for (ai = i + 1; ai < argc && nprog_args < 256; ai++) {
                prog_args[nprog_args++] = argv[ai];
            }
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
        if (strcmp(tok, "--locked") == 0) { po.locked = true; i++; continue; }
        if (strcmp(tok, "--offline") == 0) { po.offline = true; i++; continue; }
        if (strcmp(tok, "--no-cache") == 0) { po.no_cache = true; i++; continue; }
        if (strcmp(tok, "--features") == 0 && i + 1 < argc) { po.features = argv[i + 1]; i += 2; continue; }
        if (strncmp(tok, "--features=", 11) == 0) { po.features = tok + 11; i++; continue; }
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
    if (path == NULL && !path_exists("lang.toml")) {
        return usage_error("missing input file");
    }
    po.json = json;
    po.opt_level = release ? 2 : 0;
    po.native = release;
    po.trap_frames = false;
    po.check_elision = true;
    po.artifacts = release;
    po.jobs = 1;
    po.config = release ? "release" : "debug";
    rc = pkg_prepare(path, &po, &pkg, false);
    if (rc != 0) {
        pkg_context_free(&pkg);
        return rc;
    }
    if (pkg.entry != NULL) path = pkg.entry;
    if (release) {
        BuildOptions bo;
        memset(&bo, 0, sizeof(bo));
        bo.input = path;
        bo.opt_level = 2;
        bo.check_elision = true;
        bo.trap_frames = false;
        bo.release = true;
        bo.verbose = verbose;
        bo.json = json;
        bo.capture = json;
        bo.prog_args = prog_args;
        bo.nprog_args = nprog_args;
        if (!po.no_cache && pkg.active) {
            pkg_compute_cache_key(&pkg, &po, AEGIR_VERSION);
            bo.pkg = &pkg;
            bo.no_cache = false;
        } else {
            bo.no_cache = true;
        }
        g_json_diags = json;
        rc = build_native(&bo, true, &st);
        g_json_diags = false;
        if (json && bo.ran) {
            timing_output(&st, verbose, true);
            print_run_json(rc, rc == 101, bo.cap_out, bo.cap_out_len,
                           bo.cap_err, bo.cap_err_len);
        } else {
            timing_output(&st, verbose, json);
        }
        free(bo.cap_out);
        free(bo.cap_err);
        pkg_context_free(&pkg);
        return rc;
    }
    {
        char *vm_argv[257];
        size_t ai;
        vm_argv[0] = (char *)"aegir";
        for (ai = 0; ai < nprog_args; ai++) {
            vm_argv[ai + 1u] = prog_args[ai];
        }
        vm_argv[nprog_args + 1u] = NULL;
        rt_set_program_args((int)(nprog_args + 1u), vm_argv);
    }
    g_json_diags = json;
    if (json) {
        char *cap_out = NULL;
        char *cap_err = NULL;
        size_t cap_out_len = 0;
        size_t cap_err_len = 0;
        bool ran = false;
        rc = run_vm_file_capture(path, &st, &cap_out, &cap_out_len, &cap_err,
                                 &cap_err_len, &ran);
        g_json_diags = false;
        if (ran) {
            timing_output(&st, verbose, true);
            print_run_json(rc, rc == 101, cap_out, cap_out_len, cap_err,
                           cap_err_len);
        } else {
            timing_output(&st, verbose, json);
        }
        free(cap_out);
        free(cap_err);
    } else {
        rc = run_vm_file(path, &st);
        g_json_diags = false;
        timing_output(&st, verbose, json);
    }
    pkg_context_free(&pkg);
    return rc;
}

static int cmd_check(int argc, char **argv) {
    const char *path = NULL;
    bool json = false;
    bool verbose = false;
    StageTimes st;
    int i = 2;
    int rc;
    PkgOptions po;
    PkgContext pkg;
    memset(&st, 0, sizeof(st));
    memset(&po, 0, sizeof(po));
    pkg_context_init(&pkg);
    while (i < argc) {
        const char *tok = argv[i];
        if (strcmp(tok, "--json") == 0) {
            json = true;
            i++;
        } else if (strcmp(tok, "-v") == 0) {
            verbose = true;
            i++;
        } else if (strcmp(tok, "--locked") == 0) { po.locked = true; i++;
        } else if (strcmp(tok, "--offline") == 0) { po.offline = true; i++;
        } else if (strcmp(tok, "--features") == 0 && i + 1 < argc) { po.features = argv[i + 1]; i += 2;
        } else if (strncmp(tok, "--features=", 11) == 0) { po.features = tok + 11; i++;
        } else if (tok[0] == '-') {
            return usage_error_quoted("unknown option '", tok, "'");
        } else if (path == NULL) {
            path = tok;
            i++;
        } else {
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
    }
    if (path == NULL && !path_exists("lang.toml")) {
        return usage_error("missing input file");
    }
    po.json = json;
    rc = pkg_prepare(path, &po, &pkg, false);
    if (rc != 0) {
        pkg_context_free(&pkg);
        return rc;
    }
    if (pkg.entry != NULL) path = pkg.entry;
    g_json_diags = json;
    rc = compile_check_only(path, &st);
    g_json_diags = false;
    if (json && rc == 0) {
        diag_render_json(path, NULL, NULL);
    }
    timing_output(&st, verbose, json);
    pkg_context_free(&pkg);
    return rc;
}


/* ------------------------------------------------------------------ */
/* lang audit: unchecked boundary site report and waiver registry      */
/* ------------------------------------------------------------------ */

#define AUDIT_MAX_FILE (16u * 1024u * 1024u)
#define AUDIT_MAX_WAIVERS_FILE (1024u * 1024u)
#define AUDIT_MAX_ENTRIES 100000u

typedef struct AuditStrVec {
    char **items;
    size_t len;
    size_t cap;
} AuditStrVec;

typedef struct AuditWaiver {
    char *id;
    char *path;
    char *reason;
} AuditWaiver;

typedef struct AuditWaivers {
    AuditWaiver *items;
    size_t len;
    size_t cap;
} AuditWaivers;

static void audit_strvec_free(AuditStrVec *v) {
    size_t i;
    for (i = 0; i < v->len; i++) {
        free(v->items[i]);
    }
    free(v->items);
    memset(v, 0, sizeof(*v));
}

static bool audit_strvec_push(AuditStrVec *v, const char *s) {
    if (v->len == v->cap) {
        size_t nc = v->cap == 0 ? 16 : v->cap * 2;
        char **tmp;
        if (nc < v->cap || nc > SIZE_MAX / sizeof(char *)) {
            return false;
        }
        tmp = (char **)realloc(v->items, nc * sizeof(char *));
        if (tmp == NULL) {
            return false;
        }
        v->items = tmp;
        v->cap = nc;
    }
    {
        size_t n = strlen(s) + 1u;
        char *copy = (char *)malloc(n);
        if (copy == NULL) {
            return false;
        }
        memcpy(copy, s, n);
        v->items[v->len++] = copy;
    }
    return true;
}

static int audit_cmp_str(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static bool audit_collect(const char *path, AuditStrVec *out) {
    struct stat sb;
    if (lstat(path, &sb) != 0) {
        return false;
    }
    if (S_ISDIR(sb.st_mode)) {
        DIR *d = opendir(path);
        struct dirent *ent;
        if (d == NULL) {
            return false;
        }
        while ((ent = readdir(d)) != NULL) {
            char *child;
            size_t plen;
            size_t nlen;
            bool ok;
            if (strcmp(ent->d_name, ".") == 0 ||
                strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            if (out->len >= AUDIT_MAX_ENTRIES) {
                closedir(d);
                return false;
            }
            plen = strlen(path);
            nlen = strlen(ent->d_name);
            child = (char *)malloc(plen + nlen + 2u);
            if (child == NULL) {
                closedir(d);
                return false;
            }
            memcpy(child, path, plen);
            child[plen] = '/';
            memcpy(child + plen + 1u, ent->d_name, nlen + 1u);
            ok = audit_collect(child, out);
            free(child);
            if (!ok) {
                closedir(d);
                return false;
            }
        }
        closedir(d);
        return true;
    }
    if (!S_ISREG(sb.st_mode)) {
        return true;
    }
    {
        size_t n = strlen(path);
        if (n >= 4u && memcmp(path + n - 4u, ".agr", 4u) == 0) {
            if (!audit_strvec_push(out, path)) {
                return false;
            }
        }
    }
    return true;
}

static bool audit_read_file(const char *path, size_t limit, uint8_t **out,
                            size_t *out_len, int *err_no) {
    int fd;
    struct stat sb;
    uint8_t *buf;
    size_t len = 0;
    *out = NULL;
    *out_len = 0;
    *err_no = 0;
    fd = open(path, O_RDONLY);
    if (fd < 0) {
        *err_no = errno;
        return false;
    }
    if (fstat(fd, &sb) != 0) {
        *err_no = errno;
        (void)close(fd);
        return false;
    }
    if (sb.st_size < 0 || (uint64_t)sb.st_size > (uint64_t)limit) {
        *err_no = EFBIG;
        (void)close(fd);
        return false;
    }
    buf = (uint8_t *)malloc(sb.st_size > 0 ? (size_t)sb.st_size : 1u);
    if (buf == NULL) {
        *err_no = ENOMEM;
        (void)close(fd);
        return false;
    }
    while (len < (size_t)sb.st_size) {
        ssize_t n = read(fd, buf + len, (size_t)sb.st_size - len);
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
    }
    (void)close(fd);
    *out = buf;
    *out_len = len;
    return true;
}

static char *audit_trim(char *s) {
    char *e;
    while (*s == ' ' || *s == '\t' || *s == '\r') {
        s++;
    }
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r')) {
        e--;
    }
    *e = '\0';
    return s;
}

static bool audit_parse_quoted(const char *s, char *out, size_t out_cap) {
    size_t oi = 0;
    if (*s != '"') {
        return false;
    }
    s++;
    while (*s != '\0' && *s != '"') {
        char c = *s++;
        if (c == '\\') {
            char n = *s++;
            if (n == '\0') {
                return false;
            }
            if (n == 'n') {
                c = '\n';
            } else if (n == 't') {
                c = '\t';
            } else if (n == '\\' || n == '"') {
                c = n;
            } else {
                return false;
            }
        }
        if (oi + 1u >= out_cap) {
            return false;
        }
        out[oi++] = c;
    }
    if (*s != '"') {
        return false;
    }
    s++;
    while (*s == ' ' || *s == '\t' || *s == '\r') {
        s++;
    }
    if (*s != '\0') {
        return false;
    }
    out[oi] = '\0';
    return true;
}

static void audit_waivers_free(AuditWaivers *ws) {
    size_t i;
    for (i = 0; i < ws->len; i++) {
        free(ws->items[i].id);
        free(ws->items[i].path);
        free(ws->items[i].reason);
    }
    free(ws->items);
    memset(ws, 0, sizeof(*ws));
}

static AuditWaiver *audit_waiver_new(AuditWaivers *ws) {
    AuditWaiver *w;
    if (ws->len == ws->cap) {
        size_t nc = ws->cap == 0 ? 8 : ws->cap * 2;
        AuditWaiver *tmp;
        if (nc < ws->cap || nc > SIZE_MAX / sizeof(AuditWaiver)) {
            return NULL;
        }
        tmp = (AuditWaiver *)realloc(ws->items, nc * sizeof(AuditWaiver));
        if (tmp == NULL) {
            return NULL;
        }
        ws->items = tmp;
        ws->cap = nc;
    }
    w = &ws->items[ws->len++];
    memset(w, 0, sizeof(*w));
    return w;
}

static char *audit_dup(const char *s) {
    size_t n = strlen(s) + 1u;
    char *p = (char *)malloc(n);
    if (p != NULL) {
        memcpy(p, s, n);
    }
    return p;
}

static bool audit_load_waivers(const char *path, AuditWaivers *ws) {
    uint8_t *data = NULL;
    size_t len = 0;
    int err_no = 0;
    char *text;
    char *line;
    char *cursor;
    AuditWaiver *cur = NULL;
    if (!audit_read_file(path, AUDIT_MAX_WAIVERS_FILE, &data, &len, &err_no)) {
        return false;
    }
    if (memchr(data, 0, len) != NULL) {
        free(data);
        return false;
    }
    text = (char *)malloc(len + 1u);
    if (text == NULL) {
        free(data);
        return false;
    }
    if (len > 0) {
        memcpy(text, data, len);
    }
    text[len] = '\0';
    free(data);
    line = text;
    while (line != NULL) {
        char *nl = strchr(line, '\n');
        char *trimmed;
        if (nl != NULL) {
            *nl = '\0';
            cursor = nl + 1;
        } else {
            cursor = NULL;
        }
        trimmed = audit_trim(line);
        if (*trimmed != '\0' && *trimmed != '#') {
            if (strcmp(trimmed, "[[waiver]]") == 0) {
                cur = audit_waiver_new(ws);
                if (cur == NULL) {
                    free(text);
                    return false;
                }
            } else {
                char *eq = strchr(trimmed, '=');
                if (eq != NULL && cur == NULL) {
                    char *key;
                    char *val;
                    *eq = '\0';
                    key = audit_trim(trimmed);
                    val = audit_trim(eq + 1);
                    if (strcmp(key, "schema") != 0 && strcmp(key, "version") != 0) {
                        free(text);
                        return false;
                    }
                    if (*val == '\0') {
                        free(text);
                        return false;
                    }
                } else if (eq != NULL && cur != NULL) {
                    char *key;
                    char *val;
                    char buf[512];
                    *eq = '\0';
                    key = audit_trim(trimmed);
                    val = audit_trim(eq + 1);
                    if (strcmp(key, "schema") == 0) {
                        /* metadata key accepted inside/after entries */
                    } else if (!audit_parse_quoted(val, buf, sizeof(buf))) {
                        free(text);
                        return false;
                    }
                    if (strcmp(key, "id") == 0 && cur->id == NULL) {
                        cur->id = audit_dup(buf);
                    } else if (strcmp(key, "path") == 0 && cur->path == NULL) {
                        cur->path = audit_dup(buf);
                    } else if (strcmp(key, "reason") == 0 && cur->reason == NULL) {
                        cur->reason = audit_dup(buf);
                    } else if (strcmp(key, "schema") == 0 ||
                               strcmp(key, "owner") == 0) {
                        /* metadata keys accepted */
                    } else {
                        free(text);
                        return false;
                    }
                } else if (*trimmed != '\0' && trimmed[0] != '[') {
                    free(text);
                    return false;
                }
            }
        }
        line = cursor;
    }
    free(text);
    for (len = 0; len < ws->len; len++) {
        if (ws->items[len].id == NULL) {
            return false;
        }
    }
    return true;
}

static bool audit_path_matches(const char *reg_path, const char *file_path) {
    size_t rl = strlen(reg_path);
    size_t fl = strlen(file_path);
    if (rl == 0 || fl < rl) {
        return false;
    }
    if (strcmp(reg_path, file_path) == 0) {
        return true;
    }
    if (fl > rl && file_path[fl - rl - 1u] == '/' &&
        strcmp(file_path + (fl - rl), reg_path) == 0) {
        return true;
    }
    return false;
}

static bool audit_is_waiver_prefix(const uint8_t *data, size_t len) {
    return len >= 7u && memcmp(data, "waiver:", 7u) == 0;
}

static void audit_json_string(const uint8_t *data, size_t len) {
    size_t i;
    putchar('"');
    for (i = 0; i < len; i++) {
        unsigned char c = data[i];
        if (c == '"' || c == '\\') {
            putchar('\\');
            putchar((int)c);
        } else if (c == '\n') {
            fputs("\\n", stdout);
        } else if (c == '\r') {
            fputs("\\r", stdout);
        } else if (c == '\t') {
            fputs("\\t", stdout);
        } else if (c < 0x20u || c == 0x7Fu) {
            printf("\\u%04x", (unsigned)c);
        } else {
            putchar((int)c);
        }
    }
    putchar('"');
}

static int cmd_audit(int argc, char **argv) {
    AuditStrVec paths = {NULL, 0, 0};
    size_t scan_i;
    /* `lang audit --offline` is the package/vendor/lock integrity audit;
     * other invocations are the unchecked-boundary site/waiver report. */
    for (scan_i = 1; scan_i < (size_t)argc; scan_i++) {
        if (strcmp(argv[scan_i], "--offline") == 0) {
            return cmd_pkg(argc, argv);
        }
    }
    AuditStrVec files = {NULL, 0, 0};
    AuditWaivers waivers = {NULL, 0, 0};
    const char *waiver_path = NULL;
    bool json = false;
    bool ok = true;
    size_t i;
    int argi = 2;
    size_t total = 0;
    size_t annotated = 0;
    size_t waived = 0;
    size_t invalid = 0;
    bool first_json = true;

    for (i = 0; i < (size_t)argc && i < 2u; i++) {
        if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
            static const char help[] =
                "usage: lang audit [paths...] [--json] [--waivers <path>]\n"
                "Report every unchecked boundary site and validate waiver\n"
                "references against the waiver registry (default\n"
                "spec/unchecked-waivers.toml when present).\n";
            (void)io_write_all(1, help, sizeof(help) - 1u);
            return 0;
        }
    }
    if (argc >= 2 && (strcmp(argv[1], "--help") == 0 ||
                      strcmp(argv[1], "-h") == 0)) {
        return 0;
    }
    while (argi < argc) {
        const char *tok = argv[argi];
        if (strcmp(tok, "--help") == 0 || strcmp(tok, "-h") == 0) {
            static const char help[] =
                "usage: lang audit [paths...] [--json] [--waivers <path>]\n"
                "Report every unchecked boundary site and validate waiver\n"
                "references against the waiver registry (default\n"
                "spec/unchecked-waivers.toml when present).\n";
            (void)io_write_all(1, help, sizeof(help) - 1u);
            return 0;
        } else if (strcmp(tok, "--json") == 0) {
            json = true;
            argi++;
        } else if (strcmp(tok, "--waivers") == 0) {
            if (argi + 1 >= argc) {
                audit_strvec_free(&paths);
                return usage_error("missing argument for '--waivers'");
            }
            waiver_path = argv[argi + 1];
            argi += 2;
        } else if (strncmp(tok, "--waivers=", 10) == 0) {
            waiver_path = tok + 10;
            argi++;
        } else if (tok[0] == '-') {
            audit_strvec_free(&paths);
            return usage_error_quoted("unknown option '", tok, "'");
        } else {
            if (!audit_strvec_push(&paths, tok)) {
                audit_strvec_free(&paths);
                return usage_error("out of memory");
            }
            argi++;
        }
    }
    if (paths.len == 0) {
        if (!audit_strvec_push(&paths, ".")) {
            audit_strvec_free(&paths);
            return usage_error("out of memory");
        }
    }
    if (waiver_path != NULL) {
        if (!audit_load_waivers(waiver_path, &waivers)) {
            audit_strvec_free(&paths);
            audit_waivers_free(&waivers);
            err_str("lang: error: cannot load waiver registry '");
            err_str(waiver_path);
            err_str("'\n");
            return 2;
        }
    } else if (path_exists("spec/unchecked-waivers.toml")) {
        if (!audit_load_waivers("spec/unchecked-waivers.toml", &waivers)) {
            audit_strvec_free(&paths);
            audit_waivers_free(&waivers);
            err_str("lang: error: cannot load waiver registry "
                    "'spec/unchecked-waivers.toml'\n");
            return 2;
        }
    }
    for (i = 0; i < paths.len; i++) {
        if (!audit_collect(paths.items[i], &files)) {
            err_str("lang: error: cannot scan '");
            err_str(paths.items[i]);
            err_str("'\n");
            audit_strvec_free(&paths);
            audit_strvec_free(&files);
            audit_waivers_free(&waivers);
            return 1;
        }
    }
    audit_strvec_free(&paths);
    if (files.len > 1) {
        qsort(files.items, files.len, sizeof(char *), audit_cmp_str);
    }
    if (json) {
        fputs("{\"schema_version\":1,\"sites\":[", stdout);
    }
    for (i = 0; i < files.len; i++) {
        uint8_t *data = NULL;
        size_t len = 0;
        int err_no = 0;
        SourceFile src;
        Arena arena;
        TokenList toks;
        Diag diag;
        size_t ti;
        if (!audit_read_file(files.items[i], AUDIT_MAX_FILE, &data, &len,
                             &err_no)) {
            err_str("lang: error: cannot read '");
            err_str(files.items[i]);
            err_str("'\n");
            ok = false;
            invalid++;
            continue;
        }
        source_init_take(&src, data, len);
        arena_init(&arena);
        memset(&toks, 0, sizeof(toks));
        memset(&diag, 0, sizeof(diag));
        if (!lex_source(&src, &arena, &toks, &diag)) {
            diag_render(files.items[i], &src, &diag);
            ok = false;
            invalid++;
            token_list_free(&toks);
            arena_destroy(&arena);
            source_destroy(&src);
            continue;
        }
        for (ti = 0; ti < toks.count; ti++) {
            const Token *tk = &toks.items[ti];
            const Token *proof_tok;
            const uint8_t *proof;
            size_t proof_len;
            size_t line = 0;
            size_t col = 0;
            const char *kind = "annotation";
            const char *waiver_id = NULL;
            char idbuf[256];
            bool site_ok = true;
            bool is_waiver = false;
            if (tk->kind != TK_KW_UNCHECKED) {
                continue;
            }
            total++;
            proof_tok = (ti + 1u < toks.count) ? &toks.items[ti + 1u] : NULL;
            if (proof_tok == NULL || proof_tok->kind != TK_STRING) {
                proof = (const uint8_t *)"";
                proof_len = 0;
                kind = "invalid";
                site_ok = false;
            } else {
                proof = proof_tok->str_data;
                proof_len = proof_tok->str_len;
            }
            source_position(&src, tk->span.offset, &line, &col);
            if (site_ok && (proof == NULL || proof_len == 0u ||
                            memchr(proof, 0, proof_len) != NULL)) {
                kind = "invalid";
                site_ok = false;
            } else if (site_ok && audit_is_waiver_prefix(proof, proof_len)) {
                size_t id_start = 7u;
                size_t id_len;
                size_t wi;
                while (id_start < proof_len &&
                       (proof[id_start] == ' ' || proof[id_start] == '\t')) {
                    id_start++;
                }
                id_len = proof_len - id_start;
                while (id_len > 0 &&
                       (proof[id_start + id_len - 1u] == ' ' ||
                        proof[id_start + id_len - 1u] == '\t')) {
                    id_len--;
                }
                kind = "waiver";
                is_waiver = true;
                if (id_len == 0 || id_len >= sizeof(idbuf)) {
                    kind = "invalid";
                    site_ok = false;
                } else {
                    memcpy(idbuf, proof + id_start, id_len);
                    idbuf[id_len] = '\0';
                    waiver_id = idbuf;
                    site_ok = false;
                    for (wi = 0; wi < waivers.len; wi++) {
                        if (waivers.items[wi].id != NULL &&
                            strcmp(waivers.items[wi].id, idbuf) == 0 &&
                            waivers.items[wi].path != NULL &&
                            audit_path_matches(waivers.items[wi].path,
                                               files.items[i])) {
                            site_ok = true;
                            break;
                        }
                    }
                    if (!site_ok) {
                        kind = "missing-waiver";
                    }
                }
            }
            if (!site_ok) {
                invalid++;
                ok = false;
            } else if (is_waiver) {
                waived++;
            } else {
                annotated++;
            }
            if (json) {
                if (!first_json) {
                    putchar(',');
                }
                first_json = false;
                fputs("{\"path\":", stdout);
                audit_json_string((const uint8_t *)files.items[i],
                                  strlen(files.items[i]));
                printf(",\"line\":%zu,\"col\":%zu,\"kind\":", line, col);
                audit_json_string((const uint8_t *)kind, strlen(kind));
                fputs(",\"annotation\":", stdout);
                if (proof == NULL && proof_len == 0u) {
                    audit_json_string((const uint8_t *)"", 0);
                } else {
                    audit_json_string(proof != NULL ? proof
                                                    : (const uint8_t *)"",
                                      proof_len);
                }
                fputs(",\"waiver\":", stdout);
                if (waiver_id != NULL) {
                    audit_json_string((const uint8_t *)waiver_id,
                                      strlen(waiver_id));
                } else {
                    fputs("null", stdout);
                }
                printf(",\"ok\":%s}", site_ok ? "true" : "false");
            } else {
                printf("%s:%zu:%zu: unchecked [%s] ", files.items[i], line,
                       col, kind);
                if (proof != NULL && proof_len > 0u) {
                    size_t pi;
                    putchar('"');
                    for (pi = 0; pi < proof_len; pi++) {
                        unsigned char pc = proof[pi];
                        if (pc == '"' || pc == '\\') {
                            putchar('\\');
                            putchar((int)pc);
                        } else if (pc == '\n') {
                            fputs("\\n", stdout);
                        } else if (pc == '\t') {
                            fputs("\\t", stdout);
                        } else if (pc >= 0x20u && pc != 0x7Fu) {
                            putchar((int)pc);
                        }
                    }
                    putchar('"');
                } else {
                    fputs("\"\"", stdout);
                }
                putchar('\n');
            }
        }
        token_list_free(&toks);
        arena_destroy(&arena);
        source_destroy(&src);
    }
    if (json) {
        printf("],\"count\":%zu,\"annotated\":%zu,\"waived\":%zu,"
               "\"invalid\":%zu,\"ok\":%s}\n",
               total, annotated, waived, invalid, ok ? "true" : "false");
    } else {
        printf("unchecked report: sites=%zu annotated=%zu waived=%zu "
               "invalid=%zu ok=%s\n",
               total, annotated, waived, invalid, ok ? "true" : "false");
    }
    {
        bool flush_ok = fflush(stdout) == 0;
        if (!flush_ok) {
            ok = false;
        }
    }
    audit_strvec_free(&files);
    audit_waivers_free(&waivers);
    return ok ? 0 : 1;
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
    rc = verify_run(c.prog, c.vsrc != NULL ? c.vsrc : &c.src, path, &opts, &report);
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

static const char *C_BENCH_USAGE =
    "usage: lang bench [--check] [--strict] [--compile] [--json] [--iterations N] "
    "[--out <path>]\n";

static bool bench_script_path(char **out) {
    const char *env = getenv("AEGIR_BENCH_SCRIPT");
    char *selfd = self_dir();
    char *cand;
    *out = NULL;
    if (env != NULL && env[0] != '\0' && path_exists(env)) {
        *out = xstrdup(env);
        free(selfd);
        return true;
    }
    cand = xstrdup("tools/bench/run_bench.py");
    if (path_exists(cand)) {
        *out = cand;
        free(selfd);
        return true;
    }
    free(cand);
    {
        const char *const suffixes[] = {
            "/../../tools/bench/run_bench.py",
            "/../tools/bench/run_bench.py",
            "/tools/bench/run_bench.py"
        };
        size_t i;
        for (i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
            size_t n = strlen(selfd) + strlen(suffixes[i]) + 1u;
            cand = (char *)xmalloc_or_fatal(n);
            snprintf(cand, n, "%s%s", selfd, suffixes[i]);
            if (path_exists(cand)) {
                *out = cand;
                free(selfd);
                return true;
            }
            free(cand);
        }
    }
    {
        const char *stdlib = getenv("AEGIR_STDLIB");
        if (stdlib != NULL && stdlib[0] != '\0') {
            size_t n = strlen(stdlib) + strlen("/../tools/bench/run_bench.py") + 1u;
            cand = (char *)xmalloc_or_fatal(n);
            snprintf(cand, n, "%s/../tools/bench/run_bench.py", stdlib);
            if (path_exists(cand)) {
                *out = cand;
                free(selfd);
                return true;
            }
            free(cand);
        }
    }
    free(selfd);
    return false;
}

static int cmd_bench(int argc, char **argv) {
    char *script = NULL;
    const char *python_env = getenv("PYTHON");
    char *python = NULL;
    char *self_buf = NULL;
    char *lang_path = NULL;
    char *args[300];
    size_t nargs = 0;
    int i;
    python = xstrdup((python_env != NULL && python_env[0] != '\0')
                         ? python_env
                         : "python3");
    for (i = 2; i < argc; i++) {
        const char *a = argv[i];
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            (void)io_write_all(1, C_BENCH_USAGE, strlen(C_BENCH_USAGE));
            free(python);
            return 0;
        }
        if (strcmp(a, "--check") == 0 || strcmp(a, "--strict") == 0 ||
            strcmp(a, "--compile") == 0 || strcmp(a, "--json") == 0) {
            continue;
        }
        if (strcmp(a, "--iterations") == 0 || strcmp(a, "--out") == 0) {
            if (i + 1 >= argc) {
                err_str("lang: error: missing argument for '");
                err_str(a);
                err_str("'\n");
                err_str(C_BENCH_USAGE);
                free(python);
                return 2;
            }
            i++;
            continue;
        }
        if (strncmp(a, "--iterations=", 13) == 0 ||
            strncmp(a, "--out=", 6) == 0) {
            continue;
        }
        if (a[0] == '-') {
            err_str("lang: error: unknown bench option '");
            err_str(a);
            err_str("'\n");
            err_str(C_BENCH_USAGE);
            free(python);
            return 2;
        }
        err_str("lang: error: unexpected argument '");
        err_str(a);
        err_str("'\n");
        err_str(C_BENCH_USAGE);
        free(python);
        return 2;
    }
    if (!bench_script_path(&script) || script == NULL) {
        err_str("lang: error: cannot locate tools/bench/run_bench.py "
                "(set AEGIR_BENCH_SCRIPT)\n");
        free(python);
        return 2;
    }
    {
        char buf[4096];
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
        if (n > 0 && (size_t)n < sizeof(buf)) {
            buf[n] = '\0';
            self_buf = xstrdup(buf);
        } else {
            self_buf = xstrdup(argv[0]);
        }
        lang_path = self_buf;
    }
    args[nargs++] = python;
    args[nargs++] = script;
    args[nargs++] = (char *)"--lang";
    args[nargs++] = lang_path;
    for (i = 2; i < argc && nargs + 1 < sizeof(args) / sizeof(args[0]); i++) {
        args[nargs++] = argv[i];
    }
    args[nargs] = NULL;
    {
        int rc = run_process(args);
        free(script);
        free(self_buf);
        free(python);
        if (rc < 0) {
            err_str("lang: error: failed to run benchmark runner\n");
            return 2;
        }
        return rc;
    }
}

static int filter_global_options(int argc, char **argv, int *out_argc,
                                 char ***out_argv) {
    char **nargv = (char **)malloc((size_t)(argc + 1) * sizeof(char *));
    int n = 0;
    int i;
    bool after_dd = false;
    if (nargv == NULL) {
        return 1;
    }
    nargv[n++] = argv[0];
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!after_dd && strcmp(a, "--") == 0) {
            after_dd = true;
            nargv[n++] = argv[i];
            continue;
        }
        if (!after_dd && strcmp(a, "--no-color") == 0) {
            diag_set_color_mode(2);
            continue;
        }
        if (!after_dd && strcmp(a, "--color") == 0) {
            const char *v;
            if (i + 1 >= argc) {
                free(nargv);
                return usage_error("missing argument for '--color'");
            }
            v = argv[++i];
            if (strcmp(v, "auto") == 0) diag_set_color_mode(0);
            else if (strcmp(v, "always") == 0) diag_set_color_mode(1);
            else if (strcmp(v, "never") == 0) diag_set_color_mode(2);
            else {
                free(nargv);
                return usage_error_quoted("invalid color mode '", v, "'");
            }
            continue;
        }
        if (!after_dd && strncmp(a, "--color=", 8) == 0) {
            const char *v = a + 8;
            if (strcmp(v, "auto") == 0) diag_set_color_mode(0);
            else if (strcmp(v, "always") == 0) diag_set_color_mode(1);
            else if (strcmp(v, "never") == 0) diag_set_color_mode(2);
            else {
                free(nargv);
                return usage_error_quoted("invalid color mode '", v, "'");
            }
            continue;
        }
        if (!after_dd && (strcmp(a, "--max-errors") == 0 ||
                          strncmp(a, "--max-errors=", 13) == 0)) {
            const char *v;
            char *end = NULL;
            long val;
            if (strcmp(a, "--max-errors") == 0) {
                if (i + 1 >= argc) {
                    free(nargv);
                    return usage_error("missing argument for '--max-errors'");
                }
                v = argv[++i];
            } else {
                v = a + 13;
            }
            errno = 0;
            val = strtol(v, &end, 10);
            if (errno != 0 || end == v || *end != '\0' || val <= 0) {
                free(nargv);
                return usage_error_quoted("invalid --max-errors value '", v, "'");
            }
            continue;
        }
        nargv[n++] = argv[i];
    }
    *out_argc = n;
    *out_argv = nargv;
    return 0;
}

static int driver_dispatch(int argc, char **argv) {
    const char *cmd;

    diag_set_context(AEGIR_VERSION, argc, argv);
    if (argc < 2) {
        return usage_error("missing command");
    }
    cmd = argv[1];

    if (strcmp(cmd, "version") == 0) {
        if (argc > 2) {
            const char *tok = argv[2];
            if (argc == 3 && strcmp(tok, "--json") == 0) {
                char buf[256];
                int n = snprintf(buf, sizeof(buf),
                                 "{\"schema_version\":1,\"version\":\"%s\",\"compiler\":\"aegir %s\"}\n",
                                 AEGIR_VERSION, AEGIR_VERSION);
                if (n <= 0 || (size_t)n >= sizeof(buf) ||
                    !io_write_all(1, buf, (size_t)n)) {
                    return 1;
                }
                return 0;
            }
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
    if (strcmp(cmd, "fmt") == 0) {
        return cmd_fmt(argc, argv);
    }
    if (strcmp(cmd, "lint") == 0) {
        return cmd_lint(argc, argv);
    }
    if (strcmp(cmd, "fix") == 0) {
        return cmd_fix(argc, argv);
    }
    if (strcmp(cmd, "audit") == 0) {
        return cmd_audit(argc, argv);
    }
    if (strcmp(cmd, "doc") == 0) {
        return cmd_doc(argc, argv);
    }
    if (strcmp(cmd, "test") == 0) {
        return cmd_test(argc, argv);
    }
    if (strcmp(cmd, "lsp") == 0) {
        return cmd_lsp(argc, argv);
    }
    if (strcmp(cmd, "bench") == 0) {
        return cmd_bench(argc, argv);
    }
    if (pkg_is_command(cmd)) {
        return cmd_pkg(argc, argv);
    }
    {
        static const char *const cmds[] = {
            "run", "build", "check", "verify", "fmt", "lint", "fix", "doc",
            "audit", "test", "lsp", "bench", "add", "remove", "update", "tree",
            "fetch", "vendor", "version", "--help"
        };
        const char *sug = suggest_among(cmd, cmds,
                                        sizeof(cmds) / sizeof(cmds[0]));
        if (sug != NULL && strcmp(sug, "--help") == 0) {
            return usage_error("unknown command (did you mean '--help'?)");
        }
        if (sug != NULL) {
            err_str("lang: error: unknown command '");
            err_str(cmd);
            err_str("' (did you mean '");
            err_str(sug);
            err_str("'?)\n");
            err_str(USAGE_LINE);
            return 2;
        }
    }
    return usage_error_quoted("unknown command '", cmd, "'");
}

int driver_main(int argc, char **argv) {
    int fargc = 0;
    char **fargv = NULL;
    int rc;
    int fres = filter_global_options(argc, argv, &fargc, &fargv);
    if (fres != 0) {
        return fres == 1 ? 1 : fres;
    }
    rc = driver_dispatch(fargc, fargv);
    free(fargv);
    return rc;
}
