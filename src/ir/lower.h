#ifndef AEGIR_IR_LOWER_H
#define AEGIR_IR_LOWER_H

#include <stdbool.h>

#include "ast/ast.h"
#include "ir/bytecode.h"

/* Lower a semantically checked program to typed bytecode. Returns true on
 * success and stores an owned module in *out. On failure returns false and
 * sets *err to a static internal-error detail. */
bool ir_lower_program(const Program *prog, const SourceFile *src,
                      BcModule **out, const char **err);

#endif
