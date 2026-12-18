#ifndef AEGIR_IR_ANALYZE_H
#define AEGIR_IR_ANALYZE_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"

/* Proof bits produced by the range/flow analysis and required by the
 * verifier for check-elided instructions. */
#define BC_PROOF_OVERFLOW 1u
#define BC_PROOF_DIV 2u
#define BC_PROOF_BOUNDS 4u

/* Proven check-elision facts for one function. On success *out_flags is
 * either NULL when the function has no proof-eligible sites or an allocated
 * array of fn->code_len bytes whose entries are a union of BC_PROOF_* bits
 * proven safe at that instruction. The analysis is conservative: unproven
 * or out-of-budget functions yield no proof bits. */
bool bc_analyze_checks(const BcModule *mod, const BcFunction *fn,
                       uint8_t **out_flags, const char **err);

#endif
