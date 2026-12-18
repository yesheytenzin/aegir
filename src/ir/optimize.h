#ifndef AEGIR_IR_OPTIMIZE_H
#define AEGIR_IR_OPTIMIZE_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"

typedef struct OptStats {
    uint32_t folded;
    uint32_t elided;
    uint32_t removed;
} OptStats;

/* Run the cheap, verified optimizer pipeline over a module. opt_level 0 is a
 * no-op; levels >= 1 enable constant folding, dead-code removal, and (when
 * check_elision is true) proof-backed identity check elision. The IR verifier
 * runs before and after every pass; any failure is reported via *err. */
bool optimize_module(BcModule *mod, int opt_level, bool check_elision,
                     OptStats *stats, const char **err);

/* Same optimizer pipeline for library modules without a required main. */
bool optimize_module_library(BcModule *mod, int opt_level, bool check_elision,
                             OptStats *stats, const char **err);

#endif
