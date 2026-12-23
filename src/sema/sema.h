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
    BI_PRINT_F32,
    BI_PRINT_F64,
    BI_PRINT_STR,
    BI_PRINT_BOOL,
    BI_PRINT_NL,
    BI_CHAN_CREATE,
    BI_CHAN_SEND,
    BI_CHAN_RECV,
    BI_CHAN_CLOSE,
    BI_MUTEX_CREATE,
    BI_MUTEX_LOCK,
    BI_MUTEX_UNLOCK,
    BI_ATOMIC_CREATE,
    BI_ATOMIC_LOAD,
    BI_ATOMIC_STORE,
    BI_ATOMIC_ADD,
    BI_ATOMIC_CAS,
    BI_JOIN,
    BI_DETACH,
    BI_STR_LEN,
    BI_STR_BYTE,
    BI_STR_SLICE,
    BI_STR_CONCAT,
    BI_STR_EQ,
    BI_ASSERT,
    BI_BUF_NEW,
    BI_BUF_RESERVE,
    BI_BUF_FREE,
    BI_SLOT_LOAD,
    BI_SLOT_STORE,
    BI_EPRINT_STR,
    BI_EPRINT_NL,
    BI_FS_READ_FILE,
    BI_FS_WRITE_FILE,
    BI_FS_EXISTS,
    BI_ARG_COUNT,
    BI_ARG_AT,
    BI_SLOT_GET_OPT,
    BI_SLOT_TRY_PUSH,
    BI_SLICE_LEN,
    BI_CHAN_TRY_SEND,
    BI_CHAN_TRY_RECV,
    BI_CHAN_IS_CLOSED,
    BI_MUTEX_GET,
    BI_MUTEX_SWAP,
    BI_ATOMIC_LOAD_ORD,
    BI_ATOMIC_STORE_ORD,
    BI_ATOMIC_ADD_ORD,
    BI_ATOMIC_CAS_ORD,
    BI_ATOMIC_FENCE_ORD,
    BI_ATOMIC_WAIT,
    BI_ATOMIC_WAKE_ONE,
    BI_ATOMIC_WAKE_ALL,
    BI_AWAIT,
    BI_TASK_CANCEL,
    BI_TASK_CANCELLED,
    BI_TASK_SLEEP_MS,
    BI_TASK_SET_WORKERS,
    BI_THREAD_YIELD,
    BI_CLOCK_NOW_MS,
    BI_TIMER_AFTER,
    BI_TIMER_EXPIRED,
    BI_TIMER_REMAINING_MS,
    BI_TIMER_WAIT,
    BI_TASK_AWAIT_TIMEOUT,
    BI_RAW_ALLOC,
    BI_RAW_FREE,
    BI_PTR_ADDR,
    BI_PTR_FROM_ADDR,
    BI_PTR_ATOMIC_LOAD,
    BI_PTR_ATOMIC_STORE,
    BI_PTR_ATOMIC_CAS,
    BI_PTR_ATOMIC_ADD,
    BI_THREAD_ALLOC_SETUP,
    BI_THREAD_ALLOC_RESET,
    BI_THREAD_ALLOC_ACTIVE,
    BI_THREAD_ALLOC_COUNT,
    BI_THREAD_ALLOC_BYTES,
    BI_COUNT
} BuiltinId;

#define SEMA_MAX_BUILTIN_PARAMS 4u

typedef struct BuiltinParam {
    TypeId type;
    bool is_ref;
    bool is_mut;
} BuiltinParam;

typedef struct BuiltinSig {
    const char *name;
    size_t name_len;
    uint32_t nparams;
    BuiltinParam params[SEMA_MAX_BUILTIN_PARAMS];
    TypeId return_type;
} BuiltinSig;

extern const BuiltinSig SEMA_BUILTINS[BI_COUNT];

#define SEMA_THREAD_TYPE_NAME "Thread"

/* Typecheck the program, annotating AST nodes with resolved types, call
 * targets, local slots, function local-type tables, and Program.main_index.
 * Returns true on success; on the first semantic error sets diag and returns
 * false. */
bool sema_check(Program *prog, const SourceFile *src, Arena *arena, Diag *diag);

/* Typecheck a library/module source that need not define `main` (used by
 * `aegir lint` and tooling). If a `main` exists it is still validated. */
bool sema_check_library(Program *prog, const SourceFile *src, Arena *arena,
                        Diag *diag);

#endif
