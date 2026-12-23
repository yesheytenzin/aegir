#ifndef AEGIR_VERIFY_VERIFY_H
#define AEGIR_VERIFY_VERIFY_H

#include <stdbool.h>
#include <stddef.h>

#include "ast/ast.h"
#include "common/source.h"
#include "ir/bytecode.h"

typedef enum VerifyStatus {
    VERIFY_PROVED = 0,
    VERIFY_FAILED = 1,
    VERIFY_UNKNOWN = 2,
    VERIFY_RUNTIME = 3
} VerifyStatus;

typedef struct VerifyOptions {
    bool list;
    bool json;
    bool emit_lean;
    bool no_cache;
    bool allow_runtime;
    long timeout_ms;
    const char *solver;      /* NULL or "builtin" = built-in solver */
    const char *build_dir;   /* default "build/verify" */
} VerifyOptions;

typedef struct VerifyModelEntry {
    char *name;
    char *value;
} VerifyModelEntry;

typedef struct VerifyObligation {
    char *id;
    char *kind;
    char *func;
    char *callee;
    char *file;
    char *hash;
    char *note;
    size_t line;
    size_t col;
    VerifyStatus status;
    long solver_time_ms;
    const char *solver;
    VerifyModelEntry *model;
    size_t nmodel;
} VerifyObligation;

typedef struct VerifyWaiver {
    char *kind;
    char *name;
    char *file;
    char *justification;
    size_t line;
    size_t col;
    bool justified;
} VerifyWaiver;

typedef struct VerifyReport {
    char *source;
    VerifyObligation *obligations;
    size_t nobligations;
    VerifyWaiver *waivers;
    size_t nwaivers;
    size_t proved;
    size_t failed;
    size_t unknown;
    size_t runtime;
    bool waivers_ok;
    bool ok;
} VerifyReport;

/* Run contract verification on a semantically checked program. Writes
 * <build_dir>/obligations.json, <build_dir>/waivers.json, and cache entries.
 * Returns 0 when verification succeeds in static mode, 1 otherwise. */
int verify_run(const Program *prog, const SourceFile *src, const char *path,
               const VerifyOptions *opts, VerifyReport **out);

void verify_report_free(VerifyReport *report);
void verify_print_human(const VerifyReport *report, const VerifyOptions *opts);
void verify_print_json(const VerifyReport *report, const VerifyOptions *opts);

/* Emit a deterministic Lean 4 module summarizing verification obligations,
 * waivers, and decidable count theorems proved by `rfl`. Caller owns
 * *out_data (free()). */
bool verify_format_lean(const VerifyReport *report, char **out_data,
                        size_t *out_len, const char **err);

/* Re-check that an extern declaration is justified by the value-only FFI
 * contract (used for waivers.json and unit tests). */
bool verify_extern_waiver_justified(const Program *prog,
                                    const FunctionDecl *fn);


#endif
