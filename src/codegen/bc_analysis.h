#ifndef AEGIR_CODEGEN_BC_ANALYSIS_H
#define AEGIR_CODEGEN_BC_ANALYSIS_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"

typedef struct FnAnalysis {
    int32_t *depth;
    TypeId *types; /* [pc * max_depth + slot] */
    bool *reachable;
    uint32_t max_depth;
    bool *edge_target; /* labels needed */
} FnAnalysis;

void analysis_free(FnAnalysis *a);
bool binary_type(BcOp op, TypeId *ty, bool *is_cmp);
bool analyze_function(const BcModule *mod, const BcFunction *fn,
                      FnAnalysis *out, const char **err);
TypeId stack_type_before(const FnAnalysis *a, uint32_t pc, uint32_t depth,
                         int32_t idx);

#endif
