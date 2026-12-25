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

#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0
#endif

#include "ast/ast.h"
#include "codegen/emit_c.h"
#include "codegen/llvm.h"
#include "codegen/emit_native.h"
#include "common/arena.h"
#include "common/diag.h"
#include "common/io.h"
#include "common/sha256.h"
#include "common/source.h"
#include "common/util.h"
#include "ir/bytecode.h"
#include "ir/cfg.h"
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
    "usage: aegir <command> [options] [args] (see 'aegir --help')\n"
    "commands: run build check verify fmt lint fix doc test lsp bench version "
    "add remove update tree fetch vendor audit\n";
static const char *const HELP_TEXT =
    "aegir - Aegir compiler, VM, native C/LLVM/machine-code backends, and toolchain (M5)\n"
    "\n"
    "usage:\n"
    "  aegir run <file.agr> [--release] [--backend=c|llvm|native] [--json] [-v]\n"
    "            [--locked] [--offline] [--no-cache] [--features a,b] [-- args...]\n"
    "  aegir build [<file.agr>] [-o <path>] [--emit=c|ir|header|proof|proof-lean|cfg|llvm|asm|obj]\n"
    "              [-O0..-O3] [--release] [--trap-frames] [--no-check-elision]\n"
    "              [--check-proof <path>] [--backend=c|llvm|native] [--lto]\n"
    "              [--target=x86_64-linux|aarch64-linux]\n"
    "              [--pgo-generate <dir>] [--pgo-use <dir>] [--link <obj-or-lib>]\n"
    "              [--json] [-v] [--locked] [--offline] [--no-cache] [--features a,b] [-j N]\n"
    "  aegir check [<file.agr>] [--json] [-v] [--locked] [--offline]\n"
    "              [--features a,b]\n"
    "  aegir verify <file.agr> [--list] [--json] [--emit-lean] [--no-cache]\n"
    "               [--timeout <ms>] [--solver <path>] [--allow-runtime] [-v]\n"
    "  aegir fmt [files...] [--check] [--stdin] [--json] [--line-width=N]\n"
    "            [--config=PATH] [--no-config]\n"
    "  aegir lint <files...> [--json] [--fix] [--allow W####] [--deny W####]\n"
    "  aegir fix [files...] [--rule <name>] [--check] [--json] [--write]\n"
    "  aegir audit [paths...] [--json] [--waivers <path>]\n"
    "  aegir doc [check|build] [--check] [--build] [--json]\n"
    "  aegir test [paths...] [-run <regex>] [--docs] [--native] [--json]\n"
    "  aegir lsp [--stdio]\n"
    "  aegir bench [--check] [--strict] [--compile] [--json] [--iterations N] [--out P]\n"
    "  aegir add <name> --path <dir> | --git <url> [--rev r] | --registry <url> [--version v] [--features a,b] [--json]\n"
    "  aegir remove <name> [--json]\n"
    "  aegir update [--json] [--offline] [--locked]\n"
    "  aegir fetch [--json] [--offline] [--locked]\n"
    "  aegir vendor [--json] [--check] [--offline]\n"
    "  aegir audit [--json] [--offline]\n"
    "  aegir tree [--json] [--offline]\n"
    "  aegir version\n"
    "  aegir --help\n"
    "\n"
    "commands:\n"
    "  run      compile and execute an .agr file or package (VM by default;\n"
    "           --release builds and runs the native C backend)\n"
    "  build    compile an .agr file or package to a native executable (C, direct LLVM IR, or native machine code)\n"
    "  check    parse and typecheck without lowering or executing\n"
    "  verify   extract and discharge contract proof obligations\n"
    "  fmt      format sources to the canonical style (--check/--stdin/--config)\n"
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

static size_t optimizer_json_name(char *out, size_t cap,
                                  const uint8_t *name, uint32_t len) {
    size_t n = 0;
    uint32_t i;
    if (cap == 0) {
        return 0;
    }
    out[n++] = '"';
    for (i = 0; i < len && n + 8u < cap; i++) {
        unsigned char c = name[i];
        if (c == '"' || c == '\\') {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c == '\n') {
            out[n++] = '\\';
            out[n++] = 'n';
        } else if (c == '\r') {
            out[n++] = '\\';
            out[n++] = 'r';
        } else if (c == '\t') {
            out[n++] = '\\';
            out[n++] = 't';
        } else if (c < 0x20u || c == 0x7Fu) {
            n += (size_t)snprintf(out + n, cap - n, "\\u%04x",
                                  (unsigned)c);
        } else {
            out[n++] = (char)c;
        }
    }
    out[n++] = '"';
    out[n] = '\0';
    return n;
}

static void optimizer_check_totals(const BcModule *mod, OptCheckStats *out) {
    uint32_t fi;
    memset(out, 0, sizeof(*out));
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        OptCheckStats cs;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        optimize_check_stats(fn, &cs);
        out->overflow_elided += cs.overflow_elided;
        out->overflow_retained += cs.overflow_retained;
        out->div_elided += cs.div_elided;
        out->div_retained += cs.div_retained;
        out->bounds_elided += cs.bounds_elided;
        out->bounds_retained += cs.bounds_retained;
    }
}

static void optimizer_stats_output(const BcModule *mod, const OptStats *stats,
                                   bool verbose, bool json) {
    char line[1024];
    char name_json[2048];
    OptCheckStats totals;
    uint32_t fi;
    int n;
    if (!verbose || mod == NULL || stats == NULL) {
        return;
    }
    optimizer_check_totals(mod, &totals);
    if (json) {
        err_str("{\"schema_version\":1,\"optimizer\":{\"totals\":{");
        n = snprintf(
            line, sizeof(line),
            "\"inlined\":%u,\"folded\":%u,\"identity_elided\":%u,"
            "\"removed\":%u,"
            "\"overflow_elided\":%u,\"overflow_retained\":%u,"
            "\"div_elided\":%u,\"div_retained\":%u,"
            "\"bounds_elided\":%u,\"bounds_retained\":%u,"
            "\"copies_removed\":%u,\"scalar_replaced\":%u,"
            "\"const_propagated\":%u,\"dead_stores\":%u",
            (unsigned)stats->inlined, (unsigned)stats->folded,
            (unsigned)stats->elided, (unsigned)stats->removed,
            (unsigned)totals.overflow_elided,
            (unsigned)totals.overflow_retained,
            (unsigned)totals.div_elided, (unsigned)totals.div_retained,
            (unsigned)totals.bounds_elided,
            (unsigned)totals.bounds_retained,
            (unsigned)stats->copies_removed,
            (unsigned)stats->scalar_replaced,
            (unsigned)stats->const_propagated,
            (unsigned)stats->dead_stores);
        if (n > 0 && (size_t)n < sizeof(line)) {
            err_str(line);
        }
        err_str("},\"functions\":[");
        {
            bool first_fn = true;
            for (fi = 0; fi < mod->nfuncs; fi++) {
                const BcFunction *fn = &mod->funcs[fi];
                OptCheckStats cs;
                if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                    continue;
                }
                optimize_check_stats(fn, &cs);
                if (!first_fn) {
                    err_str(",");
                }
                first_fn = false;
                optimizer_json_name(name_json, sizeof(name_json), fn->name,
                                    fn->name_len);
                err_str("{\"name\":");
                err_str(name_json);
                n = snprintf(
                    line, sizeof(line),
                    ",\"index\":%u,\"inlined\":%u,\"folded\":%u,"
                    "\"identity_elided\":%u,\"removed\":%u,"
                    "\"overflow_elided\":%u,\"overflow_retained\":%u,"
                    "\"div_elided\":%u,\"div_retained\":%u,"
                    "\"bounds_elided\":%u,\"bounds_retained\":%u,"
                    "\"copies_removed\":%u,\"scalar_replaced\":%u,"
                    "\"const_propagated\":%u,\"dead_stores\":%u}",
                    (unsigned)fi, (unsigned)fn->opt_inlined,
                    (unsigned)fn->opt_folded, (unsigned)fn->opt_elided,
                    (unsigned)fn->opt_removed,
                    (unsigned)cs.overflow_elided,
                    (unsigned)cs.overflow_retained,
                    (unsigned)cs.div_elided, (unsigned)cs.div_retained,
                    (unsigned)cs.bounds_elided,
                    (unsigned)cs.bounds_retained,
                    (unsigned)fn->opt_copies_removed,
                    (unsigned)fn->opt_scalar_replaced,
                    (unsigned)fn->opt_const_propagated,
                    (unsigned)fn->opt_dead_stores);
                if (n > 0 && (size_t)n < sizeof(line)) {
                    err_str(line);
                }
            }
        }
        err_str("]}}\n");
        return;
    }
    n = snprintf(line, sizeof(line),
                 "optimizer: total inlined=%u folded=%u identity_elided=%u "
                 "removed=%u overflow_elided=%u overflow_retained=%u "
                 "div_elided=%u div_retained=%u bounds_elided=%u "
                 "bounds_retained=%u copies_removed=%u scalar_replaced=%u "
                 "const_propagated=%u dead_stores=%u\n",
                 (unsigned)stats->inlined, (unsigned)stats->folded,
                 (unsigned)stats->elided, (unsigned)stats->removed,
                 (unsigned)totals.overflow_elided,
                 (unsigned)totals.overflow_retained,
                 (unsigned)totals.div_elided,
                 (unsigned)totals.div_retained,
                 (unsigned)totals.bounds_elided,
                 (unsigned)totals.bounds_retained,
                 (unsigned)stats->copies_removed,
                 (unsigned)stats->scalar_replaced,
                 (unsigned)stats->const_propagated,
                 (unsigned)stats->dead_stores);
    if (n > 0 && (size_t)n < sizeof(line)) {
        err_str(line);
    }
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        OptCheckStats cs;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        optimize_check_stats(fn, &cs);
        n = snprintf(line, sizeof(line),
                     "optimizer: fn=%.*s inlined=%u folded=%u "
                     "identity_elided=%u removed=%u overflow_elided=%u "
                     "overflow_retained=%u div_elided=%u div_retained=%u "
                     "bounds_elided=%u bounds_retained=%u copies_removed=%u "
                     "scalar_replaced=%u const_propagated=%u dead_stores=%u\n",
                     (int)fn->name_len,
                     fn->name != NULL ? (const char *)fn->name : "",
                     (unsigned)fn->opt_inlined, (unsigned)fn->opt_folded,
                     (unsigned)fn->opt_elided, (unsigned)fn->opt_removed,
                     (unsigned)cs.overflow_elided,
                     (unsigned)cs.overflow_retained,
                     (unsigned)cs.div_elided, (unsigned)cs.div_retained,
                     (unsigned)cs.bounds_elided,
                     (unsigned)cs.bounds_retained,
                     (unsigned)fn->opt_copies_removed,
                     (unsigned)fn->opt_scalar_replaced,
                     (unsigned)fn->opt_const_propagated,
                     (unsigned)fn->opt_dead_stores);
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
    err_str("aegir: error: ");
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
        "--emit=proof", "--emit=proof-lean", "--emit=cfg", "--emit=llvm",
        "--emit=obj", "--emit=asm", "--check-proof", "--emit-lean",
        "-o", "--link", "--lto",
        "--pgo-generate", "--pgo-use",
        "--backend=c", "--backend=llvm", "--backend=native", "--target",
        "--target=x86_64-linux", "--target=aarch64-linux", "--trap-frames",
        "--no-check-elision", "--check", "--stdin",
        "--line-width", "--config", "--no-config", "--fix", "--allow",
        "--deny", "--rule", "--write",
        "--docs", "--native", "--run", "--list", "--timeout", "--solver",
        "--allow-runtime", "--iterations", "--out", "--path", "--build",
        "--stdio", "--compile", "--strict", "--color", "--no-color", "--max-errors",
        "-O0", "-O1", "-O2", "-O3", "-h", "--help"
    };
    err_str("aegir: error: ");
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
    err_str("aegir: error: cannot read '");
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
    const char *emit; /* "c", "ir", "header", "proof", "proof-lean", "cfg", "llvm", or NULL */
    const char *check_proof; /* path to proof certificate JSON to verify */
    const char *backend; /* "c" (default) or "llvm" */
    NativeTarget target; /* machine for --emit=obj|asm */
    int opt_level;
    bool check_elision;
    bool trap_frames;
    bool release;
    bool lto;
    const char *pgo_generate;
    const char *pgo_use;
    bool verbose;
    bool json;
    const char *links[16];
    size_t nlinks;
    bool no_cache;
    int jobs;
    const char *config; /* release/debug cache namespace */
    PkgContext *pkg;
    bool pkg_active;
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

static bool write_generated_c_file(const char *path, const char *data,
                                   size_t len) {
    static const char prefix[] = "#line 1 \"/aegir-generated.c\"\n";
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    bool ok = true;
    size_t off = 0;
    if (fd < 0) {
        return false;
    }
    while (off < sizeof(prefix) - 1u) {
        ssize_t n = write(fd, prefix + off, sizeof(prefix) - 1u - off);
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
    off = 0;
    while (ok && off < len) {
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

static const char *cc_opt_flag(int opt_level) {
    return opt_level <= 0 ? "-O0" :
           opt_level == 1 ? "-O1" :
           opt_level == 2 ? "-O2" : "-O3";
}

static const char *backend_name_of(const BuildOptions *bo) {
    return (bo != NULL && bo->backend != NULL && bo->backend[0] != '\0')
               ? bo->backend : "c";
}

static char *cc_program_for_backend(const char *backend) {
    const char *env;
    const char *fallback;
    if (backend != NULL && strcmp(backend, "llvm") == 0) {
        env = getenv("LLVM_CC");
        fallback = "clang";
    } else {
        env = getenv("CC");
        fallback = "cc";
    }
    if (env == NULL || env[0] == '\0') {
        env = fallback;
    }
    return xstrdup(env);
}

static char *cc_include_dir_arg(const char *include_dir) {
    if (include_dir[0] == '/') {
        return xstrdup(include_dir);
    }
    {
        char cwd_buf[PATH_MAX];
        if (getcwd(cwd_buf, sizeof(cwd_buf)) != NULL) {
            return path_join(cwd_buf, include_dir);
        }
    }
    return xstrdup(include_dir);
}

static char *path_absolute_copy(const char *path) {
    char cwd[PATH_MAX];
    if (path == NULL) {
        return NULL;
    }
    if (path[0] == '/') {
        return xstrdup(path);
    }
    if (getcwd(cwd, sizeof(cwd)) == NULL) {
        return xstrdup(path);
    }
    return path_join(cwd, path);
}

static char *flag_with_path(const char *flag, const char *path) {
    size_t need = strlen(flag) + strlen(path) + 1u;
    char *out = (char *)xmalloc_or_fatal(need);
    snprintf(out, need, "%s%s", flag, path);
    return out;
}

/* Build a -fdebug-prefix-map flag for the path from the current working
 * directory to tmpdir. LTO/link-time debug emission turns relative #line
 * directories into paths relative to the link cwd; mapping that relative
 * prefix keeps LTO/PGO artifacts reproducible across temporary directories. */
static char *relative_tmpdir_debug_flag(const char *tmpdir) {
    char cwd[PATH_MAX];
    char real[PATH_MAX];
    size_t i;
    size_t common = 0;
    size_t count = 0;
    size_t need;
    const char *cwd_rest;
    const char *target;
    size_t target_rest;
    char *out;
    char *p;
    if (tmpdir == NULL || getcwd(cwd, sizeof(cwd)) == NULL ||
        realpath(tmpdir, real) == NULL) {
        return NULL;
    }
    i = 0;
    while (cwd[i] != '\0' && real[i] != '\0' && cwd[i] == real[i]) {
        if (cwd[i] == '/') {
            common = i + 1u;
        }
        i++;
    }
    if (cwd[i] == '\0' &&
        (real[i] == '\0' || real[i] == '/')) {
        common = i;
    } else if (real[i] == '\0' &&
               (cwd[i] == '\0' || cwd[i] == '/')) {
        common = i;
    }
    cwd_rest = cwd + common;
    target = real + common;
    if (*cwd_rest == '/') {
        cwd_rest++;
    }
    if (*target == '/') {
        target++;
    }
    if (*cwd_rest == '\0' && *target == '\0') {
        return NULL;
    }
    for (i = 0; cwd_rest[i] != '\0'; i++) {
        if (cwd_rest[i] != '/' &&
            (i == 0 || cwd_rest[i - 1u] == '/')) {
            count++;
        }
    }
    target_rest = strlen(target);
    need = 19u + count * 3u + target_rest + 12u + 1u;
    out = (char *)xmalloc_or_fatal(need);
    p = out;
    memcpy(p, "-fdebug-prefix-map=", 19u);
    p += 19u;
    for (i = 0; i < count; i++) {
        memcpy(p, "../", 3u);
        p += 3u;
    }
    memcpy(p, target, target_rest);
    p += target_rest;
    memcpy(p, "=aegir-build", 12u);
    p[12] = '\0';
    return out;
}

static void append_cc_feature_args(char *argv[], int *n, const BuildOptions *bo,
                                   const char *tmpdir, bool compile) {
    bool optional_tier;
    if (bo == NULL) {
        return;
    }
    optional_tier = bo->lto ||
                    (bo->pgo_generate != NULL && bo->pgo_generate[0] != '\0') ||
                    (bo->pgo_use != NULL && bo->pgo_use[0] != '\0');
    if (bo->lto) {
        argv[(*n)++] = xstrdup("-flto");
    }
    if (bo->pgo_generate != NULL && bo->pgo_generate[0] != '\0') {
        char *pgo_gen_abs = path_absolute_copy(bo->pgo_generate);
        argv[(*n)++] = flag_with_path("-fprofile-generate=", pgo_gen_abs);
        free(pgo_gen_abs);
        argv[(*n)++] = flag_with_path("-fprofile-prefix-path=", tmpdir);
    }
    if (compile && bo->pgo_use != NULL && bo->pgo_use[0] != '\0') {
        char *pgo_use_abs = path_absolute_copy(bo->pgo_use);
        argv[(*n)++] = flag_with_path("-fprofile-use=", pgo_use_abs);
        free(pgo_use_abs);
        argv[(*n)++] = flag_with_path("-fprofile-prefix-path=", tmpdir);
        argv[(*n)++] = xstrdup("-fprofile-correction");
    }
    if (optional_tier) {
        char *relflag = relative_tmpdir_debug_flag(tmpdir);
        argv[(*n)++] = xstrdup("-gno-record-gcc-switches");
        argv[(*n)++] = xstrdup("-frandom-seed=aegir-build");
        if (relflag != NULL) {
            argv[(*n)++] = relflag;
        }
    }
}

/* Generated C carries full debug info when trap frames are on. Optimized code
 * keeps line tables and functions only: tracking where its variables live
 * takes C compilers up to 40% of their time and rarely finds them. */
static const char *cc_debug_flag(const BuildOptions *bo) {
    return bo != NULL && bo->opt_level > 0 && !bo->trap_frames ? "-g1" : "-g";
}

/* Without this a hot loop's speed depends on where it happens to land: the
 * same machine code was measured 13% slower at some addresses. */
#define CC_LOOP_ALIGN_FLAG "-falign-loops=32"

static int invoke_cc_compile(const char *gen_c, const char *obj_path,
                             const BuildOptions *bo, const char *include_dir,
                             const char *tmpdir) {
    enum { MAX_ARGS = 64 };
    char *argv[MAX_ARGS];
    int n = 0;
    int i;
    int opt_level = bo != NULL ? bo->opt_level : 2;
    char *c_arg = cc_program_for_backend(backend_name_of(bo));
    char *opt = xstrdup(cc_opt_flag(opt_level));
    char *abs_inc = cc_include_dir_arg(include_dir);
    char *incflag;
    char *mapflag = (char *)xmalloc_or_fatal(strlen(tmpdir) + 64u);
    const char *gen_name = strrchr(gen_c, '/');
    const char *obj_name = strrchr(obj_path, '/');
    int rc;
    incflag = (char *)xmalloc_or_fatal(strlen(abs_inc) + 3u);
    sprintf(incflag, "-I%s", abs_inc);
    sprintf(mapflag, "-ffile-prefix-map=%s=aegir-build", tmpdir);
    gen_name = gen_name != NULL ? gen_name + 1 : gen_c;
    obj_name = obj_name != NULL ? obj_name + 1 : obj_path;
    argv[n++] = c_arg;
    argv[n++] = xstrdup("-std=c11");
    argv[n++] = opt;
    if (opt_level >= 2) {
        argv[n++] = xstrdup(CC_LOOP_ALIGN_FLAG);
    }
    argv[n++] = xstrdup("-Wall");
    argv[n++] = xstrdup("-Wextra");
    argv[n++] = xstrdup("-Werror");
    argv[n++] = xstrdup("-Wno-infinite-recursion");
    argv[n++] = xstrdup("-D_POSIX_C_SOURCE=200809L");
    if (!(bo != NULL &&
          (bo->lto ||
           (bo->pgo_generate != NULL && bo->pgo_generate[0] != '\0') ||
           (bo->pgo_use != NULL && bo->pgo_use[0] != '\0')))) {
        argv[n++] = xstrdup(cc_debug_flag(bo));
    }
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
    append_cc_feature_args(argv, &n, bo, tmpdir, true);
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

static int invoke_cc_link(const char *const *objs, size_t nobjs,
                          const char *out_path,
                          const char *rt_lib, const char *rt_src,
                          const char *const *links, size_t nlinks,
                          const BuildOptions *bo, const char *tmpdir) {
    char **argv = (char **)xmalloc_or_fatal((nobjs + nlinks + 32u) *
                                            sizeof(char *));
    int n = 0;
    int i;
    int rc;
    char *c_arg = cc_program_for_backend(backend_name_of(bo));
    argv[n++] = c_arg;
    argv[n++] = xstrdup("-std=c11");
#ifdef AEGIR_CONFIG_ASAN
    argv[n++] = xstrdup("-fsanitize=address,undefined");
    argv[n++] = xstrdup("-fno-sanitize-recover=all");
#endif
#ifdef AEGIR_CONFIG_TSAN
    argv[n++] = xstrdup("-fsanitize=thread");
#endif
    append_cc_feature_args(argv, &n, bo, tmpdir, false);
    for (i = 0; (size_t)i < nobjs; i++) {
        argv[n++] = path_absolute_copy(objs[i]);
    }
    if (rt_lib != NULL) {
        argv[n++] = path_absolute_copy(rt_lib);
    } else {
        argv[n++] = path_absolute_copy(rt_src);
    }
    for (i = 0; (size_t)i < nlinks; i++) {
        argv[n++] = path_absolute_copy(links[i]);
    }
    argv[n++] = xstrdup("-pthread");
    argv[n++] = xstrdup("-o");
    argv[n++] = xstrdup(out_path);
    argv[n] = NULL;
    rc = run_process_cwd(argv, tmpdir);
    for (i = 0; i < n; i++) {
        free(argv[i]);
    }
    free(argv);
    return rc;
}

static char *find_ld_program(void) {
    const char *env = getenv("AEGIR_LD");
    const char *path;
    if (env != NULL && env[0] != '\0') {
        return xstrdup(env);
    }
    path = getenv("PATH");
    if (path != NULL && path[0] != '\0') {
        char *copy = xstrdup(path);
        char *save = NULL;
        char *dir = strtok_r(copy, ":", &save);
        while (dir != NULL) {
            char *cand = path_join(dir[0] == '\0' ? "." : dir, "ld");
            if (access(cand, X_OK) == 0) {
                free(copy);
                return cand;
            }
            free(cand);
            dir = strtok_r(NULL, ":", &save);
        }
        free(copy);
    }
    {
        static const char *const fallbacks[] = {
            "/usr/bin/ld", "/bin/ld", "/usr/sbin/ld", "/sbin/ld"
        };
        size_t k;
        for (k = 0; k < sizeof(fallbacks) / sizeof(fallbacks[0]); k++) {
            if (access(fallbacks[k], X_OK) == 0) {
                return xstrdup(fallbacks[k]);
            }
        }
    }
    return xstrdup("ld");
}

typedef struct LinkPaths {
    char crt1[PATH_MAX];
    char crti[PATH_MAX];
    char crtn[PATH_MAX];
    char interp[PATH_MAX];
    char dirs[8][PATH_MAX];
    size_t ndirs;
    bool pie;
} LinkPaths;

/* Host toolchain layout for direct native linking. */
#if defined(__aarch64__)
#define HOST_LD_EMULATION "aarch64linux"
#define HOST_LIB_DIRS \
    "/usr/lib/aarch64-linux-gnu", "/usr/lib/aarch64-unknown-linux-gnu", \
    "/usr/lib64", "/usr/lib", "/lib/aarch64-linux-gnu", "/lib64", \
    "/lib", "/usr/local/lib"
#define HOST_INTERPS \
    "/lib/ld-linux-aarch64.so.1", "/lib64/ld-linux-aarch64.so.1", \
    "/usr/lib/ld-linux-aarch64.so.1", \
    "/usr/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1", \
    "/usr/lib64/ld-linux-aarch64.so.1", \
    "/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1"
#else
#define HOST_LD_EMULATION "elf_x86_64"
#define HOST_LIB_DIRS \
    "/usr/lib/x86_64-linux-gnu", "/usr/lib/x86_64-pc-linux-gnu", \
    "/usr/lib64", "/usr/lib", "/lib/x86_64-linux-gnu", "/lib64", \
    "/lib", "/usr/local/lib"
#define HOST_INTERPS \
    "/lib64/ld-linux-x86-64.so.2", "/lib/ld-linux-x86-64.so.2", \
    "/usr/lib/ld-linux-x86-64.so.2", \
    "/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2", \
    "/usr/lib64/ld-linux-x86-64.so.2", \
    "/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"
#endif

static bool probe_in_std_dirs(const char *name, char out[PATH_MAX]) {
    static const char *const dirs[] = { HOST_LIB_DIRS };
    size_t k;
    for (k = 0; k < sizeof(dirs) / sizeof(dirs[0]); k++) {
        char path[PATH_MAX];
        if (snprintf(path, sizeof(path), "%s/%s", dirs[k], name) <
                (int)sizeof(path) &&
            access(path, R_OK) == 0) {
            memcpy(out, path, strlen(path) + 1u);
            return true;
        }
    }
    return false;
}

static bool collect_link_paths(LinkPaths *lp) {
    static const char *const dirs[] = { HOST_LIB_DIRS };
    static const char *const interps[] = { HOST_INTERPS };
    size_t k;
    memset(lp, 0, sizeof(*lp));
    if (probe_in_std_dirs("crt1.o", lp->crt1)) {
        lp->pie = false;
    } else if (probe_in_std_dirs("Scrt1.o", lp->crt1)) {
        lp->pie = true;
    } else {
        return false;
    }
    if (!probe_in_std_dirs("crti.o", lp->crti) ||
        !probe_in_std_dirs("crtn.o", lp->crtn)) {
        return false;
    }
    for (k = 0; k < sizeof(interps) / sizeof(interps[0]); k++) {
        if (access(interps[k], R_OK) == 0) {
            memcpy(lp->interp, interps[k], strlen(interps[k]) + 1u);
            break;
        }
    }
    if (lp->interp[0] == '\0') {
        return false;
    }
    for (k = 0; k < sizeof(dirs) / sizeof(dirs[0]) && lp->ndirs < 8u; k++) {
        char cand[PATH_MAX];
        struct stat sb;
        bool has_libc = false;
        if (snprintf(cand, sizeof(cand), "%s/libc.so", dirs[k]) <
                (int)sizeof(cand) &&
            access(cand, R_OK) == 0) {
            has_libc = true;
        }
        if (!has_libc &&
            snprintf(cand, sizeof(cand), "%s/libc.a", dirs[k]) <
                (int)sizeof(cand) &&
            access(cand, R_OK) == 0) {
            has_libc = true;
        }
        if (!has_libc) {
            continue;
        }
        if (stat(dirs[k], &sb) != 0 || !S_ISDIR(sb.st_mode)) {
            continue;
        }
        if (strlen(dirs[k]) < sizeof(lp->dirs[0])) {
            size_t j;
            bool dup = false;
            for (j = 0; j < lp->ndirs; j++) {
                if (strcmp(lp->dirs[j], dirs[k]) == 0) {
                    dup = true;
                    break;
                }
            }
            if (!dup) {
                memcpy(lp->dirs[lp->ndirs], dirs[k], strlen(dirs[k]) + 1u);
                lp->ndirs++;
            }
        }
    }
    if (lp->ndirs == 0) {
        return false;
    }
    return true;
}

static int invoke_ld_link(const char *obj_path, const char *out_path,
                          const char *rt_lib, const char *const *links,
                          size_t nlinks, const BuildOptions *bo) {
    enum { MAX_ARGS = 160 };
    char *argv[MAX_ARGS];
    int n = 0;
    size_t i;
    int rc;
    char *ld;
    LinkPaths lp;
    bool want_pthread = false;
    (void)bo;
    if (!collect_link_paths(&lp)) {
        return 126;
    }
    ld = find_ld_program();
    argv[n++] = ld;
    argv[n++] = xstrdup("-m");
    argv[n++] = xstrdup(HOST_LD_EMULATION);
    argv[n++] = xstrdup("--build-id=none");
    argv[n++] = xstrdup("-z");
    argv[n++] = xstrdup("noexecstack");
    if (lp.pie) {
        argv[n++] = xstrdup("-pie");
    }
    argv[n++] = xstrdup("-o");
    argv[n++] = path_absolute_copy(out_path);
    argv[n++] = path_absolute_copy(lp.crt1);
    argv[n++] = path_absolute_copy(lp.crti);
#ifdef AEGIR_CONFIG_ASAN
    argv[n++] = xstrdup(AEGIR_SANITIZER_LIB);
#endif
#ifdef AEGIR_CONFIG_TSAN
    argv[n++] = xstrdup(AEGIR_SANITIZER_LIB);
#endif
    argv[n++] = path_absolute_copy(obj_path);
    argv[n++] = path_absolute_copy(rt_lib);
    for (i = 0; i < nlinks && (size_t)n < MAX_ARGS - 24u; i++) {
        if (links[i][0] == '-') {
            argv[n++] = xstrdup(links[i]);
        } else {
            argv[n++] = path_absolute_copy(links[i]);
        }
    }
    for (i = 0; i < lp.ndirs && (size_t)n < MAX_ARGS - 16u; i++) {
        char *flag = flag_with_path("-L", lp.dirs[i]);
        argv[n++] = flag;
        {
            char cand[PATH_MAX];
            if (!want_pthread &&
                (snprintf(cand, sizeof(cand), "%s/libpthread.so",
                          lp.dirs[i]) < (int)sizeof(cand) &&
                     access(cand, R_OK) == 0)) {
                want_pthread = true;
            }
            if (!want_pthread &&
                (snprintf(cand, sizeof(cand), "%s/libpthread.a",
                          lp.dirs[i]) < (int)sizeof(cand) &&
                 access(cand, R_OK) == 0)) {
                want_pthread = true;
            }
        }
    }
#ifdef AEGIR_CONFIG_ASAN
    argv[n++] = xstrdup(AEGIR_UBSAN_LIB);
#endif
    argv[n++] = xstrdup("-lc");
    if (want_pthread) {
        argv[n++] = xstrdup("-lpthread");
    }
    argv[n++] = xstrdup("-dynamic-linker");
    argv[n++] = path_absolute_copy(lp.interp);
    argv[n++] = path_absolute_copy(lp.crtn);
    argv[n] = NULL;
    rc = run_process_cwd(argv, NULL);
    for (i = 0; i < (size_t)n; i++) {
        free(argv[i]);
    }
    return rc;
}

static int invoke_llvm_compile_ir(const char *gen_ll, const char *obj_path,
                                  const BuildOptions *bo,
                                  const char *tmpdir) {
    enum { MAX_ARGS = 64 };
    char *argv[MAX_ARGS];
    int n = 0;
    int i;
    int opt_level = bo != NULL ? bo->opt_level : 2;
    char *llvm_cc = cc_program_for_backend("llvm");
    char *opt = xstrdup(cc_opt_flag(opt_level));
    char *mapflag = (char *)xmalloc_or_fatal(strlen(tmpdir) + 64u);
    const char *ll_name = strrchr(gen_ll, '/');
    const char *obj_name = strrchr(obj_path, '/');
    int rc;
    sprintf(mapflag, "-ffile-prefix-map=%s=aegir-build", tmpdir);
    ll_name = ll_name != NULL ? ll_name + 1 : gen_ll;
    obj_name = obj_name != NULL ? obj_name + 1 : obj_path;
    argv[n++] = llvm_cc;
    argv[n++] = opt;
    argv[n++] = xstrdup("-Wno-override-module");
    if (bo != NULL &&
        (bo->lto ||
         (bo->pgo_generate != NULL && bo->pgo_generate[0] != '\0') ||
         (bo->pgo_use != NULL && bo->pgo_use[0] != '\0'))) {
        argv[n++] = xstrdup("-g0");
    } else {
        argv[n++] = xstrdup("-g");
    }
    argv[n++] = mapflag;
#ifdef AEGIR_CONFIG_ASAN
    argv[n++] = xstrdup("-fsanitize=address,undefined");
    argv[n++] = xstrdup("-fno-sanitize-recover=all");
    argv[n++] = xstrdup("-fno-omit-frame-pointer");
#endif
#ifdef AEGIR_CONFIG_TSAN
    argv[n++] = xstrdup("-fsanitize=thread");
#endif
    if (bo != NULL && bo->lto) {
        argv[n++] = xstrdup("-flto");
    }
    argv[n++] = xstrdup("-c");
    argv[n++] = xstrdup(ll_name);
    argv[n++] = xstrdup("-o");
    argv[n++] = xstrdup(obj_name);
    argv[n] = NULL;
    rc = run_process_cwd(argv, tmpdir);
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

/* ------------------------------------------------------------------ */
/* Single-file native object cache                                     */
/* ------------------------------------------------------------------ */

#define NATIVE_CACHE_SCHEMA "aegir-native-object-cache-v1"
#define NATIVE_CACHE_MAX_META 4096u
#define NATIVE_CACHE_MAX_OBJ (128u * 1024u * 1024u)

static const char *driver_target_name(void) {
#if defined(__x86_64__) && defined(__linux__)
    return "x86_64-linux";
#elif defined(__aarch64__) && defined(__linux__)
    return "aarch64-linux";
#else
    return "lp64-unknown";
#endif
}

static void hash_field_bytes(Sha256 *sh, const void *data, size_t len) {
    uint8_t hdr[8];
    uint64_t v = (uint64_t)len;
    unsigned i;
    for (i = 0; i < 8u; i++) {
        hdr[i] = (uint8_t)(v >> (8u * i));
    }
    sha256_update(sh, hdr, sizeof(hdr));
    if (len > 0) {
        sha256_update(sh, data, len);
    }
}

static void hash_field_str(Sha256 *sh, const char *s) {
    if (s == NULL) {
        s = "";
    }
    hash_field_bytes(sh, s, strlen(s));
}

static void hash_field_u32(Sha256 *sh, uint32_t v) {
    uint8_t b[4];
    b[0] = (uint8_t)(v & 0xffu);
    b[1] = (uint8_t)((v >> 8u) & 0xffu);
    b[2] = (uint8_t)((v >> 16u) & 0xffu);
    b[3] = (uint8_t)((v >> 24u) & 0xffu);
    sha256_update(sh, b, sizeof(b));
}

static bool hash_fd_sha256(int fd, uint8_t out[32], uint64_t *size_out) {
    Sha256 sh;
    uint8_t buf[8192];
    uint64_t total = 0;
    sha256_init(&sh);
    for (;;) {
        ssize_t n = read(fd, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            return false;
        }
        if (n == 0) {
            break;
        }
        sha256_update(&sh, buf, (size_t)n);
        total += (uint64_t)n;
    }
    sha256_final(&sh, out);
    if (size_out != NULL) {
        *size_out = total;
    }
    return true;
}

static bool hash_file_path(const char *path, uint8_t out[32]) {
    int fd = open(path, O_RDONLY);
    bool ok;
    if (fd < 0) {
        return false;
    }
    ok = hash_fd_sha256(fd, out, NULL);
    (void)close(fd);
    return ok;
}

static bool hash_file_nofollow(const char *path, uint8_t out[32],
                               uint64_t *size_out) {
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    struct stat sb;
    bool ok;
    uint64_t size = 0;
    if (fd < 0) {
        return false;
    }
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0) {
        (void)close(fd);
        return false;
    }
    ok = hash_fd_sha256(fd, out, &size);
    (void)close(fd);
    if (ok && size_out != NULL) {
        *size_out = size;
    }
    return ok;
}

static bool read_file_bounded(const char *path, bool no_follow, size_t max,
                              char **out, size_t *out_len) {
    int flags = O_RDONLY | (no_follow ? O_NOFOLLOW : 0);
    int fd = open(path, flags);
    struct stat sb;
    char *buf;
    size_t want;
    size_t off = 0;
    if (fd < 0) {
        return false;
    }
    if (fstat(fd, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 ||
        (uint64_t)sb.st_size > (uint64_t)max) {
        (void)close(fd);
        return false;
    }
    want = (size_t)sb.st_size;
    buf = (char *)xmalloc_or_fatal(want + 1u);
    while (off < want) {
        ssize_t n = read(fd, buf + off, want - off);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            free(buf);
            (void)close(fd);
            return false;
        }
        if (n == 0) {
            break;
        }
        off += (size_t)n;
    }
    if (close(fd) != 0 || off != want) {
        free(buf);
        return false;
    }
    buf[off] = '\0';
    *out = buf;
    if (out_len != NULL) {
        *out_len = off;
    }
    return true;
}

static bool cache_mkdir_p(const char *path) {
    size_t len = strlen(path);
    char *tmp;
    size_t i;
    struct stat sb;
    if (len == 0) {
        return false;
    }
    tmp = (char *)xmalloc_or_fatal(len + 1u);
    memcpy(tmp, path, len + 1u);
    while (len > 1u && tmp[len - 1u] == '/') {
        tmp[len - 1u] = '\0';
        len--;
    }
    for (i = 1u; i < len; i++) {
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
                free(tmp);
                return false;
            }
            tmp[i] = '/';
        }
    }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) {
        free(tmp);
        return false;
    }
    if (stat(tmp, &sb) != 0 || !S_ISDIR(sb.st_mode)) {
        free(tmp);
        return false;
    }
    free(tmp);
    return true;
}

static bool cache_write_atomic(const char *path, const void *data, size_t len,
                               mode_t mode) {
    size_t plen = strlen(path);
    char *tmp = (char *)xmalloc_or_fatal(plen + 48u);
    int fd = -1;
    unsigned attempt;
    bool ok;
    for (attempt = 0; attempt < 16u; attempt++) {
        snprintf(tmp, plen + 48u, "%s.tmp.%ld.%u", path, (long)getpid(),
                 attempt);
        fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, mode);
        if (fd >= 0) {
            break;
        }
        if (errno != EEXIST) {
            free(tmp);
            return false;
        }
    }
    if (fd < 0) {
        free(tmp);
        return false;
    }
    ok = io_write_all(fd, data, len);
    if (close(fd) != 0) {
        ok = false;
    }
    if (ok && rename(tmp, path) != 0) {
        ok = false;
    }
    if (!ok) {
        (void)unlink(tmp);
    }
    free(tmp);
    return ok;
}

static char *native_cache_file(const char *dir, const char *key,
                               const char *ext) {
    size_t n = strlen(dir) + strlen(key) + strlen(ext) + 2u;
    char *p = (char *)xmalloc_or_fatal(n);
    snprintf(p, n, "%s/%s%s", dir, key, ext);
    return p;
}

static char *native_cache_dir(const char *config) {
    const char *env_cache = getenv("LANG_CACHE");
    char *cfg;
    char *dir;
    if (env_cache != NULL && env_cache[0] != '\0') {
        return xstrdup(env_cache);
    }
    cfg = path_join("build", (config != NULL && config[0] != '\0')
                                ? config : "release");
    dir = path_join(cfg, "cache");
    free(cfg);
    return dir;
}

static void native_cache_invalidate(const char *cache_dir, const char *key) {
    char *obj;
    char *meta;
    if (cache_dir == NULL || key == NULL) {
        return;
    }
    obj = native_cache_file(cache_dir, key, ".o");
    meta = native_cache_file(cache_dir, key, ".meta");
    (void)unlink(obj);
    (void)unlink(meta);
    free(obj);
    free(meta);
}

static char *native_cache_lookup(const char *cache_dir, const char *key) {
    char *meta_path;
    char *obj_path;
    char *meta = NULL;
    char *obj_ret = NULL;
    size_t mlen = 0;
    char *line;
    char *save = NULL;
    char expect_hex[65];
    uint64_t want_size = 0;
    uint64_t got_size = 0;
    bool saw_schema = false;
    bool saw_key = false;
    bool saw_sha = false;
    bool saw_size = false;
    bool bad = false;
    uint8_t digest[32];
    char got_hex[65];
    if (cache_dir == NULL || key == NULL) {
        return NULL;
    }
    meta_path = native_cache_file(cache_dir, key, ".meta");
    obj_path = native_cache_file(cache_dir, key, ".o");
    if (!read_file_bounded(meta_path, true, NATIVE_CACHE_MAX_META, &meta,
                           &mlen)) {
        free(meta_path);
        free(obj_path);
        return NULL;
    }
    if (memchr(meta, '\0', mlen) != NULL) {
        bad = true;
    }
    memset(expect_hex, 0, sizeof(expect_hex));
    line = strtok_r(meta, "\n", &save);
    while (line != NULL && !bad) {
        if (strncmp(line, "schema=", 7) == 0) {
            if (saw_schema || strcmp(line + 7, "1") != 0) {
                bad = true;
            }
            saw_schema = true;
        } else if (strncmp(line, "key=", 4) == 0) {
            if (saw_key || strcmp(line + 4, key) != 0) {
                bad = true;
            }
            saw_key = true;
        } else if (strncmp(line, "sha256=", 7) == 0) {
            if (saw_sha || strlen(line + 7) != 64u) {
                bad = true;
            } else {
                memcpy(expect_hex, line + 7, 65u);
            }
            saw_sha = true;
        } else if (strncmp(line, "size=", 5) == 0) {
            char *end = NULL;
            unsigned long long sv;
            if (saw_size) {
                bad = true;
            } else {
                errno = 0;
                sv = strtoull(line + 5, &end, 10);
                if (errno != 0 || end == line + 5 || *end != '\0') {
                    bad = true;
                } else {
                    want_size = (uint64_t)sv;
                }
            }
            saw_size = true;
        } else {
            bad = true;
        }
        line = strtok_r(NULL, "\n", &save);
    }
    if (bad || !saw_schema || !saw_key || !saw_sha || !saw_size) {
        free(meta);
        free(meta_path);
        free(obj_path);
        native_cache_invalidate(cache_dir, key);
        return NULL;
    }
    free(meta);
    if (!hash_file_nofollow(obj_path, digest, &got_size)) {
        free(meta_path);
        free(obj_path);
        native_cache_invalidate(cache_dir, key);
        return NULL;
    }
    sha256_hex(digest, got_hex);
    if (strcmp(got_hex, expect_hex) != 0 || got_size != want_size) {
        free(meta_path);
        free(obj_path);
        native_cache_invalidate(cache_dir, key);
        return NULL;
    }
    free(meta_path);
    obj_ret = obj_path;
    return obj_ret;
}

static bool native_cache_store(const char *cache_dir, const char *key,
                               const char *obj_path) {
    char *obj_data = NULL;
    size_t obj_len = 0;
    char *obj_dest = NULL;
    char *meta_dest = NULL;
    char *meta = NULL;
    uint8_t digest[32];
    char hex[65];
    Sha256 sh;
    size_t mcap;
    bool ok = false;
    if (cache_dir == NULL || key == NULL || obj_path == NULL) {
        return false;
    }
    if (!read_file_bounded(obj_path, false, NATIVE_CACHE_MAX_OBJ, &obj_data,
                           &obj_len)) {
        return false;
    }
    sha256_init(&sh);
    sha256_update(&sh, obj_data, obj_len);
    sha256_final(&sh, digest);
    sha256_hex(digest, hex);
    if (!cache_mkdir_p(cache_dir)) {
        free(obj_data);
        return false;
    }
    obj_dest = native_cache_file(cache_dir, key, ".o");
    meta_dest = native_cache_file(cache_dir, key, ".meta");
    if (!cache_write_atomic(obj_dest, obj_data, obj_len, 0644)) {
        goto done;
    }
    mcap = strlen(key) + strlen(hex) + 160u;
    meta = (char *)xmalloc_or_fatal(mcap);
    snprintf(meta, mcap, "schema=1\nkey=%s\nsha256=%s\nsize=%llu\n", key, hex,
             (unsigned long long)obj_len);
    if (!cache_write_atomic(meta_dest, meta, strlen(meta), 0644)) {
        (void)unlink(obj_dest);
        goto done;
    }
    ok = true;
done:
    free(meta);
    free(obj_dest);
    free(meta_dest);
    free(obj_data);
    return ok;
}

static uint32_t cache_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}

static uint64_t cache_le64(const uint8_t *p) {
    return (uint64_t)cache_le32(p) | ((uint64_t)cache_le32(p + 4) << 32u);
}

/* Read the ELF64 GNU build-id note from /proc/self/exe. The linker-derived
 * build id changes whenever the linked compiler content changes, giving a
 * cheap content identity without hashing the whole binary every build. */
static bool self_build_id(uint8_t id_out[64], size_t *id_len) {
    int fd = open("/proc/self/exe", O_RDONLY);
    uint8_t eh[64];
    uint64_t phoff;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t i;
    bool found = false;
    if (fd < 0) {
        return false;
    }
    if (pread(fd, eh, sizeof(eh), 0) != (ssize_t)sizeof(eh) ||
        eh[0] != 0x7f || eh[1] != 'E' || eh[2] != 'L' || eh[3] != 'F' ||
        eh[4] != 2u || eh[5] != 1u) {
        (void)close(fd);
        return false;
    }
    phoff = cache_le64(eh + 32);
    phentsize = (uint16_t)((uint16_t)eh[54] | ((uint16_t)eh[55] << 8u));
    phnum = (uint16_t)((uint16_t)eh[56] | ((uint16_t)eh[57] << 8u));
    if (phentsize < 56u || phnum == 0 || phnum > 1024u) {
        (void)close(fd);
        return false;
    }
    for (i = 0; i < phnum && !found; i++) {
        uint8_t ph[56];
        uint64_t p_offset;
        uint64_t p_filesz;
        uint8_t *note = NULL;
        size_t noff = 0;
        size_t nsize;
        uint64_t ph_at = phoff + (uint64_t)i * (uint64_t)phentsize;
        if (pread(fd, ph, sizeof(ph), (off_t)ph_at) != (ssize_t)sizeof(ph)) {
            break;
        }
        if (cache_le32(ph) != 4u) {
            continue;
        }
        p_offset = cache_le64(ph + 8);
        p_filesz = cache_le64(ph + 32);
        if (p_filesz == 0 || p_filesz > 1024u * 1024u) {
            continue;
        }
        nsize = (size_t)p_filesz;
        note = (uint8_t *)malloc(nsize);
        if (note == NULL) {
            continue;
        }
        if (pread(fd, note, nsize, (off_t)p_offset) != (ssize_t)nsize) {
            free(note);
            continue;
        }
        while (noff + 12u <= nsize) {
            uint32_t namesz = cache_le32(note + noff);
            uint32_t descsz = cache_le32(note + noff + 4u);
            uint32_t ntype = cache_le32(note + noff + 8u);
            size_t name_pad;
            size_t desc_pad;
            noff += 12u;
            if ((uint64_t)namesz + 3u > (uint64_t)nsize ||
                (uint64_t)descsz + 3u > (uint64_t)nsize) {
                break;
            }
            name_pad = ((size_t)namesz + 3u) & ~(size_t)3u;
            desc_pad = ((size_t)descsz + 3u) & ~(size_t)3u;
            if (name_pad > nsize - noff ||
                desc_pad > nsize - noff - name_pad) {
                break;
            }
            if (ntype == 3u && namesz == 4u && descsz > 0 && descsz <= 64u &&
                memcmp(note + noff, "GNU", 4u) == 0) {
                memcpy(id_out, note + noff + name_pad, (size_t)descsz);
                *id_len = (size_t)descsz;
                found = true;
                break;
            }
            noff += name_pad + desc_pad;
        }
        free(note);
    }
    (void)close(fd);
    return found;
}

typedef struct CcVersionCacheEntry {
    bool valid;
    char *cc_path;
    dev_t dev;
    ino_t ino;
    off_t size;
    time_t mtime_sec;
    int rc;
    char *out;
    size_t out_len;
    char *err;
    size_t err_len;
} CcVersionCacheEntry;

enum { CC_VER_CACHE_SLOTS = 8 };
static CcVersionCacheEntry g_cc_ver_cache[CC_VER_CACHE_SLOTS];
static size_t g_cc_ver_cache_next = 0u;

static bool cc_resolve_path(const char *cc_path, char out[PATH_MAX]) {
    const char *path_env;
    const char *p;
    if (cc_path == NULL || cc_path[0] == '\0') {
        return false;
    }
    if (strchr(cc_path, '/') != NULL) {
        size_t n = strlen(cc_path);
        if (n >= PATH_MAX) {
            return false;
        }
        memcpy(out, cc_path, n + 1u);
        return true;
    }
    path_env = getenv("PATH");
    if (path_env == NULL || path_env[0] == '\0') {
        return false;
    }
    p = path_env;
    for (;;) {
        const char *colon = strchr(p, ':');
        size_t dlen = colon != NULL ? (size_t)(colon - p) : strlen(p);
        size_t flen = strlen(cc_path);
        size_t need = (dlen == 0u ? 1u : dlen) + 1u + flen + 1u;
        if (need <= PATH_MAX) {
            size_t pos = 0u;
            if (dlen == 0u) {
                out[pos++] = '.';
            } else {
                memcpy(out, p, dlen);
                pos = dlen;
            }
            if (pos > 0u && out[pos - 1u] != '/') {
                out[pos++] = '/';
            }
            memcpy(out + pos, cc_path, flen);
            out[pos + flen] = '\0';
            if (access(out, X_OK) == 0) {
                return true;
            }
        }
        if (colon == NULL) {
            break;
        }
        p = colon + 1;
    }
    return false;
}

static char *dup_bytes_opt(const char *src, size_t len) {
    char *copy;
    if (src == NULL && len == 0u) {
        return NULL;
    }
    copy = (char *)xmalloc_or_fatal(len + 1u);
    if (len > 0u && src != NULL) {
        memcpy(copy, src, len);
    }
    copy[len] = '\0';
    return copy;
}

static int cc_version_cached(char *cc_path, char **out, size_t *out_len,
                             char **err, size_t *err_len) {
    char resolved[PATH_MAX];
    struct stat st;
    bool have_stat = false;
    char ver_flag[] = "--version";
    char *cc_argv[3];
    size_t i;
    int rc;

    *out = NULL;
    *err = NULL;
    *out_len = 0u;
    *err_len = 0u;
    if (cc_resolve_path(cc_path, resolved) && stat(resolved, &st) == 0) {
        have_stat = true;
        for (i = 0u; i < (size_t)CC_VER_CACHE_SLOTS; i++) {
            CcVersionCacheEntry *e = &g_cc_ver_cache[i];
            if (e->valid && strcmp(e->cc_path, cc_path) == 0 &&
                e->dev == st.st_dev && e->ino == st.st_ino &&
                e->size == st.st_size && e->mtime_sec == st.st_mtime) {
                *out = dup_bytes_opt(e->out, e->out_len);
                *out_len = e->out_len;
                *err = dup_bytes_opt(e->err, e->err_len);
                *err_len = e->err_len;
                return e->rc;
            }
        }
    }
    cc_argv[0] = cc_path;
    cc_argv[1] = ver_flag;
    cc_argv[2] = NULL;
    rc = run_process_capture(cc_argv, out, out_len, err, err_len);
    if (have_stat && rc >= 0) {
        size_t slot = g_cc_ver_cache_next % (size_t)CC_VER_CACHE_SLOTS;
        CcVersionCacheEntry *e;
        for (i = 0u; i < (size_t)CC_VER_CACHE_SLOTS; i++) {
            if (g_cc_ver_cache[i].valid &&
                strcmp(g_cc_ver_cache[i].cc_path, cc_path) == 0) {
                slot = i;
                break;
            }
        }
        e = &g_cc_ver_cache[slot];
        free(e->cc_path);
        free(e->out);
        free(e->err);
        e->valid = true;
        e->cc_path = xstrdup(cc_path);
        e->dev = st.st_dev;
        e->ino = st.st_ino;
        e->size = st.st_size;
        e->mtime_sec = st.st_mtime;
        e->rc = rc;
        e->out = dup_bytes_opt(*out, *out_len);
        e->out_len = *out_len;
        e->err = dup_bytes_opt(*err, *err_len);
        e->err_len = *err_len;
        if (slot == g_cc_ver_cache_next % (size_t)CC_VER_CACHE_SLOTS) {
            g_cc_ver_cache_next++;
        }
    }
    return rc;
}

static void pkg_fill_cache_identity(PkgOptions *po) {
    uint8_t digest[32];
    uint8_t build_id[64];
    size_t build_id_len = 0;
    char hex[65];
    char *selfd;
    char *inc_dir = NULL;
    char *rt_lib = NULL;
    char *rt_src = NULL;
    char *rt_h = NULL;
    const char *cc_env;
    char *cc_arg = NULL;
    char *cc_out = NULL;
    char *cc_err = NULL;
    size_t cc_out_len = 0;
    size_t cc_err_len = 0;
    Sha256 sh;
    if (po == NULL) {
        return;
    }
    po->compiler_identity[0] = '\0';
    po->cc_identity[0] = '\0';
    po->rt_header_identity[0] = '\0';
    po->pgo_identity[0] = '\0';
    sha256_init(&sh);
    if (self_build_id(build_id, &build_id_len)) {
        sha256_update(&sh, build_id, build_id_len);
    } else if (hash_file_path("/proc/self/exe", digest)) {
        sha256_update(&sh, digest, sizeof(digest));
    } else {
        sha256_update(&sh, AEGIR_VERSION, strlen(AEGIR_VERSION));
    }
    sha256_final(&sh, digest);
    sha256_hex(digest, hex);
    memcpy(po->compiler_identity, hex, 65u);

    if (po->backend != NULL && strcmp(po->backend, "native") == 0) {
        sha256_init(&sh);
        hash_field_str(&sh, "aegir-native-backend-v1");
        sha256_final(&sh, digest);
        sha256_hex(digest, hex);
        memcpy(po->cc_identity, hex, 65u);
        cc_arg = NULL;
    } else {
        cc_arg = cc_program_for_backend(po->backend);
        cc_env = cc_arg;
        (void)cc_version_cached(cc_arg, &cc_out, &cc_out_len,
                                &cc_err, &cc_err_len);
        sha256_init(&sh);
        hash_field_str(&sh, cc_env);
        hash_field_bytes(&sh, cc_out != NULL ? cc_out : "", cc_out_len);
        hash_field_bytes(&sh, cc_err != NULL ? cc_err : "", cc_err_len);
        sha256_final(&sh, digest);
        sha256_hex(digest, hex);
        memcpy(po->cc_identity, hex, 65u);
    }
    if (po->pgo_use != NULL && po->pgo_use[0] != '\0') {
        char *prof = path_join(po->pgo_use, "gen.gcda");
        if (hash_file_path(prof, digest)) {
            sha256_hex(digest, hex);
            memcpy(po->pgo_identity, hex, 65u);
        }
        free(prof);
    }
    free(cc_arg);
    free(cc_out);
    free(cc_err);

    selfd = self_dir();
    if (selfd != NULL &&
        locate_runtime(selfd, &inc_dir, &rt_lib, &rt_src) &&
        inc_dir != NULL) {
        rt_h = path_join(inc_dir, "rt.h");
        if (hash_file_path(rt_h, digest)) {
            sha256_hex(digest, hex);
            memcpy(po->rt_header_identity, hex, 65u);
        }
    }
    free(rt_h);
    free(inc_dir);
    free(rt_lib);
    free(rt_src);
    free(selfd);
}

/* Key for an object built from mod, or with a NULL mod the part of the key all
 * objects of one build share. */
static bool native_cache_key_build(const BcModule *mod, const BuildOptions *bo,
                                   const char *include_dir, char key_hex[65]) {
    Sha256 sh;
    uint8_t digest[32];
    uint8_t exe_digest[32];
    uint8_t build_id[64];
    size_t build_id_len = 0;
    bool have_build_id = false;
    uint8_t rt_digest[32];
    BcBuffer ir;
    char *cc_inc = NULL;
    char *rt_h = NULL;
    const char *cc_env;
    char *cc_arg = NULL;
    char *cc_out = NULL;
    char *cc_err = NULL;
    uint8_t pgo_digest[32];
    bool have_pgo_digest = false;
    char *pgo_prof = NULL;
    size_t cc_out_len = 0;
    size_t cc_err_len = 0;
    int cc_rc;
    unsigned opt;
    bool ok = false;

    memset(&ir, 0, sizeof(ir));
    if (bo == NULL || include_dir == NULL) {
        return false;
    }
    have_build_id = self_build_id(build_id, &build_id_len);
    if (!have_build_id && !hash_file_path("/proc/self/exe", exe_digest)) {
        return false;
    }
    if (mod != NULL && !bc_encode(mod, &ir, NULL)) {
        return false;
    }
    rt_h = path_join(include_dir, "rt.h");
    if (!hash_file_path(rt_h, rt_digest)) {
        goto done;
    }
    cc_inc = cc_include_dir_arg(include_dir);
    if (strcmp(backend_name_of(bo), "native") == 0) {
        cc_arg = xstrdup("aegir-native-backend-v1");
        cc_env = cc_arg;
        cc_rc = 0;
    } else {
        cc_arg = cc_program_for_backend(backend_name_of(bo));
        cc_env = cc_arg;
        cc_rc = cc_version_cached(cc_arg, &cc_out, &cc_out_len, &cc_err,
                                  &cc_err_len);
    }
    if (bo->pgo_use != NULL && bo->pgo_use[0] != '\0') {
        pgo_prof = path_join(bo->pgo_use, "gen.gcda");
        have_pgo_digest = hash_file_path(pgo_prof, pgo_digest);
    }
    opt = bo->opt_level < 0 ? 0u : (unsigned)bo->opt_level;
    sha256_init(&sh);
    hash_field_str(&sh, NATIVE_CACHE_SCHEMA);
    hash_field_str(&sh, "compiler_version");
    hash_field_str(&sh, AEGIR_VERSION);
    hash_field_u32(&sh, (uint32_t)BC_VERSION);
    hash_field_u32(&sh, (uint32_t)AEGIR_RT_ABI_VERSION);
    hash_field_str(&sh, driver_target_name());
    hash_field_str(&sh, "config");
    hash_field_str(&sh, (bo->config != NULL && bo->config[0] != '\0')
                            ? bo->config : "release");
    hash_field_u32(&sh, (uint32_t)opt);
    hash_field_u32(&sh, bo->check_elision ? 1u : 0u);
    hash_field_u32(&sh, bo->trap_frames ? 1u : 0u);
    hash_field_str(&sh, "backend");
    hash_field_str(&sh, backend_name_of(bo));
    hash_field_u32(&sh, bo->lto ? 1u : 0u);
    hash_field_str(&sh, "pgo_generate");
    hash_field_str(&sh, bo->pgo_generate != NULL ? bo->pgo_generate : "");
    hash_field_str(&sh, "pgo_use");
    hash_field_str(&sh, bo->pgo_use != NULL ? bo->pgo_use : "");
    if (have_pgo_digest) {
        hash_field_str(&sh, "pgo_profile_sha256");
        hash_field_bytes(&sh, pgo_digest, sizeof(pgo_digest));
    }
    hash_field_str(&sh, "source_path");
    hash_field_str(&sh, bo->input != NULL ? bo->input : "");
    if (have_build_id) {
        hash_field_str(&sh, "compiler_exe_build_id");
        hash_field_bytes(&sh, build_id, build_id_len);
    } else {
        hash_field_str(&sh, "compiler_exe_sha256");
        hash_field_bytes(&sh, exe_digest, sizeof(exe_digest));
    }
    hash_field_str(&sh, "cc");
    hash_field_str(&sh, cc_env);
    hash_field_u32(&sh, (uint32_t)cc_rc);
    hash_field_bytes(&sh, cc_out != NULL ? (const void *)cc_out : "",
                     cc_out_len);
    hash_field_bytes(&sh, cc_err != NULL ? (const void *)cc_err : "",
                     cc_err_len);
    hash_field_str(&sh, "cc_flags");
    hash_field_str(&sh, "-std=c11");
    hash_field_str(&sh, cc_opt_flag(bo->opt_level));
    if (bo->opt_level >= 2) {
        hash_field_str(&sh, CC_LOOP_ALIGN_FLAG);
    }
    hash_field_str(&sh, "-Wall");
    hash_field_str(&sh, "-Wextra");
    hash_field_str(&sh, "-Werror");
    hash_field_str(&sh, "-Wno-infinite-recursion");
    hash_field_str(&sh, "-D_POSIX_C_SOURCE=200809L");
    if (bo->lto ||
        (bo->pgo_generate != NULL && bo->pgo_generate[0] != '\0') ||
        (bo->pgo_use != NULL && bo->pgo_use[0] != '\0')) {
        hash_field_str(&sh, "-g0");
    } else {
        hash_field_str(&sh, cc_debug_flag(bo));
    }
    hash_field_str(&sh, "-ffile-prefix-map=<tmpdir>=aegir-build");
#ifdef AEGIR_CONFIG_ASAN
    hash_field_str(&sh, "-fsanitize=address,undefined");
    hash_field_str(&sh, "-fno-sanitize-recover=all");
    hash_field_str(&sh, "-fno-omit-frame-pointer");
#endif
#ifdef AEGIR_CONFIG_TSAN
    hash_field_str(&sh, "-fsanitize=thread");
#endif
    if (bo->lto) {
        hash_field_str(&sh, "-flto");
    }
    if (bo->pgo_generate != NULL && bo->pgo_generate[0] != '\0') {
        hash_field_str(&sh, "-fprofile-generate=<dir>");
        hash_field_str(&sh, "-fprofile-prefix-path=<tmpdir>");
    }
    if (bo->pgo_use != NULL && bo->pgo_use[0] != '\0') {
        hash_field_str(&sh, "-fprofile-use=<dir>");
        hash_field_str(&sh, "-fprofile-prefix-path=<tmpdir>");
        hash_field_str(&sh, "-fprofile-correction");
    }
    hash_field_str(&sh, "include_dir");
    hash_field_str(&sh, cc_inc != NULL ? cc_inc : include_dir);
    hash_field_str(&sh, "rt_h_sha256");
    hash_field_bytes(&sh, rt_digest, sizeof(rt_digest));
    hash_field_str(&sh, "ir_bytes");
    hash_field_bytes(&sh, ir.data != NULL ? (const void *)ir.data : "", ir.len);
    sha256_final(&sh, digest);
    sha256_hex(digest, key_hex);
    ok = true;
done:
    free(cc_arg);
    free(cc_out);
    free(cc_err);
    free(cc_inc);
    free(rt_h);
    free(pgo_prof);
    bc_buffer_free(&ir);
    return ok;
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

/* Division of a program into parts compiled as separate units. */
typedef struct SplitPlan {
    size_t nunits;
    bool **defs; /* [nunits] arrays of mod->nfuncs ownership bits */
    bool *shared; /* functions used outside their part; NULL when unknown */
    size_t entry_unit;
} SplitPlan;

static void split_plan_free(SplitPlan *p) {
    size_t i;
    if (p == NULL) {
        return;
    }
    for (i = 0; p->defs != NULL && i < p->nunits; i++) {
        free(p->defs[i]);
    }
    free(p->defs);
    free(p->shared);
    memset(p, 0, sizeof(*p));
}

/* Partition a whole-program module into per-module compilation units for
 * package LTO. Every defined function is assigned to the source module that
 * declares it (with generic origin / entry fallbacks); entry, init, and fini
 * functions stay in the entry unit. Returns nunits=0 when no split is useful. */
static bool build_lto_split_plan(const BcModule *mod, const CompileResult *c,
                                 SplitPlan *out, const char **err) {
    const SourceMap *map;
    int32_t *func_mod = NULL;
    int32_t *unit_for_mod = NULL;
    bool *used = NULL;
    size_t nmods;
    size_t entry_mod;
    uint32_t i;
    size_t m;
    size_t u;
    memset(out, 0, sizeof(*out));
    if (mod == NULL || c == NULL || c->prog == NULL || c->map.nmods == 0 ||
        mod->nfuncs == 0) {
        return true;
    }
    map = &c->map;
    nmods = map->nmods;
    entry_mod = 0;
    for (m = 0; m < nmods; m++) {
        if (map->mods[m].src == &c->src) {
            entry_mod = m;
            break;
        }
    }
    func_mod = (int32_t *)malloc((size_t)mod->nfuncs * sizeof(int32_t));
    unit_for_mod = (int32_t *)malloc(nmods * sizeof(int32_t));
    used = (bool *)calloc(nmods, sizeof(bool));
    if (func_mod == NULL || unit_for_mod == NULL || used == NULL) {
        free(func_mod);
        free(unit_for_mod);
        free(used);
        *err = "out of memory planning LTO units";
        return false;
    }
    for (m = 0; m < nmods; m++) {
        unit_for_mod[m] = -1;
    }
    used[entry_mod] = true;
    for (i = 0; i < mod->nfuncs; i++) {
        int32_t chosen = (int32_t)entry_mod;
        const FunctionDecl *fd = NULL;
        if ((mod->funcs[i].flags & BC_FUNC_EXTERN) != 0) {
            func_mod[i] = -1;
            continue;
        }
        if (i < c->prog->nfuncs) {
            fd = c->prog->funcs[i];
        }
        if (fd != NULL) {
            if (!(fd->is_init || fd->is_fini) && i != mod->main_index) {
                size_t line = 0;
                size_t col = 0;
                const SourceModule *sm = NULL;
                if (source_map_lookup(map, fd->name_offset, &line, &col,
                                      &sm) &&
                    sm != NULL && sm >= map->mods &&
                    (size_t)(sm - map->mods) < nmods) {
                    chosen = (int32_t)(sm - map->mods);
                } else if (fd->origin != NULL &&
                           source_map_lookup(map, fd->origin->name_offset,
                                             &line, &col, &sm) &&
                           sm != NULL && sm >= map->mods &&
                           (size_t)(sm - map->mods) < nmods) {
                    chosen = (int32_t)(sm - map->mods);
                }
            }
        }
        func_mod[i] = chosen;
        used[chosen] = true;
    }
    {
        size_t count = 0;
        for (m = 0; m < nmods; m++) {
            if (used[m]) {
                unit_for_mod[m] = (int32_t)count++;
            }
        }
        if (count <= 1) {
            free(func_mod);
            free(unit_for_mod);
            free(used);
            return true;
        }
        out->nunits = count;
        out->defs = (bool **)calloc(count, sizeof(bool *));
        if (out->defs == NULL) {
            free(func_mod);
            free(unit_for_mod);
            free(used);
            *err = "out of memory planning LTO units";
            return false;
        }
        for (u = 0; u < count; u++) {
            out->defs[u] = (bool *)calloc(mod->nfuncs, sizeof(bool));
            if (out->defs[u] == NULL) {
                free(func_mod);
                free(unit_for_mod);
                free(used);
                split_plan_free(out);
                *err = "out of memory planning LTO units";
                return false;
            }
        }
        for (i = 0; i < mod->nfuncs; i++) {
            if (func_mod[i] >= 0) {
                int32_t uu = unit_for_mod[func_mod[i]];
                if (uu >= 0) {
                    out->defs[uu][i] = true;
                }
            }
        }
        out->entry_unit = (size_t)unit_for_mod[entry_mod];
    }
    free(func_mod);
    free(unit_for_mod);
    free(used);
    return true;
}

/* Optimized C is compiled in parts of about this many bytecode instructions.
 * A program below twice this size stays one unit. The division depends only on
 * the program, so output is the same for every -j. */
#define C_UNIT_CODE 12000u
#define C_UNIT_CODE_O0 40000u
#define C_UNIT_MAX 64u

/* AEGIR_C_UNIT_CODE overrides the part size, so tests can split any program. */
static size_t c_unit_code(int opt_level) {
    const char *env = getenv("AEGIR_C_UNIT_CODE");
    int size = 0;
    if (env != NULL && parse_positive_int(env, &size)) {
        return (size_t)size;
    }
    return opt_level > 0 ? C_UNIT_CODE : C_UNIT_CODE_O0;
}

/* The function an instruction refers to, or UINT32_MAX. */
static uint32_t instr_function(const BcInstr *ins) {
    switch ((BcOp)ins->op) {
    case BC_CALL:
    case BC_PUSH_FN:
    case BC_SPAWN:
    case BC_MAKE_CLOSURE:
        return ins->operand;
    default:
        return UINT32_MAX;
    }
}

/* Mark every function the finished program can run. Inlining leaves many
 * originals behind that nothing calls any more. */
static bool mark_live_functions(const BcModule *mod, bool *live) {
    uint32_t *stack = (uint32_t *)malloc(((size_t)mod->nfuncs + 1u) *
                                         sizeof(uint32_t));
    size_t depth = 0;
    uint32_t i;
    if (stack == NULL) {
        return false;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if (i == mod->main_index || i == mod->init_index ||
            i == mod->fini_index ||
            (mod->funcs[i].flags & BC_FUNC_EXPORT) != 0) {
            live[i] = true;
            stack[depth++] = i;
        }
    }
    while (depth > 0) {
        const BcFunction *fn = &mod->funcs[stack[--depth]];
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            uint32_t callee = instr_function(&fn->code[pc]);
            if (callee < mod->nfuncs && !live[callee]) {
                live[callee] = true;
                stack[depth++] = callee;
            }
        }
    }
    free(stack);
    return true;
}

/* Fill in the plan's tables from the part each live function belongs to. */
static bool split_plan_assign(const BcModule *mod, const uint32_t *owner,
                              const bool *live, SplitPlan *out) {
    size_t unit;
    uint32_t i;
    out->shared = (bool *)calloc(mod->nfuncs, sizeof(bool));
    out->defs = (bool **)calloc(out->nunits, sizeof(bool *));
    if (out->shared == NULL || out->defs == NULL) {
        return false;
    }
    for (unit = 0; unit < out->nunits; unit++) {
        out->defs[unit] = (bool *)calloc(mod->nfuncs, sizeof(bool));
        if (out->defs[unit] == NULL) {
            return false;
        }
    }
    out->entry_unit = owner[mod->main_index];
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        uint32_t pc;
        if (!live[i] || (fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        out->defs[owner[i]][i] = true;
        if ((i == mod->init_index || i == mod->fini_index) &&
            owner[i] != out->entry_unit) {
            out->shared[i] = true;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            uint32_t callee = instr_function(&fn->code[pc]);
            if (callee < mod->nfuncs && owner[callee] != owner[i]) {
                out->shared[callee] = true;
            }
        }
    }
    return true;
}

/* Divide a large program into runs of neighbouring functions. A part ends at
 * the end of a source module once it is half full, and otherwise only at every
 * eighth function, so that a small edit rarely moves the later boundaries. */
static bool build_size_split_plan(const BcModule *mod, const CompileResult *c,
                                  int opt_level, SplitPlan *out,
                                  const char **err) {
    size_t limit = c_unit_code(opt_level);
    size_t total = 0;
    size_t filled = 0;
    uint32_t unit = 0;
    uint32_t *owner;
    bool *live;
    const SourceModule *last = NULL;
    uint32_t i;
    bool ok = false;
    memset(out, 0, sizeof(*out));
    for (i = 0; i < mod->nfuncs; i++) {
        total += mod->funcs[i].code_len;
    }
    if (total < 2u * limit) {
        return true;
    }
    owner = (uint32_t *)calloc(mod->nfuncs, sizeof(uint32_t));
    live = (bool *)calloc(mod->nfuncs, sizeof(bool));
    if (owner == NULL || live == NULL || !mark_live_functions(mod, live)) {
        goto done;
    }
    total = 0;
    for (i = 0; i < mod->nfuncs; i++) {
        total += live[i] ? mod->funcs[i].code_len : 0u;
    }
    if (total < 2u * limit) {
        ok = true;
        goto done;
    }
    if (total / limit >= C_UNIT_MAX / 2u) {
        limit = total / (C_UNIT_MAX / 2u) + 1u;
    }
    for (i = 0; i < mod->nfuncs; i++) {
        const FunctionDecl *fd =
            c->prog != NULL && i < c->prog->nfuncs ? c->prog->funcs[i] : NULL;
        const SourceModule *sm = last;
        size_t line = 0;
        size_t col = 0;
        if (!live[i]) {
            continue;
        }
        if (fd != NULL && !source_map_lookup(&c->map, fd->name_offset, &line,
                                             &col, &sm)) {
            sm = last;
        }
        if ((filled >= limit / 2u && sm != last) ||
            (filled >= limit && i % 8u == 0) || filled >= 2u * limit) {
            unit++;
            filled = 0;
        }
        last = sm;
        filled += mod->funcs[i].code_len;
        owner[i] = unit;
    }
    out->nunits = (size_t)unit + 1u;
    ok = out->nunits < 2u || split_plan_assign(mod, owner, live, out);
    if (out->nunits < 2u) {
        out->nunits = 0;
    }
done:
    if (!ok) {
        *err = "out of memory planning units";
    }
    free(owner);
    free(live);
    return ok;
}

typedef struct UnitBuild {
    const BcModule *mod;
    const BuildOptions *bo;
    const SplitPlan *plan;
    const char *inc_dir;
    const char *tmpdir;
    char **src; /* paths of the generated units and their objects */
    char **obj;
    const char *cache_dir; /* NULL when objects are not cached */
    const char *cache_base;
    bool lto;
} UnitBuild;

enum { UNIT_REPORTED = 3 };

/* Emit and compile one part. Returns the compiler's status, or UNIT_REPORTED
 * after printing an error. */
static int build_unit(const UnitBuild *u, size_t ui) {
    const BuildOptions *bo = u->bo;
    bool llvm = strcmp(backend_name_of(bo), "llvm") == 0;
    bool entry = ui == u->plan->entry_unit;
    char *text = NULL;
    size_t len = 0;
    const char *err = NULL;
    char key[65] = {0};
    bool ok;
    int rc;
    if (llvm) {
        EmitLlvmOptions lo;
        memset(&lo, 0, sizeof(lo));
        lo.trap_frames = bo->trap_frames;
        lo.source_path = bo->input;
        lo.emit_defs = u->plan->defs[ui];
        lo.emit_main = entry;
        lo.define_globals = entry;
        ok = emit_llvm_module(u->mod, &lo, &text, &len, &err);
    } else {
        EmitCOptions eo;
        memset(&eo, 0, sizeof(eo));
        eo.trap_frames = bo->trap_frames;
        eo.source_path = bo->input;
        eo.emit_defs = u->plan->defs[ui];
        eo.shared = u->plan->shared;
        eo.emit_main = entry;
        eo.define_globals = entry;
        eo.copy_small = !u->lto && bo->opt_level > 0;
        ok = emit_c_module(u->mod, &eo, &text, &len, &err);
    }
    if (!ok) {
        internal_error_report(err != NULL ? err
                                          : llvm ? "LLVM IR emission failed"
                                                 : "C emission failed");
        return UNIT_REPORTED;
    }
    if (u->cache_dir != NULL) {
        Sha256 sh;
        uint8_t digest[32];
        char *hit;
        sha256_init(&sh);
        hash_field_str(&sh, "aegir-unit-object-v1");
        hash_field_str(&sh, u->cache_base);
        hash_field_u32(&sh, (uint32_t)ui);
        hash_field_bytes(&sh, text, len);
        sha256_final(&sh, digest);
        sha256_hex(digest, key);
        hit = native_cache_lookup(u->cache_dir, key);
        ok = hit != NULL && copy_binary_atomic(hit, u->obj[ui]);
        free(hit);
        if (ok) {
            free(text);
            return 0;
        }
    }
    ok = llvm ? write_file(u->src[ui], text, len)
              : write_generated_c_file(u->src[ui], text, len);
    free(text);
    if (!ok) {
        err_str(llvm ? "aegir: error: cannot write generated LLVM IR\n"
                     : "aegir: error: cannot write generated C\n");
        return UNIT_REPORTED;
    }
    rc = llvm ? invoke_llvm_compile_ir(u->src[ui], u->obj[ui], bo, u->tmpdir)
              : invoke_cc_compile(u->src[ui], u->obj[ui], bo, u->inc_dir,
                                  u->tmpdir);
    if (rc == 0 && u->cache_dir != NULL) {
        (void)native_cache_store(u->cache_dir, key, u->obj[ui]);
    }
    return rc < 0 || rc > 255 ? 1 : rc;
}

/* Without -j, parts are compiled on every processor, up to a limit that keeps
 * the memory use of the C compilers moderate. */
static size_t unit_jobs(const BuildOptions *bo) {
    long cpus;
    if (bo->jobs > 0) {
        return (size_t)bo->jobs;
    }
    cpus = sysconf(_SC_NPROCESSORS_ONLN);
    return cpus < 1 ? 1u : cpus > 8 ? 8u : (size_t)cpus;
}

/* Build every part, several at a time. Returns the status of the first part
 * that failed. */
static int build_units(const UnitBuild *u) {
    size_t nunits = u->plan->nunits;
    size_t max_jobs = unit_jobs(u->bo);
    pid_t *pids;
    size_t next = 0;
    size_t active = 0;
    size_t failed = nunits;
    int fail_rc = 0;
    if (max_jobs <= 1u) {
        for (next = 0; next < nunits && fail_rc == 0; next++) {
            fail_rc = build_unit(u, next);
        }
        return fail_rc;
    }
    pids = (pid_t *)calloc(nunits, sizeof(pid_t));
    if (pids == NULL) {
        err_str("aegir: error: out of memory compiling units\n");
        return UNIT_REPORTED;
    }
    (void)fflush(NULL);
    while ((next < nunits && fail_rc == 0) || active > 0) {
        int status = 0;
        pid_t pid;
        size_t k;
        while (active < max_jobs && next < nunits && fail_rc == 0) {
            pid = fork();
            if (pid < 0) {
                if (active > 0) {
                    break; /* retry once a running part has finished */
                }
                fail_rc = 1;
                break;
            }
            if (pid == 0) {
                _exit(build_unit(u, next));
            }
            pids[next++] = pid;
            active++;
        }
        if (active == 0) {
            break;
        }
        pid = waitpid(-1, &status, 0);
        if (pid < 0) {
            if (errno == EINTR) {
                continue;
            }
            fail_rc = 1;
            break;
        }
        for (k = 0; k < next; k++) {
            if (pids[k] == pid) {
                int rc = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
                pids[k] = 0;
                active--;
                if (rc != 0 && k < failed) {
                    failed = k;
                    fail_rc = rc;
                }
                break;
            }
        }
    }
    free(pids);
    return fail_rc;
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
    char *gen_ll = NULL;
    char *out_path = NULL;
    char *selfd = NULL;
    char *inc_dir = NULL;
    char *rt_lib = NULL;
    char *rt_src = NULL;
    char *out_tmp = NULL;
    char *cache_dir = NULL;
    char *cache_obj = NULL;
    uint8_t *native_obj = NULL;
    size_t native_obj_len = 0;
    char cache_key[65] = {0};
    bool cache_hit = false;
    bool is_native;
    int result = 1;
    SplitPlan split_plan;
    bool have_split = false;
    size_t split_nunits = 0;
    char **unit_src = NULL;
    char **unit_obj = NULL;
    size_t ui;

    memset(&decoded, 0, sizeof(decoded));
    memset(&split_plan, 0, sizeof(split_plan));
    bc_module_init(&decoded);
    if (bo->pkg != NULL && !bo->no_cache && bo->emit == NULL &&
        bo->nlinks == 0 && bo->pkg->cache_key != NULL &&
        pkg_root_artifact_valid(bo->pkg)) {
        char *cached = pkg_cache_try_load(bo->pkg);
        if (cached != NULL) {
            if (run_after) {
                char *child_argv[260];
                size_t ci = 0;
                size_t pi;
                child_argv[ci++] = cached;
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
                    err_str("aegir: error: cannot create output directory\n");
                    return 1;
                }
                ok = copy_binary_atomic(cached, dest);
                free(dest);
                free(cached);
                if (!ok) {
                    err_str("aegir: error: cannot install cached binary\n");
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
    /* Above -O0 the optimizer verifies the module it gets and the module it
     * leaves behind, with nothing in between. */
    t0 = timing_now_ms();
    if (bo->opt_level <= 0 && !bc_verify(mod, &err)) {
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
    if (bo->pkg != NULL && bo->pkg->active && bo->emit == NULL &&
        bo->pkg->artifact_key != NULL) {
        if (!pkg_record_root_artifact(bo->pkg, &c, mod) && bo->verbose) {
            err_str("aegir: warning: failed to record package IR artifact\n");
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
    if (bo->emit != NULL && strcmp(bo->emit, "proof-lean") == 0) {
        ProofCertificateOptions pco;
        memset(&pco, 0, sizeof(pco));
        pco.compiler_version = AEGIR_VERSION;
        pco.opt_level = bo->opt_level;
        pco.check_elision = bo->check_elision;
        if (!bc_format_proof_lean(mod, &pco, &c_text, &c_len, &err)) {
            timing_add(st, STAGE_EMIT, t0);
            internal_error_report(err != NULL ? err
                                              : "Lean proof export failed");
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
    if (bo->check_proof != NULL) {
        ProofCertificateOptions pco;
        char *cert_data = NULL;
        size_t cert_len = 0;
        memset(&pco, 0, sizeof(pco));
        pco.compiler_version = AEGIR_VERSION;
        pco.opt_level = bo->opt_level;
        pco.check_elision = bo->check_elision;
        if (!read_file_bounded(bo->check_proof, false,
                               (size_t)64u * 1024u * 1024u,
                               &cert_data, &cert_len)) {
            timing_add(st, STAGE_EMIT, t0);
            if (bo->json) {
                const char *msg = "{\"schema_version\":1,\"ok\":false,"
                                  "\"proof_verified\":false,"
                                  "\"error\":\"cannot read proof certificate file\"}\n";
                (void)io_write_all(1, msg, strlen(msg));
            } else {
                err_str("aegir: error: cannot read proof certificate '");
                err_str(bo->check_proof);
                err_str("'\n");
            }
            result = 1;
            goto done;
        }
        if (!bc_verify_proof_certificate(mod, &pco, cert_data, cert_len,
                                         &err)) {
            free(cert_data);
            timing_add(st, STAGE_EMIT, t0);
            if (bo->json) {
                const char *emsg = err != NULL ? err
                                               : "proof certificate verification failed";
                char jbuf[512];
                int jn;
                (void)io_write_all(1, "{\"schema_version\":1,\"ok\":false,\"proof_verified\":false,\"error\":",
                                   strlen("{\"schema_version\":1,\"ok\":false,\"proof_verified\":false,\"error\":"));
                jn = snprintf(jbuf, sizeof(jbuf), "%s", emsg);
                if (jn > 0) {
                    char qbuf[1024];
                    size_t qn = optimizer_json_name(qbuf, sizeof(qbuf),
                                                    (const uint8_t *)jbuf,
                                                    (uint32_t)strlen(jbuf));
                    (void)io_write_all(1, qbuf, qn);
                } else {
                    (void)io_write_all(1, "\"proof certificate verification failed\"",
                                       strlen("\"proof certificate verification failed\""));
                }
                (void)io_write_all(1, "}\n", 2u);
            } else {
                err_str("aegir: error: proof-certificate: ");
                err_str(err != NULL ? err
                                    : "proof certificate verification failed");
                err_str("\n");
            }
            result = 1;
            goto done;
        }
        free(cert_data);
        timing_add(st, STAGE_EMIT, t0);
        if (bo->json) {
            const char *ok_json = "{\"schema_version\":1,\"ok\":true,"
                                  "\"proof_verified\":true}\n";
            if (!io_write_all(1, ok_json, strlen(ok_json))) {
                result = 1;
                goto done;
            }
        } else {
            const char *ok_msg = "proof-certificate: OK\n";
            if (!io_write_all(1, ok_msg, strlen(ok_msg))) {
                result = 1;
                goto done;
            }
        }
        result = 0;
        goto done;
    }
    if (bo->emit != NULL && strcmp(bo->emit, "cfg") == 0) {
        if (!ir_cfg_format_module(mod, &c_text, &c_len, &err)) {
            timing_add(st, STAGE_EMIT, t0);
            internal_error_report(err != NULL ? err : "CFG/SSA dump failed");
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
    if (bo->emit != NULL && strcmp(bo->emit, "llvm") == 0) {
        EmitLlvmOptions lo;
        memset(&lo, 0, sizeof(lo));
        lo.trap_frames = bo->trap_frames;
        lo.source_path = bo->input;
        t0 = timing_now_ms();
        if (!emit_llvm_module(mod, &lo, &c_text, &c_len, &err)) {
            timing_add(st, STAGE_EMIT, t0);
            internal_error_report(err != NULL ? err : "LLVM IR emission failed");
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
    if (bo->emit != NULL &&
        (strcmp(bo->emit, "obj") == 0 || strcmp(bo->emit, "asm") == 0)) {
        NativeEmitOptions no;
        memset(&no, 0, sizeof(no));
        no.target = bo->target;
        no.trap_frames = bo->trap_frames;
        no.source_path = bo->input;
        t0 = timing_now_ms();
        if (strcmp(bo->emit, "obj") == 0) {
            if (!emit_native_object(mod, &no, &native_obj, &native_obj_len,
                                    &err)) {
                timing_add(st, STAGE_EMIT, t0);
                err_str("aegir: error: native backend: ");
                err_str(err != NULL ? err : "object emission failed");
                err_str("\n");
                goto done;
            }
            timing_add(st, STAGE_EMIT, t0);
            if (!io_write_all(1, native_obj, native_obj_len)) {
                result = 1;
                goto done;
            }
        } else {
            char *asm_text = NULL;
            size_t asm_len = 0;
            if (!emit_native_asm(mod, &no, &asm_text, &asm_len, &err)) {
                timing_add(st, STAGE_EMIT, t0);
                err_str("aegir: error: native backend: ");
                err_str(err != NULL ? err : "assembly emission failed");
                err_str("\n");
                goto done;
            }
            timing_add(st, STAGE_EMIT, t0);
            if (!io_write_all(1, asm_text, asm_len)) {
                free(asm_text);
                result = 1;
                goto done;
            }
            free(asm_text);
        }
        result = 0;
        goto done;
    }
    is_native = strcmp(backend_name_of(bo), "native") == 0 &&
                bo->emit == NULL;
    if (bo->emit == NULL && bo->lto &&
        (bo->pkg_active || (bo->pkg != NULL && bo->pkg->active))) {
        const char *perr = NULL;
        if (!build_lto_split_plan(mod, &c, &split_plan, &perr)) {
            internal_error_report(perr != NULL ? perr
                                               : "LTO unit planning failed");
            goto done;
        }
        have_split = split_plan.nunits > 1;
    } else if (bo->emit == NULL && !bo->lto &&
               strcmp(backend_name_of(bo), "c") == 0 &&
               (bo->pgo_generate == NULL || bo->pgo_generate[0] == '\0') &&
               (bo->pgo_use == NULL || bo->pgo_use[0] == '\0')) {
        const char *perr = NULL;
        if (!build_size_split_plan(mod, &c, bo->opt_level, &split_plan,
                                   &perr)) {
            internal_error_report(perr != NULL ? perr : "unit planning failed");
            goto done;
        }
        have_split = split_plan.nunits > 1;
    }
    if (bo->emit == NULL) {
        selfd = self_dir();
        if (!locate_runtime(selfd, &inc_dir, &rt_lib, &rt_src)) {
            err_str("aegir: error: cannot locate Aegir runtime (librt.a/rt.h)\n");
            goto done;
        }
        if (is_native && rt_lib == NULL) {
            err_str("aegir: error: native backend requires prebuilt librt.a (run make)\n");
            goto done;
        }
        if (have_split && !bo->no_cache && !bo->lto) {
            /* Parts are cached one by one, so an edit recompiles few. */
            if (native_cache_key_build(NULL, bo, inc_dir, cache_key)) {
                cache_dir = bo->pkg != NULL && bo->pkg->cache_dir != NULL
                                ? xstrdup(bo->pkg->cache_dir)
                                : native_cache_dir(bo->config);
            }
        } else if (bo->pkg == NULL && !bo->no_cache) {
            if (native_cache_key_build(mod, bo, inc_dir, cache_key)) {
                cache_dir = native_cache_dir(bo->config);
                cache_obj = native_cache_lookup(cache_dir, cache_key);
                if (cache_obj != NULL) {
                    cache_hit = true;
                }
            }
        }
    }
    if (!cache_hit && is_native) {
        NativeEmitOptions no;
        memset(&no, 0, sizeof(no));
        no.target = bo->target;
        no.trap_frames = bo->trap_frames;
        no.source_path = bo->input;
        tmpdir = make_temp_dir();
        if (tmpdir == NULL) {
            err_str("aegir: error: cannot create temporary directory\n");
            goto done;
        }
        gen_obj = path_join(tmpdir, "gen.o");
        t0 = timing_now_ms();
        if (!emit_native_object(mod, &no, &native_obj, &native_obj_len,
                                &err)) {
            timing_add(st, STAGE_EMIT, t0);
            err_str("aegir: error: native backend: ");
            err_str(err != NULL ? err : "native code emission failed");
            err_str("\n");
            goto done;
        }
        timing_add(st, STAGE_EMIT, t0);
        if (!write_file(gen_obj, (const char *)native_obj, native_obj_len)) {
            err_str("aegir: error: cannot write native object\n");
            goto done;
        }
    }
    if (!cache_hit && !is_native) {
        if (have_split) {
            UnitBuild ub;
            bool llvm_backend = strcmp(backend_name_of(bo), "llvm") == 0;
            split_nunits = split_plan.nunits;
            unit_src = (char **)calloc(split_nunits, sizeof(char *));
            unit_obj = (char **)calloc(split_nunits, sizeof(char *));
            if (unit_src == NULL || unit_obj == NULL) {
                err_str("aegir: error: out of memory emitting units\n");
                goto done;
            }
            tmpdir = make_temp_dir();
            if (tmpdir == NULL) {
                err_str("aegir: error: cannot create temporary directory\n");
                goto done;
            }
            for (ui = 0; ui < split_nunits; ui++) {
                char name[32];
                (void)snprintf(name, sizeof(name),
                               llvm_backend ? "unit_%zu.ll" : "unit_%zu.c", ui);
                unit_src[ui] = path_join(tmpdir, name);
                (void)snprintf(name, sizeof(name), "unit_%zu.o", ui);
                unit_obj[ui] = path_join(tmpdir, name);
            }
            memset(&ub, 0, sizeof(ub));
            ub.mod = mod;
            ub.bo = bo;
            ub.plan = &split_plan;
            ub.inc_dir = inc_dir;
            ub.tmpdir = tmpdir;
            ub.src = unit_src;
            ub.obj = unit_obj;
            ub.cache_dir = bo->lto ? NULL : cache_dir;
            ub.cache_base = cache_key;
            ub.lto = bo->lto;
            t0 = timing_now_ms();
            rc = build_units(&ub);
            timing_add(st, STAGE_CC, t0);
            if (rc != 0) {
                if (rc == 127) {
                    err_str("aegir: error: cannot execute native compiler\n");
                } else if (rc != UNIT_REPORTED) {
                    err_str(llvm_backend
                                ? "aegir: error: LLVM IR compilation failed\n"
                                : "aegir: error: C compiler failed\n");
                }
                goto done;
            }
        } else {
            EmitCOptions eo;
            memset(&eo, 0, sizeof(eo));
            eo.trap_frames = bo->trap_frames;
            eo.source_path = bo->input;
            t0 = timing_now_ms();
            if (strcmp(backend_name_of(bo), "llvm") == 0) {
                EmitLlvmOptions lo;
                memset(&lo, 0, sizeof(lo));
                lo.trap_frames = bo->trap_frames;
                lo.source_path = bo->input;
                if (!emit_llvm_module(mod, &lo, &c_text, &c_len, &err)) {
                    timing_add(st, STAGE_EMIT, t0);
                    internal_error_report(err != NULL ? err
                                                      : "LLVM IR emission failed");
                    goto done;
                }
            } else if (!emit_c_module(mod, &eo, &c_text, &c_len, &err)) {
                timing_add(st, STAGE_EMIT, t0);
                internal_error_report(err != NULL ? err : "C emission failed");
                goto done;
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
        }
    }
    if (!cache_hit && !have_split && !is_native) {
        tmpdir = make_temp_dir();
        if (tmpdir == NULL) {
            err_str("aegir: error: cannot create temporary directory\n");
            goto done;
        }
        gen_obj = path_join(tmpdir, "gen.o");
        if (strcmp(backend_name_of(bo), "llvm") == 0) {
            gen_ll = path_join(tmpdir, "gen.ll");
            if (!write_file(gen_ll, c_text, c_len)) {
                err_str("aegir: error: cannot write generated LLVM IR\n");
                goto done;
            }
            t0 = timing_now_ms();
            rc = invoke_llvm_compile_ir(gen_ll, gen_obj, bo, tmpdir);
        } else {
            gen_c = path_join(tmpdir, "gen.c");
            if (!write_generated_c_file(gen_c, c_text, c_len)) {
                err_str("aegir: error: cannot write generated C\n");
                goto done;
            }
            t0 = timing_now_ms();
            rc = invoke_cc_compile(gen_c, gen_obj, bo, inc_dir, tmpdir);
        }
        timing_add(st, STAGE_CC, t0);
        if (rc != 0) {
            if (rc == 127) {
                err_str("aegir: error: cannot execute native compiler\n");
            } else if (strcmp(backend_name_of(bo), "llvm") == 0) {
                err_str("aegir: error: LLVM IR compilation failed\n");
            } else {
                err_str("aegir: error: C compiler failed\n");
            }
            goto done;
        }
    }
    if (run_after) {
        if (tmpdir == NULL) {
            tmpdir = make_temp_dir();
            if (tmpdir == NULL) {
                err_str("aegir: error: cannot create temporary directory\n");
                goto done;
            }
        }
        out_path = path_join(tmpdir, "aegir_prog");
    } else {
        out_path = bo->output != NULL ? xstrdup(bo->output)
                                      : default_output_path(bo->input,
                                                            bo->opt_level);
        if (!ensure_parent_dirs(out_path)) {
            err_str("aegir: error: cannot create output directory\n");
            goto done;
        }
    }
    if (tmpdir == NULL) {
        tmpdir = make_temp_dir();
        if (tmpdir == NULL) {
            err_str("aegir: error: cannot create temporary directory\n");
            goto done;
        }
    }
    out_tmp = path_join(tmpdir, "aegir_link_out");
    if (is_native && cache_hit && cache_obj != NULL) {
        char *cached_obj_copy = path_join(tmpdir, "gen.o");
        if (!copy_binary_atomic(cache_obj, cached_obj_copy)) {
            free(cached_obj_copy);
            err_str("aegir: error: cannot stage cached native object\n");
            goto done;
        }
        free(gen_obj);
        gen_obj = cached_obj_copy;
    }
    t0 = timing_now_ms();
    if (have_split) {
        rc = invoke_cc_link((const char *const *)unit_obj, split_nunits,
                            "aegir_link_out", rt_lib, rt_src, bo->links,
                            bo->nlinks, bo, tmpdir);
    } else if (is_native) {
        rc = invoke_ld_link(gen_obj, out_tmp, rt_lib,
                            bo->links, bo->nlinks, bo);
    } else {
        const char *single_obj[1];
        single_obj[0] = cache_hit ? cache_obj : gen_obj;
        rc = invoke_cc_link(single_obj, 1u, "aegir_link_out", rt_lib, rt_src,
                            bo->links, bo->nlinks, bo, tmpdir);
    }
    timing_add(st, STAGE_LINK, t0);
    if (rc != 0) {
        if (is_native) {
            if (rc == 126) {
                err_str("aegir: error: cannot locate native linker toolchain (ld, crt objects, libc)\n");
            } else if (rc == 127) {
                err_str("aegir: error: cannot execute native linker (ld)\n");
            } else {
                err_str("aegir: error: native linker failed\n");
            }
        } else if (rc == 127) {
            err_str("aegir: error: cannot execute native compiler\n");
        } else {
            err_str("aegir: error: C compiler failed\n");
        }
        goto done;
    }
    if (run_after) {
        if (rename(out_tmp, out_path) != 0) {
            err_str("aegir: error: cannot write output executable\n");
            goto done;
        }
    } else if (!copy_binary_atomic(out_tmp, out_path)) {
        err_str("aegir: error: cannot write output executable\n");
        goto done;
    }
    if (!have_split && !cache_hit && cache_dir != NULL && cache_key[0] != '\0') {
        (void)native_cache_store(cache_dir, cache_key, gen_obj);
    }
    if (bo->pkg != NULL && !bo->no_cache && bo->emit == NULL &&
        bo->nlinks == 0 && bo->pkg->cache_key != NULL) {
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
    free(native_obj);
    if (gen_ll != NULL) {
        (void)unlink(gen_ll);
        free(gen_ll);
    }
    if (out_tmp != NULL) {
        (void)unlink(out_tmp);
    }
    if (unit_src != NULL) {
        for (ui = 0; ui < split_nunits; ui++) {
            if (unit_src[ui] != NULL) {
                (void)unlink(unit_src[ui]);
                free(unit_src[ui]);
            }
        }
        free(unit_src);
    }
    if (unit_obj != NULL) {
        for (ui = 0; ui < split_nunits; ui++) {
            if (unit_obj[ui] != NULL) {
                (void)unlink(unit_obj[ui]);
                free(unit_obj[ui]);
            }
        }
        free(unit_obj);
    }
    split_plan_free(&split_plan);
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
    free(cache_obj);
    free(cache_dir);
    compile_result_destroy(&c);
    return result;
}

/* ------------------------------------------------------------------ */
/* CLI                                                                 */
/* ------------------------------------------------------------------ */

static int resolve_pgo_dir(const char *path, char out[PATH_MAX],
                           bool need_profile) {
    char resolved[PATH_MAX];
    struct stat st;
    if (path == NULL || path[0] == '\0' ||
        realpath(path, resolved) == NULL) {
        return 0;
    }
    if (stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return 0;
    }
    if (need_profile) {
        char *prof = path_join(resolved, "gen.gcda");
        bool ok = path_exists(prof);
        free(prof);
        if (!ok) {
            return 2;
        }
    }
    if (strlen(resolved) >= PATH_MAX) {
        return 0;
    }
    memcpy(out, resolved, strlen(resolved) + 1u);
    return 1;
}

static bool parse_native_target(const char *name, NativeTarget *out) {
    if (strcmp(name, "x86_64-linux") == 0) {
        *out = NATIVE_TARGET_X86_64_LINUX;
        return true;
    }
    if (strcmp(name, "aarch64-linux") == 0) {
        *out = NATIVE_TARGET_AARCH64_LINUX;
        return true;
    }
    return false;
}

static int cmd_build(int argc, char **argv) {
    BuildOptions bo;
    StageTimes st;
    int i = 2;
    int rc;
    int jobs = 0;
    PkgOptions po;
    PkgContext pkg;
    char pgo_gen_resolved[PATH_MAX];
    char pgo_use_resolved[PATH_MAX];
    const char *raw_pgo_gen = NULL;
    const char *raw_pgo_use = NULL;
    memset(&bo, 0, sizeof(bo));
    memset(&st, 0, sizeof(st));
    memset(&po, 0, sizeof(po));
    pkg_context_init(&pkg);
    bo.opt_level = 2;
    bo.check_elision = true;
    bo.backend = "c";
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
        } else if (strcmp(tok, "--lto") == 0) {
            bo.lto = true;
            i++;
        } else if (strcmp(tok, "--backend=c") == 0) {
            bo.backend = "c";
            i++;
        } else if (strcmp(tok, "--backend=llvm") == 0) {
            bo.backend = "llvm";
            i++;
        } else if (strcmp(tok, "--backend=native") == 0) {
            bo.backend = "native";
            i++;
        } else if (strcmp(tok, "--backend") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--backend'");
            }
            if (strcmp(argv[i + 1], "c") == 0) {
                bo.backend = "c";
            } else if (strcmp(argv[i + 1], "llvm") == 0) {
                bo.backend = "llvm";
            } else if (strcmp(argv[i + 1], "native") == 0) {
                bo.backend = "native";
            } else {
                return usage_error_quoted("unknown backend '", argv[i + 1],
                                          "'");
            }
            i += 2;
        } else if (strncmp(tok, "--backend=", 10) == 0) {
            return usage_error_quoted("unknown backend '", tok + 10, "'");
        } else if (strcmp(tok, "--target") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--target'");
            }
            if (!parse_native_target(argv[i + 1], &bo.target)) {
                return usage_error_quoted("unknown target '", argv[i + 1],
                                          "'");
            }
            i += 2;
        } else if (strncmp(tok, "--target=", 9) == 0) {
            if (!parse_native_target(tok + 9, &bo.target)) {
                return usage_error_quoted("unknown target '", tok + 9, "'");
            }
            i++;
        } else if (strcmp(tok, "--pgo-generate") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--pgo-generate'");
            }
            raw_pgo_gen = argv[i + 1];
            i += 2;
        } else if (strncmp(tok, "--pgo-generate=", 15) == 0) {
            raw_pgo_gen = tok + 15;
            i++;
        } else if (strcmp(tok, "--pgo-use") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--pgo-use'");
            }
            raw_pgo_use = argv[i + 1];
            i += 2;
        } else if (strncmp(tok, "--pgo-use=", 10) == 0) {
            raw_pgo_use = tok + 10;
            i++;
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
        } else if (strcmp(tok, "--emit=proof-lean") == 0) {
            bo.emit = "proof-lean";
            i++;
        } else if (strcmp(tok, "--check-proof") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--check-proof'");
            }
            bo.check_proof = argv[i + 1];
            i += 2;
        } else if (strncmp(tok, "--check-proof=", 14) == 0) {
            if (tok[14] == '\0') {
                return usage_error("missing argument for '--check-proof'");
            }
            bo.check_proof = tok + 14;
            i++;
        } else if (strcmp(tok, "--emit=cfg") == 0) {
            bo.emit = "cfg";
            i++;
        } else if (strcmp(tok, "--emit=llvm") == 0) {
            bo.emit = "llvm";
            i++;
        } else if (strcmp(tok, "--emit=obj") == 0) {
            bo.emit = "obj";
            i++;
        } else if (strcmp(tok, "--emit=asm") == 0) {
            bo.emit = "asm";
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
            } else if (strcmp(argv[i + 1], "proof-lean") == 0) {
                bo.emit = "proof-lean";
            } else if (strcmp(argv[i + 1], "cfg") == 0) {
                bo.emit = "cfg";
            } else if (strcmp(argv[i + 1], "llvm") == 0) {
                bo.emit = "llvm";
            } else if (strcmp(argv[i + 1], "obj") == 0) {
                bo.emit = "obj";
            } else if (strcmp(argv[i + 1], "asm") == 0) {
                bo.emit = "asm";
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
    if (bo.emit != NULL && (bo.lto || raw_pgo_gen != NULL ||
                            raw_pgo_use != NULL)) {
        return usage_error("--lto and --pgo-* cannot be combined with --emit");
    }
    if (bo.check_proof != NULL) {
        if (bo.emit != NULL) {
            return usage_error("--check-proof cannot be combined with --emit");
        }
        if (bo.output != NULL) {
            return usage_error("--check-proof cannot be combined with -o");
        }
        if (bo.lto || raw_pgo_gen != NULL || raw_pgo_use != NULL) {
            return usage_error("--check-proof cannot be combined with --lto or --pgo-*");
        }
    }
    if (raw_pgo_gen != NULL && raw_pgo_use != NULL) {
        return usage_error("--pgo-generate and --pgo-use cannot be combined");
    }
    if (strcmp(bo.backend, "llvm") == 0 &&
        (raw_pgo_gen != NULL || raw_pgo_use != NULL)) {
        return usage_error("PGO flags require --backend=c");
    }
    if (strcmp(bo.backend, "native") == 0 &&
        (raw_pgo_gen != NULL || raw_pgo_use != NULL)) {
        return usage_error("PGO flags require --backend=c");
    }
    if (strcmp(bo.backend, "native") == 0 && bo.lto) {
        return usage_error("--lto requires --backend=c or --backend=llvm");
    }
    if (bo.target != NATIVE_TARGET_HOST &&
        bo.target != native_host_target() && bo.emit == NULL &&
        bo.check_proof == NULL) {
        err_str("aegir: error: cross-target native linking is not supported; "
                "use --emit=obj or --emit=asm\n");
        return 1;
    }
    if (raw_pgo_gen != NULL) {
        int pr = resolve_pgo_dir(raw_pgo_gen, pgo_gen_resolved, false);
        if (pr == 0) {
            err_str("aegir: error: invalid PGO directory '");
            err_str(raw_pgo_gen);
            err_str("' (directory must exist)\n");
            err_str(USAGE_LINE);
            pkg_context_free(&pkg);
            return 2;
        }
        bo.pgo_generate = pgo_gen_resolved;
    }
    if (raw_pgo_use != NULL) {
        int pr = resolve_pgo_dir(raw_pgo_use, pgo_use_resolved, true);
        if (pr == 0) {
            err_str("aegir: error: invalid PGO directory '");
            err_str(raw_pgo_use);
            err_str("'\n");
            err_str(USAGE_LINE);
            pkg_context_free(&pkg);
            return 2;
        }
        if (pr == 2) {
            err_str("aegir: error: PGO profile not found in '");
            err_str(raw_pgo_use);
            err_str("' (expected gen.gcda from --pgo-generate)\n");
            err_str(USAGE_LINE);
            pkg_context_free(&pkg);
            return 2;
        }
        bo.pgo_use = pgo_use_resolved;
    }
    if (bo.opt_level == 0) {
        bo.trap_frames = true;
    }
    po.json = bo.json;
    po.opt_level = bo.opt_level;
    po.native = true;
    po.trap_frames = bo.trap_frames;
    po.check_elision = bo.check_elision;
    po.backend = bo.backend;
    po.lto = bo.lto;
    po.pgo_generate = bo.pgo_generate;
    po.pgo_use = bo.pgo_use;
    po.jobs = jobs;
    bo.jobs = jobs;
    po.artifacts = bo.emit == NULL && bo.check_proof == NULL;
    po.no_cache = po.no_cache || (bo.emit != NULL) || (bo.check_proof != NULL);
    po.config = (bo.release || bo.opt_level >= 2) ? "release"
                 : (bo.opt_level == 0 ? "debug" : "release");
    bo.config = po.config;
    rc = pkg_prepare(bo.input, &po, &pkg, false);
    if (rc != 0) {
        pkg_context_free(&pkg);
        return rc;
    }
    bo.pkg_active = pkg.active;
    if (pkg.entry != NULL) {
        bo.input = pkg.entry;
    }
    if (bo.emit == NULL && bo.check_proof == NULL && !po.no_cache) {
        if (pkg.active) {
            pkg_fill_cache_identity(&po);
            pkg_compute_cache_key(&pkg, &po, AEGIR_VERSION);
            bo.pkg = &pkg;
        }
        bo.no_cache = false;
    } else {
        bo.no_cache = true;
    }
    g_json_diags = bo.json;
    rc = build_native(&bo, false, &st);
    g_json_diags = false;
    if (rc == 0 && bo.json && bo.check_proof == NULL) {
        diag_render_json(bo.input, NULL, NULL);
    }
    timing_output(&st, bo.verbose, bo.json);
    pkg_context_free(&pkg);
    return rc;
}

static int cmd_run(int argc, char **argv) {
    const char *path = NULL;
    const char *run_backend = NULL;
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
        if (strcmp(tok, "--backend=c") == 0) {
            run_backend = "c";
            i++;
            continue;
        }
        if (strcmp(tok, "--backend=llvm") == 0) {
            run_backend = "llvm";
            i++;
            continue;
        }
        if (strcmp(tok, "--backend=native") == 0) {
            run_backend = "native";
            i++;
            continue;
        }
        if (strcmp(tok, "--backend") == 0) {
            if (i + 1 >= argc) {
                return usage_error("missing argument for '--backend'");
            }
            if (strcmp(argv[i + 1], "c") == 0) {
                run_backend = "c";
            } else if (strcmp(argv[i + 1], "llvm") == 0) {
                run_backend = "llvm";
            } else if (strcmp(argv[i + 1], "native") == 0) {
                run_backend = "native";
            } else {
                return usage_error_quoted("unknown backend '", argv[i + 1],
                                          "'");
            }
            i += 2;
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
    if (run_backend != NULL && !release) {
        return usage_error("--backend requires --release for 'aegir run'");
    }
    po.json = json;
    po.opt_level = release ? 2 : 0;
    po.native = release;
    po.backend = run_backend != NULL ? run_backend : "c";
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
        bo.pkg_active = pkg.active;
        bo.input = path;
        bo.opt_level = 2;
        bo.check_elision = true;
        bo.trap_frames = false;
        bo.release = true;
        bo.backend = run_backend != NULL ? run_backend : "c";
        bo.verbose = verbose;
        bo.json = json;
        bo.capture = json;
        bo.prog_args = prog_args;
        bo.nprog_args = nprog_args;
        bo.config = po.config;
        if (!po.no_cache) {
            if (pkg.active) {
                pkg_fill_cache_identity(&po);
                pkg_compute_cache_key(&pkg, &po, AEGIR_VERSION);
                bo.pkg = &pkg;
            }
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
/* aegir audit: unchecked boundary site report and waiver registry      */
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
    bool saw_schema = false;
    int schema_version = 0;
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
                    if (strcmp(key, "schema") == 0) {
                        char *endp = NULL;
                        long parsed;
                        if (saw_schema) {
                            free(text);
                            return false;
                        }
                        saw_schema = true;
                        parsed = strtol(val, &endp, 10);
                        if (endp == val || *endp != '\0' ||
                            parsed != 1) {
                            free(text);
                            return false;
                        }
                        schema_version = (int)parsed;
                    } else if (strcmp(key, "version") == 0) {
                        if (*val == '\0') {
                            free(text);
                            return false;
                        }
                    } else {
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
    if (!saw_schema || schema_version != 1) {
        return false;
    }
    for (len = 0; len < ws->len; len++) {
        size_t oi;
        const AuditWaiver *w = &ws->items[len];
        if (w->id == NULL || w->id[0] == '\0' || w->path == NULL ||
            w->path[0] == '\0' || w->reason == NULL || w->reason[0] == '\0') {
            return false;
        }
        for (oi = 0; oi < len; oi++) {
            if (ws->items[oi].id != NULL &&
                strcmp(ws->items[oi].id, w->id) == 0) {
                return false;
            }
        }
    }
    return true;
}

static const char *audit_normalize_rel(const char *path) {
    while (path[0] == '.' && path[1] == '/') {
        path += 2;
    }
    return path;
}

static bool audit_path_matches(const char *reg_path, const char *file_path) {
    char reg_real[PATH_MAX];
    char file_real[PATH_MAX];
    if (reg_path == NULL || file_path == NULL) {
        return false;
    }
    if (strcmp(audit_normalize_rel(reg_path),
               audit_normalize_rel(file_path)) == 0) {
        return true;
    }
    if (realpath(reg_path, reg_real) != NULL &&
        realpath(file_path, file_real) != NULL &&
        strcmp(reg_real, file_real) == 0) {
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
    /* `aegir audit --offline` is the package/vendor/lock integrity audit;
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
                "usage: aegir audit [paths...] [--json] [--waivers <path>]\n"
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
                "usage: aegir audit [paths...] [--json] [--waivers <path>]\n"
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
            err_str("aegir: error: cannot load waiver registry '");
            err_str(waiver_path);
            err_str("'\n");
            return 2;
        }
    } else if (path_exists("spec/unchecked-waivers.toml")) {
        if (!audit_load_waivers("spec/unchecked-waivers.toml", &waivers)) {
            audit_strvec_free(&paths);
            audit_waivers_free(&waivers);
            err_str("aegir: error: cannot load waiver registry "
                    "'spec/unchecked-waivers.toml'\n");
            return 2;
        }
    }
    for (i = 0; i < paths.len; i++) {
        if (!audit_collect(paths.items[i], &files)) {
            err_str("aegir: error: cannot scan '");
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
            err_str("aegir: error: cannot read '");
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
            } else if (site_ok) {
                size_t pi;
                for (pi = 0; pi < proof_len; pi++) {
                    if (proof[pi] < 0x20u || proof[pi] == 0x7Fu) {
                        kind = "invalid";
                        site_ok = false;
                        break;
                    }
                }
            }
            if (site_ok && audit_is_waiver_prefix(proof, proof_len)) {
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
        } else if (strcmp(tok, "--emit-lean") == 0) {
            opts.emit_lean = true;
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
    if (opts.emit_lean && opts.json) {
        return usage_error("--emit-lean cannot be combined with --json");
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
        if (opts.emit_lean) {
            char *lean_text = NULL;
            size_t lean_len = 0;
            const char *lerr = NULL;
            if (!verify_format_lean(report, &lean_text, &lean_len, &lerr)) {
                internal_error_report(lerr != NULL ? lerr
                                                   : "Lean verification export failed");
                rc = 1;
            } else if (!io_write_all(1, lean_text, lean_len)) {
                rc = 1;
            }
            free(lean_text);
        } else if (opts.json) {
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
    "usage: aegir bench [--check] [--strict] [--compile] [--json] [--iterations N] "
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
                err_str("aegir: error: missing argument for '");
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
            err_str("aegir: error: unknown bench option '");
            err_str(a);
            err_str("'\n");
            err_str(C_BENCH_USAGE);
            free(python);
            return 2;
        }
        err_str("aegir: error: unexpected argument '");
        err_str(a);
        err_str("'\n");
        err_str(C_BENCH_USAGE);
        free(python);
        return 2;
    }
    if (!bench_script_path(&script) || script == NULL) {
        err_str("aegir: error: cannot locate tools/bench/run_bench.py "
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
            err_str("aegir: error: failed to run benchmark runner\n");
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
            err_str("aegir: error: unknown command '");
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
