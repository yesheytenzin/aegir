#ifndef AEGIR_IR_OPTIMIZE_H
#define AEGIR_IR_OPTIMIZE_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"

typedef struct OptStats {
    uint32_t folded;
    uint32_t elided;
    uint32_t removed;
    uint32_t inlined;
    uint32_t overflow_elided;
    uint32_t div_elided;
    uint32_t bounds_elided;
    uint32_t copies_removed;
    uint32_t scalar_replaced;
    uint32_t const_propagated;
    uint32_t dead_stores;
} OptStats;

/* Check-site accounting for the final bytecode of one function. Elided sites
 * are `BC_OPF_NOCHECK` overflow/division operations and the `*_NC` fixed-array
 * opcodes; retained sites are their checked counterparts. */
typedef struct OptCheckStats {
    uint32_t overflow_elided;
    uint32_t overflow_retained;
    uint32_t div_elided;
    uint32_t div_retained;
    uint32_t bounds_elided;
    uint32_t bounds_retained;
} OptCheckStats;

/* Deterministically classify every check site in fn->code. Extern functions
 * and NULL inputs report zero counts. */
void optimize_check_stats(const BcFunction *fn, OptCheckStats *out);

/* Run the verified optimizer pipeline over a module. opt_level 0 is a no-op;
 * levels >= 1 enable small-function inlining, constant folding, dead-code
 * removal, local copy/constant forwarding (scalar replacement), and (when
 * check_elision is true) proof-backed identity, overflow, division, and array
 * bounds check elision. The IR verifier runs before and after every pass; a
 * failure names the pass and function in *err and leaves the caller to fail
 * closed without emitting code. */
bool optimize_module(BcModule *mod, int opt_level, bool check_elision,
                     OptStats *stats, const char **err);

/* As optimize_module, with explicit control over small-function inlining.
 * Debug/trap-frame builds disable inlining so trap reports preserve exact
 * call frames and source locations for VM/reference parity. */
bool optimize_module_ex(BcModule *mod, int opt_level, bool check_elision,
                        bool enable_inlining, OptStats *stats,
                        const char **err);

/* Same optimizer pipeline for library modules without a required main. */
bool optimize_module_library(BcModule *mod, int opt_level, bool check_elision,
                             OptStats *stats, const char **err);

#endif
