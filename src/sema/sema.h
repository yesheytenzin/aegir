#ifndef AEGIR_SEMA_SEMA_H
#define AEGIR_SEMA_SEMA_H

#include <stdbool.h>
#include <stddef.h>

#include "ast/ast.h"
#include "common/arena.h"
#include "common/diag.h"
#include "common/source.h"

typedef enum BuiltinId {
    BI_PRINT_I32 = 0,
    BI_PRINT_I64,
    BI_PRINT_U32,
    BI_PRINT_U64,
    BI_PRINT_STR,
    BI_PRINT_BOOL,
    BI_PRINT_NL,
    BI_COUNT
} BuiltinId;

typedef struct BuiltinSig {
    const char *name;
    size_t name_len;
    bool has_param;
    TypeId param_type;
    TypeId return_type;
} BuiltinSig;

extern const BuiltinSig SEMA_BUILTINS[BI_COUNT];

/* Typecheck the program, annotating AST nodes with resolved types, call
 * targets, local slots, function local-type tables, and Program.main_index.
 * Returns true on success; on the first semantic error sets diag and returns
 * false. */
bool sema_check(Program *prog, const SourceFile *src, Arena *arena, Diag *diag);

#endif
