#include "sema/sema.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/float.h"
#include "common/util.h"

const BuiltinSig SEMA_BUILTINS[BI_COUNT] = {
    {"print_i32", 9, 1, {{TID_I32, false, false}}, TID_VOID},
    {"print_i64", 9, 1, {{TID_I64, false, false}}, TID_VOID},
    {"print_u32", 9, 1, {{TID_U32, false, false}}, TID_VOID},
    {"print_u64", 9, 1, {{TID_U64, false, false}}, TID_VOID},
    {"print_f32", 9, 1, {{TID_F32, false, false}}, TID_VOID},
    {"print_f64", 9, 1, {{TID_F64, false, false}}, TID_VOID},
    {"print_str", 9, 1, {{TID_STR, false, false}}, TID_VOID},
    {"print_bool", 10, 1, {{TID_BOOL, false, false}}, TID_VOID},
    {"print_nl", 8, 0, {{0, false, false}}, TID_VOID},
    {"chan_create", 11, 1, {{TID_I32, false, false}}, TID_CHAN},
    {"chan_send", 9, 2, {{TID_CHAN, false, false},
                         {TID_I64, false, false}}, TID_BOOL},
    {"chan_recv", 9, 2, {{TID_CHAN, false, false},
                         {TID_I64, true, true}}, TID_BOOL},
    {"chan_close", 10, 1, {{TID_CHAN, false, false}}, TID_VOID},
    {"mutex_create", 12, 0, {{0, false, false}}, TID_MUTEX},
    {"mutex_lock", 10, 1, {{TID_MUTEX, false, false}}, TID_VOID},
    {"mutex_unlock", 12, 1, {{TID_MUTEX, false, false}}, TID_VOID},
    {"atomic_create", 13, 1, {{TID_I64, false, false}}, TID_ATOMIC},
    {"atomic_load", 11, 1, {{TID_ATOMIC, false, false}}, TID_I64},
    {"atomic_store", 12, 2, {{TID_ATOMIC, false, false},
                             {TID_I64, false, false}}, TID_VOID},
    {"atomic_add", 10, 2, {{TID_ATOMIC, false, false},
                           {TID_I64, false, false}}, TID_I64},
    {"atomic_cas", 10, 3, {{TID_ATOMIC, false, false},
                           {TID_I64, false, false},
                           {TID_I64, false, false}}, TID_I64},
    {"join", 4, 1, {{TID_THREAD, false, false}}, TID_VOID},
    {"detach", 6, 1, {{TID_THREAD, false, false}}, TID_VOID},
    {"str_len", 7, 1, {{TID_STR, false, false}}, TID_I64},
    {"str_byte", 8, 2, {{TID_STR, false, false}, {TID_I64, false, false}}, TID_I32},
    {"str_slice", 9, 3, {{TID_STR, false, false}, {TID_I64, false, false},
                         {TID_I64, false, false}}, TID_STR},
    {"str_concat", 10, 2, {{TID_STR, false, false},
                           {TID_STR, false, false}}, TID_STR},
    {"str_eq", 6, 2, {{TID_STR, false, false},
                      {TID_STR, false, false}}, TID_BOOL},
    {"assert", 6, 1, {{TID_BOOL, false, false}}, TID_VOID},
    {"buf_new", 7, 0, {{0, false, false}}, TID_BUF},
    {"buf_reserve", 11, 2, {{TID_BUF, false, false},
                            {TID_I64, false, false}}, TID_VOID},
    {"buf_free", 8, 1, {{TID_BUF, false, false}}, TID_VOID},
    {"slot_load", 9, 2, {{TID_BUF, false, false},
                         {TID_I64, false, false}}, TID_I64},
    {"slot_store", 10, 3, {{TID_BUF, false, false},
                           {TID_I64, false, false},
                           {TID_I64, false, false}}, TID_VOID},
    {"eprint_str", 10, 1, {{TID_STR, false, false}}, TID_VOID},
    {"eprint_nl", 9, 0, {{0, false, false}}, TID_VOID},
    {"fs_read_file", 12, 2, {{TID_STR, false, false},
                             {TID_STR, true, true}}, TID_BOOL},
    {"fs_write_file", 13, 2, {{TID_STR, false, false},
                              {TID_STR, false, false}}, TID_BOOL},
    {"fs_exists", 9, 1, {{TID_STR, false, false}}, TID_BOOL},
    {"arg_count", 9, 0, {{0, false, false}}, TID_I32},
    {"arg_at", 6, 1, {{TID_I32, false, false}}, TID_STR},
    {"slot_get_opt", 12, 3, {{TID_BUF, false, false},
                             {TID_I64, false, false},
                             {TID_I64, false, false}}, TID_I64},
    {"slot_try_push", 13, 4, {{TID_BUF, false, false},
                              {TID_I64, false, false},
                              {TID_I64, false, false},
                              {TID_I64, false, false}}, TID_I64},
    {"slice_len", 9, 1, {{TID_STR, false, false}}, TID_I64},
    {"chan_try_send", 13, 2, {{TID_CHAN, false, false},
                              {TID_I64, false, false}}, TID_BOOL},
    {"chan_try_recv", 13, 2, {{TID_CHAN, false, false},
                              {TID_I64, true, true}}, TID_BOOL},
    {"chan_is_closed", 14, 1, {{TID_CHAN, false, false}}, TID_BOOL},
    {"mutex_get", 9, 2, {{TID_MUTEX, false, false},
                         {TID_I64, true, true}}, TID_VOID},
    {"mutex_swap", 10, 2, {{TID_MUTEX, false, false},
                           {TID_I64, false, false}}, TID_I64},
    {"atomic_load_ord", 15, 2, {{TID_ATOMIC, false, false},
                                {TID_STR, false, false}}, TID_I64},
    {"atomic_store_ord", 16, 3, {{TID_ATOMIC, false, false},
                                 {TID_I64, false, false},
                                 {TID_STR, false, false}}, TID_VOID},
    {"atomic_add_ord", 14, 3, {{TID_ATOMIC, false, false},
                               {TID_I64, false, false},
                               {TID_STR, false, false}}, TID_I64},
    {"atomic_cas_ord", 14, 4, {{TID_ATOMIC, false, false},
                               {TID_I64, false, false},
                               {TID_I64, false, false},
                               {TID_STR, false, false}}, TID_I64},
    {"atomic_fence_ord", 16, 1, {{TID_STR, false, false}}, TID_VOID},
    {"atomic_wait", 11, 3, {{TID_ATOMIC, false, false},
                            {TID_I64, false, false},
                            {TID_I64, false, false}}, TID_BOOL},
    {"atomic_wake_one", 15, 1, {{TID_ATOMIC, false, false}}, TID_VOID},
    {"atomic_wake_all", 15, 1, {{TID_ATOMIC, false, false}}, TID_VOID},
    {"await", 5, 1, {{TID_THREAD, false, false}}, TID_VOID},
    {"task_cancel", 11, 1, {{TID_THREAD, true, true}}, TID_BOOL},
    {"task_cancelled", 14, 0, {{0, false, false}}, TID_BOOL},
    {"task_sleep_ms", 13, 1, {{TID_I64, false, false}}, TID_BOOL},
    {"task_set_workers", 16, 1, {{TID_I32, false, false}}, TID_VOID},
    {"thread_yield", 12, 0, {{0, false, false}}, TID_VOID},
    {"clock_now_ms", 12, 0, {{0, false, false}}, TID_I64},
    {"timer_after", 11, 1, {{TID_I64, false, false}}, TID_I64},
    {"timer_expired", 13, 1, {{TID_I64, false, false}}, TID_BOOL},
    {"timer_remaining_ms", 18, 1, {{TID_I64, false, false}}, TID_I64},
    {"timer_wait", 10, 1, {{TID_I64, false, false}}, TID_BOOL},
    {"task_await_timeout", 18, 2, {{TID_THREAD, true, true},
                                   {TID_I64, false, false}}, TID_BOOL},
    {"raw_alloc", 9, 1, {{TID_I64, false, false}}, TID_I64},
    {"raw_free", 8, 1, {{TID_I64, false, false}}, TID_VOID},
    {"ptr_addr", 8, 1, {{TID_I64, false, false}}, TID_U64},
    {"ptr_from_addr", 13, 1, {{TID_U64, false, false}}, TID_I64},
    {"ptr_atomic_load", 15, 1, {{TID_I64, false, false}}, TID_I64},
    {"ptr_atomic_store", 16, 2, {{TID_I64, false, false},
                                 {TID_I64, false, false}}, TID_VOID},
    {"ptr_atomic_cas", 14, 3, {{TID_I64, false, false},
                               {TID_I64, false, false},
                               {TID_I64, false, false}}, TID_I64},
    {"ptr_atomic_add", 14, 2, {{TID_I64, false, false},
                               {TID_I64, false, false}}, TID_I64},
    {"thread_alloc_setup", 18, 0, {{0, false, false}}, TID_VOID},
    {"thread_alloc_reset", 18, 0, {{0, false, false}}, TID_VOID},
    {"thread_alloc_active", 19, 0, {{0, false, false}}, TID_BOOL},
    {"thread_alloc_count", 18, 0, {{0, false, false}}, TID_I64},
    {"thread_alloc_bytes", 18, 0, {{0, false, false}}, TID_I64}
};

#define SEMA_MAX_SCOPES 260u
#define SEMA_MAX_LOOPS 260u
#define SEMA_MAX_DEFERS 260u
#define SEMA_MAX_THREAD_SCOPES 64u
#define SEMA_MAX_AGG 16u
#define SEMA_MAX_VARIANTS 64u

typedef struct ScopeEntry {
    Ident name;
    TypeId type;
    uint32_t slot;
    ConstDecl *cd; /* non-NULL for a block-scope constant */
} ScopeEntry;

typedef struct ScopeSlot {
    Ident name;
    size_t index;
} ScopeSlot;

typedef struct Scope {
    ScopeEntry *entries;
    size_t len;
    size_t cap;
    ScopeSlot *slots;
    size_t slot_cap;
} Scope;

typedef struct TypeVec {
    TypeId *items;
    size_t len;
    size_t cap;
} TypeVec;

#define SEMA_MOVED_WHOLE (1u << 16)
#define BORROW_OWNER_PENDING UINT32_MAX
#define BORROW_SUSPENDED (UINT32_MAX - 1u) /* target of a lifted borrow */

typedef struct U8Vec {
    uint8_t *items;
    size_t len;
    size_t cap;
} U8Vec;

typedef struct U32Vec {
    uint32_t *items;
    size_t len;
    size_t cap;
} U32Vec;

typedef struct NllBlockCtx {
    struct NllBlockCtx *prev;
    size_t nstmts;
    uint32_t *last_use;
    uint8_t *pinned;
    uint32_t cur_stmt;
} NllBlockCtx;

typedef struct BorrowRec {
    uint32_t id;
    uint32_t target_slot;
    bool is_mut;
    bool is_match;
    bool is_lexical;
    uint32_t scope_depth;
    uint32_t owner_slot;
    bool has_owner;
    uint32_t release_after_stmt;
} BorrowRec;

/* Deterministic open-addressing indexes over source declarations and
 * monomorphized instances. They replace linear scans in the typechecking hot
 * path while preserving first-match behavior and declaration order. */
typedef struct NameSlot {
    Ident name;
    void *item;
} NameSlot;

typedef struct NameMap {
    NameSlot *slots;
    size_t cap;
    size_t len;
} NameMap;

typedef struct InstSlot {
    const void *tmpl;
    const TypeId *args;
    size_t nargs;
    FunctionDecl *const *fn_args;
    size_t nfn_args;
    void *item;
} InstSlot;

typedef struct InstMap {
    InstSlot *slots;
    size_t cap;
    size_t len;
} InstMap;

/* A match whose temporary scrutinee holds references, while its arms are being
 * checked. */
typedef struct ActiveMatch {
    uint32_t slot;
    const Expr *scrutinee;
    const struct ActiveMatch *outer;
} ActiveMatch;

/* Interned structural types by content hash; `indexed` types are in the table
 * and later ones are added on the next lookup. */
typedef struct TypeMap {
    TypeId *slots; /* 0 marks an empty slot; builtin types are never stored */
    size_t cap;
    size_t len;
    size_t indexed;
} TypeMap;

/* Every top-level value declaration with one name, in program order. */
typedef struct TopDeclNode {
    const TopItem *item;
    struct TopDeclNode *next;
} TopDeclNode;

/* Implementations filed under 64-bit keys built from a trait or method name
 * and the head of the target type. A bucket holds a superset of the matching
 * implementations in declaration order; callers still run the exact match. */
typedef struct ImplBucket {
    uint64_t key;
    ImplDecl **items;
    size_t len;
    size_t cap;
} ImplBucket;

typedef struct ImplIndex {
    ImplBucket *slots;
    size_t cap;
    size_t len;
} ImplIndex;

/* Reusable per-type marks. Only touched entries are cleared, so one type
 * query costs the types it visits and not the size of the type table. */
typedef struct MarkSet {
    struct MarkSet *next;
    uint8_t *marks;
    size_t cap;
    TypeId *touched;
    size_t ntouched;
    size_t touched_cap;
    bool incomplete; /* the walk met a type that is still being resolved */
} MarkSet;

#define TYPE_CONSTRUCTIBLE 1u

/* Mutable query state shared by predicates that take a const Sema. */
typedef struct SemaScratch {
    MarkSet *free_marks;
    uint16_t *type_memo; /* TM_* bits per type */
    size_t memo_cap;
} SemaScratch;

/* Code that may run again: a loop, or a label with a backward goto up to the
 * end of its block. */
typedef struct CarryRegion {
    size_t outer_slots;
    uint32_t first_borrow;
} CarryRegion;

typedef struct Sema {
    Program *prog;
    const SourceFile *src;
    Arena *arena;
    Diag *diag;
    Scope scopes[SEMA_MAX_SCOPES];
    size_t scope_count;
    TypeVec local_types;
    U32Vec moved;
    U8Vec ref_ext;
    TypeVec slot_scope;
    TypeVec slot_ref_scope;
    TypeVec slot_ref_src; /* 1 + slot whose borrows a match binding shares */
    BorrowRec *borrows;
    size_t nborrows;
    size_t borrows_cap;
    uint32_t next_borrow_id;
    NllBlockCtx *nll_ctx;
    bool cur_fn_has_goto;
    bool nll_collecting_local;
    /* Field read that is only viewed through `&T` for the current call. */
    const Expr *shared_view_field;
    /* Control-flow stacks, saved as a block around a lambda body: loop_limits
     * up to and including defer_top. */
    size_t loop_limits[SEMA_MAX_LOOPS];
    size_t loop_carry[SEMA_MAX_LOOPS];
    Ident loop_labels[SEMA_MAX_LOOPS];
    uint8_t loop_has_label[SEMA_MAX_LOOPS];
    uint32_t loop_ids[SEMA_MAX_LOOPS];
    size_t loop_top;
    uint32_t loop_depth;
    size_t goto_limits[SEMA_MAX_LOOPS];
    size_t goto_top;
    CarryRegion carry[2u * SEMA_MAX_LOOPS];
    size_t carry_top;
    struct {
        size_t cutoff;
        size_t loop_watermark;
    } defers[SEMA_MAX_DEFERS];
    size_t defer_top;
    size_t thread_scope_top;
    size_t scope_cutoff[SEMA_MAX_THREAD_SCOPES];
    uint32_t scope_borrow_depth[SEMA_MAX_THREAD_SCOPES];
    FunctionDecl *cur_fn;
    TypeId cur_ret;
    bool contract_mode;
    bool contract_ensures;
    uint32_t contract_counts[4];
    struct {
        GenericParamDecl *params;
        const TypeId *args;
        size_t n;
    } binds[32];
    size_t nbind;
    size_t inst_depth;
    bool const_mode;
    uint32_t const_depth;
    uint32_t unchecked_depth;
    const Expr *scrutinee; /* `*r` here is checked by the match, not as a move */
    uint32_t ffi_ctx;
    uint32_t local_fn_ctx;
    size_t cur_mod;
    NameMap struct_names;
    NameMap enum_names;
    NameMap func_names;
    NameMap template_names;
    NameMap trait_names;
    NameMap proto_names;
    NameMap const_names;
    NameMap global_names;
    NameMap builtin_names;
    NameMap top_decls; /* TopDeclNode lists */
    TypeMap type_map;
    BuiltinId builtin_ids[BI_COUNT];
    ImplIndex impl_index;
    SemaScratch *scratch;
    uint8_t *type_state; /* TYPE_CONSTRUCTIBLE for scanned types */
    size_t type_state_cap;
    size_t types_scanned;
    bool types_resolved; /* all declared fields and payloads are resolved */
    TraitDecl *cur_trait;
    ImplDecl *cur_impl;
    size_t assoc_depth;
    TraitDecl *builtin_send;
    TraitDecl *builtin_share;
    TraitDecl *builtin_copy;
    const struct ActiveMatch *active_matches;
    InstMap struct_insts;
    InstMap enum_insts;
    InstMap func_insts;
    DiagCode const_error; /* DIAG_NONE => E0352; E0358 for global initializers */
    bool in_global_init;
    bool has_spawn;
    struct EffectCalls *effect_calls; /* records calls when set */
    bool has_drop; /* any `drop` declaration in the program */
    bool has_box;  /* any recursive boxed aggregate in the program */
    uint32_t allow_global_borrow_init; /* UINT32_MAX unless validating a reference global */
    FunctionDecl *pending_init_fn;
    uint32_t lambda_seq;
} Sema;

typedef struct ConstValue {
    ConstKind kind;
    TypeId type;
    uint64_t bits;
    bool b;
    const uint8_t *str;
    size_t str_len;
} ConstValue;

typedef enum STypeKind {
    SK_REAL = 0,
    SK_INTLIT,
    SK_FLOATLIT,
    SK_UNTYPED,
    SK_UNTYPED_FLOAT
} STypeKind;

typedef struct SType {
    STypeKind kind;
    TypeId type;
    bool lit_neg;
    uint64_t lit_mag;
    size_t lit_pos;
    const uint8_t *flit_text;
    size_t flit_len;
    bool flit_neg;
} SType;

static bool ident_eq(Ident a, Ident b) {
    return a.len == b.len && memcmp(a.data, b.data, a.len) == 0;
}

static bool ident_eq_cstr(Ident a, const char *s, size_t n) {
    return a.len == n && memcmp(a.data, s, n) == 0;
}

static uint64_t ident_hash(Ident name) {
    uint64_t h = UINT64_C(1469598103934665603);
    size_t i;
    for (i = 0; i < name.len; i++) {
        h ^= (uint64_t)(uint8_t)name.data[i];
        h *= UINT64_C(1099511628211);
    }
    h ^= (uint64_t)name.len;
    h *= UINT64_C(1099511628211);
    return h;
}

static uint64_t inst_hash(const void *tmpl, const TypeId *args, size_t nargs,
                          FunctionDecl *const *fn_args, size_t nfn_args) {
    uint64_t h = UINT64_C(1469598103934665603);
    size_t i;
    h ^= (uint64_t)(uintptr_t)tmpl;
    h *= UINT64_C(1099511628211);
    h ^= (uint64_t)nargs;
    h *= UINT64_C(1099511628211);
    for (i = 0; i < nargs; i++) {
        h ^= (uint64_t)args[i];
        h *= UINT64_C(1099511628211);
    }
    h ^= (uint64_t)nfn_args;
    h *= UINT64_C(1099511628211);
    for (i = 0; i < nfn_args; i++) {
        h ^= (uint64_t)(uintptr_t)fn_args[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

static void name_map_grow(Sema *s, NameMap *m) {
    size_t new_cap = m->cap == 0 ? 16u : m->cap * 2u;
    NameSlot *fresh;
    size_t i;
    size_t mask;
    if (new_cap < m->cap || new_cap > SIZE_MAX / sizeof(NameSlot)) {
        internal_error_fatal("symbol table capacity overflow");
    }
    fresh = (NameSlot *)arena_alloc(s->arena, new_cap * sizeof(NameSlot));
    mask = new_cap - 1u;
    for (i = 0; i < m->cap; i++) {
        size_t j;
        if (m->slots[i].item == NULL) {
            continue;
        }
        j = (size_t)ident_hash(m->slots[i].name) & mask;
        while (fresh[j].item != NULL) {
            j = (j + 1u) & mask;
        }
        fresh[j] = m->slots[i];
    }
    m->slots = fresh;
    m->cap = new_cap;
}

/* Inserts the first declaration for a name; later duplicates keep the
 * original first-match lookup semantics. */
static void name_map_insert(Sema *s, NameMap *m, Ident name, void *item) {
    size_t mask;
    size_t i;
    if (m->cap == 0 || (m->len + 1u) * 2u > m->cap) {
        name_map_grow(s, m);
    }
    mask = m->cap - 1u;
    i = (size_t)ident_hash(name) & mask;
    while (m->slots[i].item != NULL) {
        if (ident_eq(m->slots[i].name, name)) {
            return;
        }
        i = (i + 1u) & mask;
    }
    m->slots[i].name = name;
    m->slots[i].item = item;
    m->len++;
}

static void *name_map_get(const NameMap *m, Ident name) {
    size_t mask;
    size_t i;
    if (m->cap == 0) {
        return NULL;
    }
    mask = m->cap - 1u;
    i = (size_t)ident_hash(name) & mask;
    while (m->slots[i].item != NULL) {
        if (ident_eq(m->slots[i].name, name)) {
            return m->slots[i].item;
        }
        i = (i + 1u) & mask;
    }
    return NULL;
}

static size_t sema_module_of_offset(const Sema *s, size_t offset) {
    const SourceMap *map = s->prog->srcmap;
    size_t lo = 0;
    size_t hi;
    if (map == NULL || map->nmods == 0) {
        return 0;
    }
    /* Module bases ascend; find the last module starting at or before it. */
    hi = map->nmods;
    while (hi - lo > 1u) {
        size_t mid = lo + (hi - lo) / 2u;
        if (map->mods[mid].base <= offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    if (offset >= map->mods[lo].base &&
        offset < map->mods[lo].base + map->mods[lo].src->len) {
        return lo;
    }
    return map->nmods - 1u;
}

static void sema_set_mod(Sema *s, size_t offset) {
    s->cur_mod = sema_module_of_offset(s, offset);
}

static bool decl_visible_from(const Sema *s, size_t decl_offset, bool is_pub) {
    if (is_pub) {
        return true;
    }
    return sema_module_of_offset(s, decl_offset) == s->cur_mod;
}

static bool require_visible(Sema *s, size_t decl_offset, bool is_pub,
                            size_t ref_off) {
    if (decl_visible_from(s, decl_offset, is_pub)) {
        return true;
    }
    diag_set(s->diag, E0371, ref_off,
             "module-private declaration is not visible outside its module");
    return false;
}

/* A struct with a `pub` field is sealed: other modules may read its marked
 * fields and nothing else, so its invariants cannot be broken from outside. */
static bool struct_is_foreign_sealed(const Sema *s, const StructDecl *sd) {
    return sd->is_sealed && !decl_visible_from(s, sd->name_offset, false);
}

static bool require_field_access(Sema *s, const StructDecl *sd, size_t field,
                                 bool writes, size_t ref_off) {
    if (!struct_is_foreign_sealed(s, sd)) {
        return true;
    }
    if (!sd->fields[field].is_pub) {
        diag_set(s->diag, E0371, ref_off,
                 "field is private to the module that defines its struct");
        return false;
    }
    if (writes) {
        diag_set(s->diag, E0371, ref_off,
                 "a sealed struct can only be modified in its defining module");
        return false;
    }
    return true;
}

static void inst_map_grow(Sema *s, InstMap *m) {
    size_t new_cap = m->cap == 0 ? 16u : m->cap * 2u;
    InstSlot *fresh;
    size_t i;
    size_t mask;
    if (new_cap < m->cap || new_cap > SIZE_MAX / sizeof(InstSlot)) {
        internal_error_fatal("instantiation table capacity overflow");
    }
    fresh = (InstSlot *)arena_alloc(s->arena, new_cap * sizeof(InstSlot));
    mask = new_cap - 1u;
    for (i = 0; i < m->cap; i++) {
        size_t j;
        if (m->slots[i].item == NULL) {
            continue;
        }
        j = (size_t)inst_hash(m->slots[i].tmpl, m->slots[i].args,
                              m->slots[i].nargs, m->slots[i].fn_args,
                              m->slots[i].nfn_args) &
            mask;
        while (fresh[j].item != NULL) {
            j = (j + 1u) & mask;
        }
        fresh[j] = m->slots[i];
    }
    m->slots = fresh;
    m->cap = new_cap;
}

static bool inst_slot_matches(const InstSlot *slot, const void *tmpl,
                              const TypeId *args, size_t nargs,
                              FunctionDecl *const *fn_args, size_t nfn_args) {
    size_t i;
    if (slot->tmpl != tmpl || slot->nargs != nargs ||
        slot->nfn_args != nfn_args) {
        return false;
    }
    if (nargs != 0 &&
        memcmp(slot->args, args, nargs * sizeof(TypeId)) != 0) {
        return false;
    }
    for (i = 0; i < nfn_args; i++) {
        if (slot->fn_args[i] != fn_args[i]) {
            return false;
        }
    }
    return true;
}

static void inst_map_insert(Sema *s, InstMap *m, const void *tmpl,
                            const TypeId *args, size_t nargs,
                            FunctionDecl *const *fn_args, size_t nfn_args,
                            void *item) {
    size_t mask;
    size_t i;
    if (m->cap == 0 || (m->len + 1u) * 2u > m->cap) {
        inst_map_grow(s, m);
    }
    mask = m->cap - 1u;
    i = (size_t)inst_hash(tmpl, args, nargs, fn_args, nfn_args) & mask;
    while (m->slots[i].item != NULL) {
        InstSlot *slot = &m->slots[i];
        if (inst_slot_matches(slot, tmpl, args, nargs, fn_args, nfn_args)) {
            return;
        }
        i = (i + 1u) & mask;
    }
    m->slots[i].tmpl = tmpl;
    m->slots[i].args = args;
    m->slots[i].nargs = nargs;
    m->slots[i].fn_args = fn_args;
    m->slots[i].nfn_args = nfn_args;
    m->slots[i].item = item;
    m->len++;
}

static void *inst_map_get(const InstMap *m, const void *tmpl,
                          const TypeId *args, size_t nargs,
                          FunctionDecl *const *fn_args, size_t nfn_args) {
    size_t mask;
    size_t i;
    if (m->cap == 0) {
        return NULL;
    }
    mask = m->cap - 1u;
    i = (size_t)inst_hash(tmpl, args, nargs, fn_args, nfn_args) & mask;
    while (m->slots[i].item != NULL) {
        InstSlot *slot = &m->slots[i];
        if (inst_slot_matches(slot, tmpl, args, nargs, fn_args, nfn_args)) {
            return slot->item;
        }
        i = (i + 1u) & mask;
    }
    return NULL;
}

static uint64_t hash_mix(uint64_t h, uint64_t v) {
    h ^= v;
    h *= UINT64_C(0x9E3779B97F4A7C15);
    return h ^ (h >> 32);
}

/* Content hash of an interned type; UINT64_MAX for kinds that are found
 * through declarations instead. */
static bool type_content_hash(const TypeDef *td, uint64_t *out) {
    uint64_t h = hash_mix(UINT64_C(0x51ED270B), (uint64_t)td->kind);
    size_t i;
    switch (td->kind) {
    case TY_REF_SHARED:
    case TY_REF_MUT:
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
    case TY_PTR:
    case TY_PTR_MUT:
    case TY_CHAN:
    case TY_MUTEX:
    case TY_ATOMIC:
        h = hash_mix(h, td->base);
        break;
    case TY_ARRAY:
        h = hash_mix(hash_mix(h, td->base), td->array_len);
        break;
    case TY_FN:
    case TY_FN_PTR:
        h = hash_mix(h, td->kind == TY_FN ? td->fn_ret : td->base);
        for (i = 0; i < td->nfn_params; i++) {
            h = hash_mix(h, td->fn_params[i]);
        }
        break;
    case TY_CTOR:
        h = hash_mix(h, td->ctor_arity);
        h = hash_mix(h, td->st != NULL ? (uint64_t)(uintptr_t)td->st
                                       : (uint64_t)(uintptr_t)td->en);
        break;
    default:
        return false;
    }
    *out = h;
    return true;
}

static bool type_content_equal(const TypeDef *a, const TypeDef *b) {
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case TY_ARRAY:
        return a->base == b->base && a->array_len == b->array_len;
    case TY_FN:
    case TY_FN_PTR:
        return (a->kind == TY_FN ? a->fn_ret == b->fn_ret
                                 : a->base == b->base) &&
               a->nfn_params == b->nfn_params &&
               (a->nfn_params == 0 ||
                memcmp(a->fn_params, b->fn_params,
                       a->nfn_params * sizeof(TypeId)) == 0);
    case TY_CTOR:
        return a->ctor_arity == b->ctor_arity && a->st == b->st &&
               a->en == b->en;
    default:
        return a->base == b->base;
    }
}

static void type_map_grow(Sema *s) {
    TypeMap *m = &s->type_map;
    size_t cap = m->cap == 0 ? 64u : m->cap * 2u;
    TypeId *fresh = (TypeId *)arena_alloc(s->arena, cap * sizeof(TypeId));
    TypeId *old = m->slots;
    size_t old_cap = m->cap;
    size_t i;
    if (cap < m->cap) {
        internal_error_fatal("type table capacity overflow");
    }
    memset(fresh, 0, cap * sizeof(TypeId));
    m->slots = fresh;
    m->cap = cap;
    for (i = 0; i < old_cap; i++) {
        uint64_t h = 0;
        size_t j;
        if (old[i] == 0u ||
            !type_content_hash(&s->prog->types[old[i]], &h)) {
            continue;
        }
        j = (size_t)h & (cap - 1u);
        while (fresh[j] != 0u) {
            j = (j + 1u) & (cap - 1u);
        }
        fresh[j] = old[i];
    }
}

/* Finds the interned type equal to `want`, or TID_INVALID. */
static TypeId type_map_find(Sema *s, const TypeDef *want) {
    TypeMap *m = &s->type_map;
    uint64_t h = 0;
    size_t j;
    if (m->indexed < AEGIR_BUILTIN_TYPE_COUNT) {
        m->indexed = AEGIR_BUILTIN_TYPE_COUNT;
    }
    for (; m->indexed < s->prog->ntypes; m->indexed++) {
        const TypeDef *td = &s->prog->types[m->indexed];
        if (!type_content_hash(td, &h)) {
            continue;
        }
        if ((m->len + 1u) * 2u > m->cap) {
            type_map_grow(s);
        }
        j = (size_t)h & (m->cap - 1u);
        while (m->slots[j] != 0u &&
               !type_content_equal(&s->prog->types[m->slots[j]], td)) {
            j = (j + 1u) & (m->cap - 1u);
        }
        if (m->slots[j] == 0u) {
            m->slots[j] = (TypeId)m->indexed;
            m->len++;
        }
    }
    if (m->cap == 0 || !type_content_hash(want, &h)) {
        return TID_INVALID;
    }
    j = (size_t)h & (m->cap - 1u);
    while (m->slots[j] != 0u) {
        if (type_content_equal(&s->prog->types[m->slots[j]], want)) {
            return m->slots[j];
        }
        j = (j + 1u) & (m->cap - 1u);
    }
    return TID_INVALID;
}

static TypeId type_map_find_base(Sema *s, TypeKind kind, TypeId base,
                                 uint32_t array_len) {
    TypeDef want;
    memset(&want, 0, sizeof(want));
    want.kind = kind;
    want.base = base;
    want.array_len = array_len;
    return type_map_find(s, &want);
}

static DiagCode const_error_code(const Sema *s) {
    return s->const_error != DIAG_NONE ? s->const_error : E0352;
}

static const TypeDef *type_def(const Sema *s, TypeId id) {
    if ((size_t)id >= s->prog->ntypes) {
        internal_error_fatal("type id out of range");
    }
    return &s->prog->types[id];
}

static TypeKind type_kind(const Sema *s, TypeId id) {
    return type_def(s, id)->kind;
}

static MarkSet *marks_begin(const Sema *s) {
    MarkSet *m = s->scratch->free_marks;
    if (m != NULL) {
        s->scratch->free_marks = m->next;
    } else {
        m = (MarkSet *)calloc(1u, sizeof(MarkSet));
        if (m == NULL) {
            internal_error_fatal("out of memory checking types");
        }
    }
    if (m->cap < s->prog->ntypes) {
        size_t cap = s->prog->ntypes + s->prog->ntypes / 2u + 64u;
        uint8_t *fresh = (uint8_t *)realloc(m->marks, cap);
        if (fresh == NULL) {
            internal_error_fatal("out of memory checking types");
        }
        memset(fresh + m->cap, 0, cap - m->cap);
        m->marks = fresh;
        m->cap = cap;
    }
    m->incomplete = false;
    m->next = NULL;
    return m;
}

static void marks_set(MarkSet *m, TypeId id, uint8_t value) {
    if (m->marks[id] == 0u) {
        if (m->ntouched == m->touched_cap) {
            size_t cap = m->touched_cap == 0 ? 64u : m->touched_cap * 2u;
            TypeId *fresh = (TypeId *)realloc(m->touched,
                                              cap * sizeof(TypeId));
            if (fresh == NULL) {
                internal_error_fatal("out of memory checking types");
            }
            m->touched = fresh;
            m->touched_cap = cap;
        }
        m->touched[m->ntouched++] = id;
    }
    m->marks[id] = value;
}

static void marks_end(const Sema *s, MarkSet *m) {
    size_t i;
    for (i = 0; i < m->ntouched; i++) {
        m->marks[m->touched[i]] = 0u;
    }
    m->ntouched = 0;
    m->next = s->scratch->free_marks;
    s->scratch->free_marks = m;
}

static void scratch_free(SemaScratch *scratch) {
    while (scratch->free_marks != NULL) {
        MarkSet *m = scratch->free_marks;
        scratch->free_marks = m->next;
        free(m->marks);
        free(m->touched);
        free(m);
    }
    free(scratch->type_memo);
}

/* Remembered answers of reachability queries over the type graph. A type only
 * ever gains content, so `yes` is final at once and `no` is final when the
 * walk met no type that is still being resolved. */
#define TM_REF 1u
#define TM_MUT_REF 4u
#define TM_DROP 16u
#define TM_BOX 64u
#define TM_STR 256u
#define TM_YES 1u /* TM_x: known yes; TM_x << 1: known no */
#define TM_NO 2u

static uint8_t type_memo_get(const Sema *s, TypeId id, uint16_t which) {
    const SemaScratch *sc = s->scratch;
    if ((size_t)id >= sc->memo_cap) {
        return 0u;
    }
    return (uint8_t)((sc->type_memo[id] / which) & 3u);
}

static void type_memo_put(const Sema *s, TypeId id, uint16_t which,
                          uint8_t answer) {
    SemaScratch *sc = s->scratch;
    if ((size_t)id >= sc->memo_cap) {
        size_t cap = s->prog->ntypes + s->prog->ntypes / 2u + 64u;
        uint16_t *fresh = (uint16_t *)realloc(sc->type_memo,
                                              cap * sizeof(uint16_t));
        if (fresh == NULL) {
            internal_error_fatal("out of memory checking types");
        }
        memset(fresh + sc->memo_cap, 0,
               (cap - sc->memo_cap) * sizeof(uint16_t));
        sc->type_memo = fresh;
        sc->memo_cap = cap;
    }
    sc->type_memo[id] = (uint16_t)(sc->type_memo[id] |
                                   (uint16_t)(which * answer));
}

/* Record a finished walk: the root's `yes`, or `no` for all visited types. */
static void type_memo_finish(const Sema *s, const MarkSet *m, TypeId root,
                             uint16_t which, bool yes) {
    size_t i;
    if (yes) {
        type_memo_put(s, root, which, TM_YES);
    } else if (!m->incomplete) {
        for (i = 0; i < m->ntouched; i++) {
            type_memo_put(s, m->touched[i], which, TM_NO);
        }
    }
}

static bool type_is_integer_id(const Sema *s, TypeId id) {
    return typekind_is_integer(type_kind(s, id));
}

static bool type_is_float_id(const Sema *s, TypeId id) {
    return typekind_is_float(type_kind(s, id));
}

static bool type_is_numeric_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    return typekind_is_integer(k) || typekind_is_float(k);
}

static bool type_is_ref_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    return k == TY_REF_SHARED || k == TY_REF_MUT;
}

static bool type_is_ref_mut_id(const Sema *s, TypeId id) {
    return type_kind(s, id) == TY_REF_MUT;
}

static bool type_is_slice_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    return k == TY_SLICE_SHARED || k == TY_SLICE_MUT;
}

static bool type_is_slice_mut_id(const Sema *s, TypeId id) {
    return type_kind(s, id) == TY_SLICE_MUT;
}

/*
 * True when a reference or slice variable of type `have` may be passed where a
 * parameter expects `want`: the same type, or a mutable view reborrowed as
 * shared for the call (§07.2).
 */
static bool view_arg_matches(const Sema *s, TypeId have, TypeId want) {
    return have == want ||
           (typekind_is_shared_reborrow(type_kind(s, have),
                                        type_kind(s, want)) &&
            s->prog->types[have].base == s->prog->types[want].base);
}

static void set_real(Expr *e, TypeId t);

/* Record the parameter type of a checked view argument and its reborrow. */
static void set_view_arg(Expr *arg, TypeId have, TypeId want) {
    arg->shared_view = have == want ? 0u : (uint32_t)want;
    set_real(arg, want);
}

static bool type_is_ptr_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    return k == TY_PTR || k == TY_PTR_MUT;
}

static bool type_is_ptr_mut_id(const Sema *s, TypeId id) {
    return type_kind(s, id) == TY_PTR_MUT;
}

static bool type_is_fn_ptr_id(const Sema *s, TypeId id) {
    return type_kind(s, id) == TY_FN_PTR;
}

static bool type_needs_ffi_unchecked_depth(const Sema *s, TypeId id,
                                           MarkSet *visiting) {
    TypeKind k;
    const TypeDef *td;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    td = &s->prog->types[id];
    k = td->kind;
    if (k == TY_PTR || k == TY_PTR_MUT || k == TY_REF_SHARED ||
        k == TY_REF_MUT || k == TY_SLICE_SHARED || k == TY_SLICE_MUT ||
        k == TY_STR || k == TY_FN_PTR) {
        return true;
    }
    if (k == TY_STRUCT) {
        const StructDecl *sd = td->st;
        if (sd == NULL || (sd->nfields > 0 && sd->fields == NULL) ||
            visiting->marks[id] != 0u) {
            return false;
        }
        marks_set(visiting, id, 1u);
        for (i = 0; i < sd->nfields; i++) {
            if (type_needs_ffi_unchecked_depth(
                    s, sd->fields[i].type.resolved, visiting)) {
                return true;
            }
        }
        return false;
    }
    if (k == TY_ARRAY) {
        return type_needs_ffi_unchecked_depth(s, td->base, visiting);
    }
    return false;
}

static bool type_needs_ffi_unchecked(const Sema *s, TypeId id) {
    MarkSet *visiting;
    bool out;
    if (s == NULL || s->prog == NULL || id == TID_INVALID ||
        (size_t)id >= s->prog->ntypes) {
        return false;
    }
    visiting = marks_begin(s);
    out = type_needs_ffi_unchecked_depth(s, id, visiting);
    marks_end(s, visiting);
    return out;
}

static bool type_is_fn_id(const Sema *s, TypeId id) {
    return type_kind(s, id) == TY_FN;
}

/* Function values are Send, so a closure cannot carry a buf, which is not. */
static bool type_is_capture_ok(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    return (typekind_is_copy_value(k) && k != TY_BUF) || k == TY_FN;
}

static bool type_is_fn_param_ok(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    if (k == TY_VOID || k == TY_REF_SHARED || k == TY_REF_MUT ||
        k == TY_SLICE_SHARED || k == TY_SLICE_MUT || k == TY_PTR ||
        k == TY_PTR_MUT || k == TY_THREAD) {
        return false;
    }
    return true;
}

static bool type_is_ref_like_id(const Sema *s, TypeId id) {
    return type_is_ref_id(s, id) || type_is_slice_id(s, id);
}

static bool type_is_mutable_view_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    return k == TY_REF_MUT || k == TY_SLICE_MUT;
}

static Expr *unwrap_group_expr(Expr *e) {
    while (e != NULL && e->kind == EX_GROUP) {
        e = e->u.group.inner;
    }
    return e;
}

static bool ref_slot_external(const Sema *s, uint32_t slot) {
    if ((size_t)slot >= s->ref_ext.len) {
        return false;
    }
    return s->ref_ext.items[slot] != 0;
}

static void set_ref_slot_external(Sema *s, uint32_t slot, bool external) {
    if ((size_t)slot >= s->ref_ext.len) {
        internal_error_fatal("bad local slot for reference origin");
    }
    s->ref_ext.items[slot] = external ? 1u : 0u;
}

static bool type_is_copy_id(const Sema *s, TypeId id) {
    TypeKind k = type_kind(s, id);
    if (typekind_is_copy_value(k)) {
        return true;
    }
    if (k == TY_REF_SHARED || k == TY_REF_MUT ||
        k == TY_SLICE_SHARED || k == TY_SLICE_MUT ||
        k == TY_PTR || k == TY_PTR_MUT || k == TY_FN_PTR || k == TY_FN) {
        return true;
    }
    if (k == TY_ARRAY) {
        TypeId elem = type_def(s, id)->base;
        return typekind_is_copy_value(type_kind(s, elem));
    }
    return false;
}

static bool sema_defer_check_ref(Sema *s, uint32_t slot, TypeId ty,
                                 size_t offset) {
    if (s->defer_top == 0) {
        return true;
    }
    if ((size_t)slot >= s->defers[0].cutoff || type_is_copy_id(s, ty)) {
        return true;
    }
    diag_set(s->diag, E0357, offset,
             "defer body cannot reference a non-Copy outer variable");
    return false;
}

/* ------------------------------------------------------------------ */
/* Implementation index                                               */
/* ------------------------------------------------------------------ */

typedef enum ImplKeyKind {
    IK_TRAIT = 1,       /* trait, target head, first trait argument head */
    IK_TRAIT_ALL,       /* trait */
    IK_INHERENT,        /* method name, target head */
    IK_INHERENT_ALL,    /* method name */
    IK_TRAIT_METHOD,    /* method name, target head */
    IK_ASSOC,           /* associated type name, target head */
    IK_MARKER           /* target head of a Send/Share implementation */
} ImplKeyKind;

/* Head of a type that a type parameter can stand for. */
#define HEAD_ANY UINT64_C(1)
#define HEAD_NONE UINT64_C(2)

#define IMPL_ITER_MAX 4u

/* Merges buckets in declaration order. */
typedef struct ImplIter {
    const ImplBucket *lists[IMPL_ITER_MAX];
    size_t pos[IMPL_ITER_MAX];
    size_t n;
} ImplIter;

static int generic_param_index(GenericParamDecl *params, size_t n,
                               Ident name);
static bool type_decl_lookup(const Sema *s, Ident name, StructDecl **out_s,
                             EnumDecl **out_e, bool *out_is_struct);

static uint64_t head_of_decl(const void *decl) {
    return hash_mix(UINT64_C(0xDEC1), (uint64_t)(uintptr_t)decl);
}

static uint64_t head_of_builtin(TypeId id) {
    return hash_mix(UINT64_C(0xB171), (uint64_t)id);
}

/* Outermost shape of a written type; HEAD_ANY when a type parameter or a form
 * the index does not model decides it. */
static uint64_t head_of_typeref(const Sema *s, const ImplDecl *impl,
                                const TypeRef *tr) {
    uint64_t head;
    if (tr->is_projection || tr->is_slice || tr->is_ptr || tr->is_fn ||
        (tr->is_ref && tr->is_array)) {
        return HEAD_ANY;
    }
    if (tr->is_named) {
        StructDecl *sd = NULL;
        EnumDecl *ed = NULL;
        bool is_struct = false;
        if (generic_param_index(impl->type_params, impl->ntype_params,
                                tr->name) >= 0) {
            return HEAD_ANY;
        }
        if (ident_eq_cstr(tr->name, "Thread", 6)) {
            head = head_of_builtin(TID_THREAD);
        } else if (ident_eq_cstr(tr->name, "buf", 3)) {
            head = head_of_builtin(TID_BUF);
        } else if (type_decl_lookup(s, tr->name, &sd, &ed, &is_struct)) {
            head = head_of_decl(is_struct ? (const void *)sd
                                          : (const void *)ed);
        } else {
            return HEAD_ANY;
        }
    } else if (tr->ntype_args != 0) {
        return HEAD_ANY;
    } else {
        head = head_of_builtin((TypeId)tr->builtin);
    }
    if (tr->is_ref) {
        head = hash_mix(head, tr->ref_mut ? (uint64_t)TY_REF_MUT
                                          : (uint64_t)TY_REF_SHARED);
    } else if (tr->is_array) {
        head = hash_mix(hash_mix(head, (uint64_t)TY_ARRAY), tr->array_len);
    }
    return head;
}

static uint64_t head_of_type(const Sema *s, TypeId id) {
    const TypeDef *td;
    if ((size_t)id >= s->prog->ntypes) {
        return HEAD_NONE;
    }
    if (id < AEGIR_BUILTIN_TYPE_COUNT) {
        return head_of_builtin(id);
    }
    td = &s->prog->types[id];
    switch (td->kind) {
    case TY_STRUCT:
        return td->st == NULL ? HEAD_NONE
                              : head_of_decl(td->st->origin != NULL
                                                 ? td->st->origin : td->st);
    case TY_ENUM:
        return td->en == NULL ? HEAD_NONE
                              : head_of_decl(td->en->origin != NULL
                                                 ? td->en->origin : td->en);
    case TY_CTOR:
        return head_of_decl(td->st != NULL ? (const void *)td->st
                                           : (const void *)td->en);
    case TY_REF_SHARED:
    case TY_REF_MUT:
        return hash_mix(head_of_type(s, td->base), (uint64_t)td->kind);
    case TY_ARRAY:
        return hash_mix(hash_mix(head_of_type(s, td->base),
                                 (uint64_t)TY_ARRAY),
                        td->array_len);
    default:
        return HEAD_NONE;
    }
}

static uint64_t impl_key(ImplKeyKind kind, uint64_t subject, uint64_t head,
                         uint64_t arg) {
    uint64_t h = hash_mix(hash_mix((uint64_t)kind, subject), head);
    h = hash_mix(h, arg);
    return h == 0u ? 1u : h;
}

static ImplBucket *impl_bucket_slot(const ImplIndex *ix, uint64_t key) {
    size_t i = (size_t)key & (ix->cap - 1u);
    while (ix->slots[i].key != 0u && ix->slots[i].key != key) {
        i = (i + 1u) & (ix->cap - 1u);
    }
    return &ix->slots[i];
}

static void impl_index_add(Sema *s, uint64_t key, ImplDecl *impl) {
    ImplIndex *ix = &s->impl_index;
    ImplBucket *b;
    if ((ix->len + 1u) * 2u > ix->cap) {
        ImplIndex grown;
        size_t i;
        grown.cap = ix->cap == 0 ? 64u : ix->cap * 2u;
        grown.len = ix->len;
        grown.slots = (ImplBucket *)arena_alloc(
            s->arena, grown.cap * sizeof(ImplBucket));
        memset(grown.slots, 0, grown.cap * sizeof(ImplBucket));
        for (i = 0; i < ix->cap; i++) {
            if (ix->slots[i].key != 0u) {
                *impl_bucket_slot(&grown, ix->slots[i].key) = ix->slots[i];
            }
        }
        *ix = grown;
    }
    b = impl_bucket_slot(ix, key);
    if (b->key == 0u) {
        b->key = key;
        ix->len++;
    }
    if (b->len > 0 && b->items[b->len - 1u] == impl) {
        return;
    }
    if (b->len == b->cap) {
        size_t cap = b->cap == 0 ? 2u : b->cap * 2u;
        b->items = (ImplDecl **)arena_grow(s->arena, b->items, b->len, cap,
                                           sizeof(ImplDecl *));
        b->cap = cap;
    }
    b->items[b->len++] = impl;
}

static uint64_t ptr_key(const void *p) {
    return (uint64_t)(uintptr_t)p;
}

static uint64_t impl_arg_head(const Sema *s, const ImplDecl *impl) {
    return impl->ntrait_args == 0
               ? HEAD_ANY : head_of_typeref(s, impl, &impl->trait_args[0]);
}

/* File an implementation once its trait is known. */
static void impl_index_trait(Sema *s, ImplDecl *impl) {
    const TraitDecl *td = impl->trait;
    uint64_t head = head_of_typeref(s, impl, &impl->target);
    size_t i;
    impl_index_add(s, impl_key(IK_TRAIT, ptr_key(td), head,
                               impl_arg_head(s, impl)), impl);
    impl_index_add(s, impl_key(IK_TRAIT_ALL, ptr_key(td), 0, 0), impl);
    for (i = 0; i < td->nmethods; i++) {
        impl_index_add(s, impl_key(IK_TRAIT_METHOD,
                                   ident_hash(td->methods[i]->name), head, 0),
                       impl);
    }
    for (i = 0; i < impl->nassoc_bindings; i++) {
        impl_index_add(s, impl_key(IK_ASSOC,
                                   ident_hash(impl->assoc_bindings[i].name),
                                   head, 0),
                       impl);
    }
}

static void impl_index_inherent(Sema *s, ImplDecl *impl) {
    uint64_t head = head_of_typeref(s, impl, &impl->target);
    size_t i;
    for (i = 0; i < impl->nmethods; i++) {
        uint64_t name = ident_hash(impl->methods[i]->name);
        impl_index_add(s, impl_key(IK_INHERENT, name, head, 0), impl);
        impl_index_add(s, impl_key(IK_INHERENT_ALL, name, 0, 0), impl);
    }
}

static void impl_iter_add(const Sema *s, ImplIter *it, uint64_t key) {
    const ImplBucket *b;
    if (s->impl_index.cap == 0) {
        return;
    }
    b = impl_bucket_slot(&s->impl_index, key);
    if (b->key != 0u && b->len > 0) {
        it->lists[it->n] = b;
        it->pos[it->n] = 0;
        it->n++;
    }
}

static ImplDecl *impl_iter_next(ImplIter *it) {
    ImplDecl *best = NULL;
    size_t i;
    for (i = 0; i < it->n; i++) {
        if (it->pos[i] < it->lists[i]->len) {
            ImplDecl *cand = it->lists[i]->items[it->pos[i]];
            if (best == NULL || cand->index < best->index) {
                best = cand;
            }
        }
    }
    for (i = 0; best != NULL && i < it->n; i++) {
        if (it->pos[i] < it->lists[i]->len &&
            it->lists[i]->items[it->pos[i]] == best) {
            it->pos[i]++;
        }
    }
    return best;
}

/* Implementations found by a name or trait whose target can match `head`. */
static void impl_iter_head(const Sema *s, ImplIter *it, ImplKeyKind kind,
                           uint64_t subject, uint64_t head) {
    it->n = 0;
    impl_iter_add(s, it, impl_key(kind, subject, head, 0));
    impl_iter_add(s, it, impl_key(kind, subject, HEAD_ANY, 0));
}

static void impl_iter_marker(const Sema *s, ImplIter *it, TypeId ty) {
    impl_iter_head(s, it, IK_MARKER, 0, head_of_type(s, ty));
}

static void impl_iter_method(const Sema *s, ImplIter *it, bool inherent,
                             Ident method, TypeId ty) {
    impl_iter_head(s, it, inherent ? IK_INHERENT : IK_TRAIT_METHOD,
                   ident_hash(method), head_of_type(s, ty));
    if (!inherent && type_kind(s, ty) == TY_REF_SHARED) {
        /* A `&Self` method is found through the referent's type. */
        impl_iter_add(s, it, impl_key(IK_TRAIT_METHOD, ident_hash(method),
                                      head_of_type(s, type_def(s, ty)->base),
                                      0));
    }
}

static void impl_iter_trait_heads(const Sema *s, ImplIter *it,
                                  const TraitDecl *td, uint64_t head,
                                  uint64_t arg) {
    uint64_t subject = ptr_key(td);
    it->n = 0;
    if (head == HEAD_ANY || (arg == HEAD_ANY && td->ntype_params > 0)) {
        impl_iter_add(s, it, impl_key(IK_TRAIT_ALL, subject, 0, 0));
        return;
    }
    impl_iter_add(s, it, impl_key(IK_TRAIT, subject, head, arg));
    impl_iter_add(s, it, impl_key(IK_TRAIT, subject, HEAD_ANY, arg));
    if (arg != HEAD_ANY) {
        impl_iter_add(s, it, impl_key(IK_TRAIT, subject, head, HEAD_ANY));
        impl_iter_add(s, it, impl_key(IK_TRAIT, subject, HEAD_ANY, HEAD_ANY));
    }
}

/* Implementations of `td` that can match a concrete type and arguments. */
static void impl_iter_trait(const Sema *s, ImplIter *it, const TraitDecl *td,
                            TypeId ty, const TypeId *args, size_t nargs) {
    impl_iter_trait_heads(s, it, td, head_of_type(s, ty),
                          nargs == 0 ? HEAD_ANY : head_of_type(s, args[0]));
}

/* Implementations of `td` whose target can overlap `impl`'s. */
static void impl_iter_trait_tr(const Sema *s, ImplIter *it,
                               const TraitDecl *td, const ImplDecl *impl) {
    impl_iter_trait_heads(s, it, td, head_of_typeref(s, impl, &impl->target),
                          impl_arg_head(s, impl));
}

static void impl_iter_inherent_tr(const Sema *s, ImplIter *it, Ident method,
                                  const ImplDecl *impl) {
    uint64_t head = head_of_typeref(s, impl, &impl->target);
    if (head == HEAD_ANY) {
        it->n = 0;
        impl_iter_add(s, it, impl_key(IK_INHERENT_ALL, ident_hash(method),
                                      0, 0));
        return;
    }
    impl_iter_head(s, it, IK_INHERENT, ident_hash(method), head);
}

static TraitDecl *trait_lookup_name(const Sema *s, Ident name);
static bool match_impl_target_concrete(const Sema *s, const ImplDecl *impl,
                                       TypeId ty, TypeId *bindings);
static bool type_is_send_id(const Sema *s, TypeId id);
static bool type_is_share_id(const Sema *s, TypeId id);

static bool marker_name_is(Ident name, const char *lit, size_t len) {
    return name.len == len && memcmp(name.data, lit, len) == 0;
}

static bool marker_impl_matches(const Sema *s, const ImplDecl *impl,
                                TypeId ty, bool *out_pos, bool *out_neg) {
    size_t i;
    TypeId bindings[AEGIR_MAX_GENERIC_PARAMS];
    *out_pos = false;
    *out_neg = false;
    if (!(marker_name_is(impl->trait_name, "Send", 4) ||
          marker_name_is(impl->trait_name, "Share", 5))) {
        return false;
    }
    if (!match_impl_target_concrete(s, impl, ty, bindings)) {
        return false;
    }
    for (i = 0; i < impl->ntype_params; i++) {
        GenericParamDecl *gp = &impl->type_params[i];
        size_t bi;
        for (bi = 0; bi < gp->nbounds; bi++) {
            const TraitDecl *have;
            bool is_send = marker_name_is(gp->bounds[bi].name, "Send", 4);
            bool is_share = marker_name_is(gp->bounds[bi].name, "Share", 5);
            if (!is_send && !is_share) {
                return false;
            }
            have = (const TraitDecl *)trait_lookup_name(s,
                                                        gp->bounds[bi].name);
            if (have == NULL) {
                return false;
            }
            if (is_share) {
                if (!type_is_share_id(s, bindings[i])) {
                    return false;
                }
            } else if (!type_is_send_id(s, bindings[i])) {
                return false;
            }
        }
    }
    if (impl->is_negative) {
        *out_neg = true;
    } else {
        *out_pos = true;
    }
    return true;
}

static bool marker_explicit_state(const Sema *s, TypeId ty, bool want_share,
                                  bool *out_pos, bool *out_neg) {
    ImplIter it;
    ImplDecl *impl;
    *out_pos = false;
    *out_neg = false;
    if (s == NULL || s->prog == NULL) {
        return false;
    }
    impl_iter_marker(s, &it, ty);
    while ((impl = impl_iter_next(&it)) != NULL) {
        bool pos = false;
        bool neg = false;
        bool is_share_trait;
        if (!marker_impl_matches(s, impl, ty, &pos, &neg)) {
            continue;
        }
        is_share_trait = marker_name_is(impl->trait_name, "Share", 5);
        if (neg) {
            if (!is_share_trait || want_share) {
                *out_neg = true;
            }
        } else if (pos) {
            /* Share implies Send, not the other way round. */
            if (is_share_trait || !want_share) {
                *out_pos = true;
            }
        }
    }
    return *out_pos || *out_neg;
}

static bool type_is_send_id_depth(const Sema *s, TypeId id,
                                  MarkSet *visiting, size_t depth) {
    TypeKind k;
    size_t i;
    bool pos = false;
    bool neg = false;
    if (depth > 128u || id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    if (visiting->marks[id] == 1u) {
        return true;
    }
    if (visiting->marks[id] == 2u) {
        return true;
    }
    if (visiting->marks[id] == 3u) {
        return false;
    }
    marks_set(visiting, id, 1u);
    (void)marker_explicit_state(s, id, false, &pos, &neg);
    if (neg) {
        marks_set(visiting, id, 3u);
        return false;
    }
    if (pos) {
        marks_set(visiting, id, 2u);
        return true;
    }
    k = type_kind(s, id);
    if (k == TY_THREAD || k == TY_REF_SHARED || k == TY_REF_MUT ||
        k == TY_VOID || k == TY_BUF || k == TY_SLICE_SHARED ||
        k == TY_SLICE_MUT || k == TY_PTR || k == TY_PTR_MUT) {
        marks_set(visiting, id, 3u);
        return false;
    }
    if (k == TY_ARRAY) {
        bool ok = type_is_send_id_depth(s, type_def(s, id)->base, visiting,
                                        depth + 1u);
        marks_set(visiting, id, ok ? 2u : 3u);
        return ok;
    }
    if (k == TY_STRUCT) {
        const StructDecl *sd = type_def(s, id)->st;
        if (sd == NULL || (sd->nfields > 0 && sd->fields == NULL)) {
            marks_set(visiting, id, 3u);
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (!type_is_send_id_depth(s, sd->fields[i].type.resolved,
                                       visiting, depth + 1u)) {
                marks_set(visiting, id, 3u);
                return false;
            }
        }
        marks_set(visiting, id, 2u);
        return true;
    }
    if (k == TY_ENUM) {
        const EnumDecl *ed = type_def(s, id)->en;
        if (ed == NULL || (ed->nvariants > 0 && ed->variants == NULL)) {
            marks_set(visiting, id, 3u);
            return false;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            if (ed->variants[i].npayload > 0 &&
                ed->variants[i].payload == NULL) {
                marks_set(visiting, id, 3u);
                return false;
            }
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                if (!type_is_send_id_depth(
                        s, ed->variants[i].payload[pi].resolved, visiting,
                        depth + 1u)) {
                    marks_set(visiting, id, 3u);
                    return false;
                }
            }
        }
        marks_set(visiting, id, 2u);
        return true;
    }
    {
        bool ok = typekind_is_copy_value(k) || k == TY_FN;
        marks_set(visiting, id, ok ? 2u : 3u);
        return ok;
    }
}

static bool type_is_send_id(const Sema *s, TypeId id) {
    MarkSet *visiting;
    bool ok;
    if (s == NULL || s->prog == NULL ||
        (size_t)id >= s->prog->ntypes) {
        return false;
    }
    visiting = marks_begin(s);
    ok = type_is_send_id_depth(s, id, visiting, 0);
    marks_end(s, visiting);
    return ok;
}

static bool type_contains_ref_depth(const Sema *s, TypeId id,
                                   bool want_mut, MarkSet *visiting) {
    const TypeDef *td;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        visiting->incomplete = true;
        return false;
    }
    td = &s->prog->types[id];
    if (td->kind == TY_REF_SHARED || td->kind == TY_REF_MUT) {
        return want_mut ? td->kind == TY_REF_MUT : true;
    }
    if (td->kind == TY_ARRAY) {
        return type_contains_ref_depth(s, td->base, want_mut, visiting);
    }
    if (td->kind != TY_STRUCT && td->kind != TY_ENUM) {
        return false;
    }
    if (visiting->marks[id] != 0u) {
        return false;
    }
    switch (type_memo_get(s, id, want_mut ? TM_MUT_REF : TM_REF)) {
    case TM_YES:
        return true;
    case TM_NO:
        return false;
    default:
        break;
    }
    marks_set(visiting, id, 1u);
    if (td->kind == TY_STRUCT) {
        const StructDecl *sd = td->st;
        if (sd == NULL || (sd->nfields > 0 && sd->fields == NULL)) {
            visiting->incomplete = true;
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (type_contains_ref_depth(s, sd->fields[i].type.resolved,
                                        want_mut, visiting)) {
                return true;
            }
        }
    } else if (td->kind == TY_ENUM) {
        const EnumDecl *ed = td->en;
        if (ed == NULL || (ed->nvariants > 0 && ed->variants == NULL)) {
            visiting->incomplete = true;
            return false;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            if (ed->variants[i].npayload > 0 &&
                ed->variants[i].payload == NULL) {
                visiting->incomplete = true;
                continue;
            }
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                if (type_contains_ref_depth(
                        s, ed->variants[i].payload[pi].resolved, want_mut,
                        visiting)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool type_contains_ref_any(const Sema *s, TypeId id, bool want_mut) {
    MarkSet *visiting;
    bool out;
    if (s == NULL || s->prog == NULL || id == TID_INVALID ||
        (size_t)id >= s->prog->ntypes) {
        return false;
    }
    switch (s->prog->types[id].kind) {
    case TY_REF_SHARED:
    case TY_REF_MUT:
    case TY_STRUCT:
    case TY_ENUM:
    case TY_ARRAY:
        break;
    default:
        return false;
    }
    visiting = marks_begin(s);
    out = type_contains_ref_depth(s, id, want_mut, visiting);
    type_memo_finish(s, visiting, id, want_mut ? TM_MUT_REF : TM_REF, out);
    marks_end(s, visiting);
    return out;
}

static bool type_contains_ref(const Sema *s, TypeId id) {
    return type_contains_ref_any(s, id, false);
}

static bool type_contains_mut_ref(const Sema *s, TypeId id) {
    return type_contains_ref_any(s, id, true);
}

static bool type_is_share_id_depth(const Sema *s, TypeId id,
                                   MarkSet *visiting, size_t depth) {
    TypeKind k;
    size_t i;
    bool pos = false;
    bool neg = false;
    if (depth > 128u || id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    if (visiting->marks[id] == 1u) {
        return true;
    }
    if (visiting->marks[id] == 2u) {
        return true;
    }
    if (visiting->marks[id] == 3u) {
        return false;
    }
    marks_set(visiting, id, 1u);
    (void)marker_explicit_state(s, id, true, &pos, &neg);
    if (neg) {
        marks_set(visiting, id, 3u);
        return false;
    }
    if (pos) {
        marks_set(visiting, id, 2u);
        return true;
    }
    k = type_kind(s, id);
    if (k == TY_THREAD || k == TY_REF_SHARED || k == TY_REF_MUT ||
        k == TY_VOID || k == TY_BUF || k == TY_SLICE_SHARED ||
        k == TY_SLICE_MUT || k == TY_PTR || k == TY_PTR_MUT) {
        marks_set(visiting, id, 3u);
        return false;
    }
    if (k == TY_ARRAY) {
        bool ok = type_is_share_id_depth(s, type_def(s, id)->base, visiting,
                                         depth + 1u);
        marks_set(visiting, id, ok ? 2u : 3u);
        return ok;
    }
    if (k == TY_STRUCT) {
        const StructDecl *sd = type_def(s, id)->st;
        if (sd == NULL || (sd->nfields > 0 && sd->fields == NULL)) {
            marks_set(visiting, id, 3u);
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (!type_is_share_id_depth(s, sd->fields[i].type.resolved,
                                        visiting, depth + 1u)) {
                marks_set(visiting, id, 3u);
                return false;
            }
        }
        marks_set(visiting, id, 2u);
        return true;
    }
    if (k == TY_ENUM) {
        const EnumDecl *ed = type_def(s, id)->en;
        if (ed == NULL || (ed->nvariants > 0 && ed->variants == NULL)) {
            marks_set(visiting, id, 3u);
            return false;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            if (ed->variants[i].npayload > 0 &&
                ed->variants[i].payload == NULL) {
                marks_set(visiting, id, 3u);
                return false;
            }
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                if (!type_is_share_id_depth(
                        s, ed->variants[i].payload[pi].resolved, visiting,
                        depth + 1u)) {
                    marks_set(visiting, id, 3u);
                    return false;
                }
            }
        }
        marks_set(visiting, id, 2u);
        return true;
    }
    {
        bool ok = typekind_is_copy_value(k) || k == TY_FN;
        marks_set(visiting, id, ok ? 2u : 3u);
        return ok;
    }
}

static bool type_is_share_id(const Sema *s, TypeId id) {
    MarkSet *visiting;
    bool ok;
    if (s == NULL || s->prog == NULL ||
        (size_t)id >= s->prog->ntypes) {
        return false;
    }
    visiting = marks_begin(s);
    ok = type_is_share_id_depth(s, id, visiting, 0);
    marks_end(s, visiting);
    return ok;
}

static TypeId handle_payload_type(const Sema *s, TypeId id) {
    const TypeDef *td;
    if (id == TID_CHAN || id == TID_ATOMIC) {
        return TID_I64;
    }
    if (id == TID_MUTEX || (size_t)id >= s->prog->ntypes) {
        return TID_INVALID;
    }
    td = &s->prog->types[id];
    if (td->kind == TY_CHAN || td->kind == TY_ATOMIC || td->kind == TY_MUTEX) {
        return td->base;
    }
    return TID_INVALID;
}

static bool type_is_handle_kind(TypeKind k) {
    return k == TY_CHAN || k == TY_MUTEX || k == TY_ATOMIC;
}

static bool type_is_option_enum(const Sema *s, TypeId id, TypeId *ok_out) {
    const TypeDef *td;
    const EnumDecl *ed;
    const EnumDecl *origin;
    if (id == TID_INVALID || type_kind(s, id) != TY_ENUM) {
        return false;
    }
    td = type_def(s, id);
    ed = td->en;
    if (ed == NULL) {
        return false;
    }
    origin = ed->origin != NULL ? ed->origin : ed;
    if (!ident_eq_cstr(origin->name, "Option", 6) ||
        origin->ntype_params != 1 || ed->ntype_args != 1 ||
        ed->type_arg_ids == NULL || ed->nvariants != 2 ||
        !ident_eq_cstr(ed->variants[0].name, "None", 4) ||
        ed->variants[0].npayload != 0 ||
        !ident_eq_cstr(ed->variants[1].name, "Some", 4) ||
        ed->variants[1].npayload != 1) {
        return false;
    }
    if (ok_out != NULL) {
        *ok_out = ed->variants[1].payload[0].resolved;
    }
    return true;
}

static bool type_is_result_like_enum(const Sema *s, TypeId id,
                                     TypeId *ok_out, TypeId *err_out,
                                     bool *is_option) {
    const TypeDef *td;
    const EnumDecl *ed;
    const EnumDecl *origin;
    if (is_option != NULL) {
        *is_option = false;
    }
    if (id == TID_INVALID || type_kind(s, id) != TY_ENUM) {
        return false;
    }
    td = type_def(s, id);
    ed = td->en;
    if (ed == NULL || ed->nvariants != 2) {
        return false;
    }
    origin = ed->origin != NULL ? ed->origin : ed;
    if (origin->ntype_params == 0 && ident_eq_cstr(origin->name, "Error", 5)) {
        return false;
    }
    if (!type_is_option_enum(s, id, NULL) &&
        ed->variants[0].npayload != 1) {
        return false;
    }
    if (type_is_option_enum(s, id, NULL)) {
        if (is_option != NULL) {
            *is_option = true;
        }
        if (ok_out != NULL) {
            *ok_out = ed->variants[1].payload[0].resolved;
        }
        if (err_out != NULL) {
            *err_out = TID_INVALID;
        }
        return true;
    }
    if (ed->variants[1].npayload != 1 ||
        ed->variants[0].payload == NULL ||
        ed->variants[1].payload == NULL) {
        return false;
    }
    if (ok_out != NULL) {
        *ok_out = ed->variants[0].payload[0].resolved;
    }
    if (err_out != NULL) {
        *err_out = ed->variants[1].payload[0].resolved;
    }
    return true;
}

static bool type_reaches_id(const Sema *s, TypeId from, TypeId target,
                            MarkSet *seen) {
    const TypeDef *td;
    size_t i;
    if (from == TID_INVALID || (size_t)from >= s->prog->ntypes) {
        return false;
    }
    if (from == target) {
        return true;
    }
    if (seen->marks[from] != 0u) {
        return false;
    }
    marks_set(seen, from, 1u);
    td = &s->prog->types[from];
    if (td->kind == TY_STRUCT) {
        const StructDecl *sd = td->st;
        if (sd == NULL || (sd->nfields > 0 && sd->fields == NULL)) {
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            TypeId ft = sd->fields[i].type.resolved;
            if (ft != TID_INVALID && type_reaches_id(s, ft, target, seen)) {
                return true;
            }
        }
    } else if (td->kind == TY_ENUM) {
        const EnumDecl *ed = td->en;
        if (ed == NULL || (ed->nvariants > 0 && ed->variants == NULL)) {
            return false;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            if (ed->variants[i].npayload > 0 &&
                ed->variants[i].payload == NULL) {
                continue;
            }
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                TypeId pt = ed->variants[i].payload[pi].resolved;
                if (pt != TID_INVALID &&
                    type_reaches_id(s, pt, target, seen)) {
                    return true;
                }
            }
        }
    } else if (td->kind == TY_ARRAY) {
        return type_reaches_id(s, td->base, target, seen);
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Aggregate constructibility and cycles                              */
/* ------------------------------------------------------------------ */

/* One node on the traversal stack of the aggregate graph. `part`/`sub` walk
 * the fields of a struct, the payloads of an enum, or an array element. */
typedef struct TypeVisit {
    TypeId id;
    size_t part;
    size_t sub;
} TypeVisit;

/* Work arrays cover the types added since the last scan, indexed by
 * `id - base`; every earlier type is final. */
typedef struct TypeScan {
    TypeId base;
    uint32_t *order; /* discovery number; 0 = not visited */
    uint32_t *low;
    uint8_t *flags; /* TS_* */
    TypeVisit *visits; /* depth-first path */
    size_t nvisits;
    TypeId *pending; /* visited types whose component is still open */
    size_t npending;
    uint32_t next;
    TypeId bad; /* smallest type that can never be constructed */
} TypeScan;

#define TS_PENDING 1u
#define TS_INHABITED 2u
#define TS_OPEN 4u /* contains a type that never resolved */
#define TS_SELF 8u /* contains itself directly */

/* Next type contained by value; false when all parts were returned. Contained
 * types that are not resolved yet are returned as TID_INVALID. */
static bool type_visit_next(const Sema *s, TypeVisit *v, TypeId *out) {
    const TypeDef *td = &s->prog->types[v->id];
    if (td->kind == TY_STRUCT) {
        if (td->st == NULL || (td->st->nfields > 0 && td->st->fields == NULL)) {
            *out = TID_INVALID;
            return v->part++ == 0;
        }
        if (v->part == td->st->nfields) {
            return false;
        }
        *out = td->st->fields[v->part++].type.resolved;
        return true;
    }
    if (td->kind == TY_ENUM) {
        if (td->en == NULL ||
            (td->en->nvariants > 0 && td->en->variants == NULL)) {
            *out = TID_INVALID;
            return v->part++ == 0;
        }
        while (v->part < td->en->nvariants) {
            const VariantDecl *vd = &td->en->variants[v->part];
            if (v->sub < vd->npayload) {
                *out = vd->payload == NULL ? TID_INVALID
                                           : vd->payload[v->sub].resolved;
                v->sub++;
                return true;
            }
            v->part++;
            v->sub = 0;
        }
        return false;
    }
    if (td->kind == TY_ARRAY && v->part == 0) {
        *out = td->base;
        v->part++;
        return true;
    }
    return false;
}

static bool type_is_constructed(const Sema *s, const TypeScan *scan,
                                TypeId id) {
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    return id < scan->base ? s->type_state[id] == TYPE_CONSTRUCTIBLE
                           : (scan->flags[id - scan->base] & TS_INHABITED) != 0u;
}

/* Can a value of this type be built from the types already known to be
 * constructible? */
static bool type_is_constructible(const Sema *s, const TypeScan *scan,
                                  TypeId id) {
    const TypeDef *td = &s->prog->types[id];
    size_t i;
    size_t pi;
    if (td->kind == TY_ARRAY) {
        return (size_t)td->base < s->prog->ntypes &&
               s->prog->types[td->base].kind != TY_VOID;
    }
    if (td->kind == TY_STRUCT) {
        if (td->st == NULL || (td->st->nfields > 0 && td->st->fields == NULL)) {
            return false;
        }
        for (i = 0; i < td->st->nfields; i++) {
            if (!type_is_constructed(s, scan,
                                     td->st->fields[i].type.resolved)) {
                return false;
            }
        }
        return true;
    }
    if (td->kind == TY_ENUM) {
        if (td->en == NULL ||
            (td->en->nvariants > 0 && td->en->variants == NULL)) {
            return false;
        }
        for (i = 0; i < td->en->nvariants; i++) {
            const VariantDecl *vd = &td->en->variants[i];
            if (vd->npayload > 0 && vd->payload == NULL) {
                continue;
            }
            for (pi = 0; pi < vd->npayload; pi++) {
                if (!type_is_constructed(s, scan, vd->payload[pi].resolved)) {
                    break;
                }
            }
            if (pi == vd->npayload) {
                return true;
            }
        }
        return false;
    }
    return typekind_is_copy_value(td->kind) || td->kind == TY_REF_SHARED ||
           td->kind == TY_REF_MUT || td->kind == TY_FN_PTR ||
           td->kind == TY_FN;
}

/* Finish the strongly connected component on top of the pending stack. */
static void type_scan_component(Sema *s, TypeScan *scan, TypeId root) {
    size_t first = scan->npending;
    size_t i;
    uint8_t seen = 0u;
    bool cyclic;
    bool changed = true;
    do {
        first--;
        seen |= scan->flags[scan->pending[first] - scan->base];
    } while (scan->pending[first] != root);
    cyclic = scan->npending - first > 1u || (seen & TS_SELF) != 0u;
    while (changed) {
        changed = false;
        for (i = scan->npending; i-- > first;) {
            TypeId id = scan->pending[i];
            uint8_t *flags = &scan->flags[id - scan->base];
            if ((*flags & TS_INHABITED) == 0u &&
                type_is_constructible(s, scan, id)) {
                *flags = (uint8_t)(*flags | TS_INHABITED);
                changed = cyclic;
            }
        }
    }
    for (i = first; i < scan->npending; i++) {
        TypeId id = scan->pending[i];
        uint8_t *flags = &scan->flags[id - scan->base];
        *flags = (uint8_t)((*flags & ~TS_PENDING) | (seen & TS_OPEN));
        s->type_state[id] = (*flags & TS_INHABITED) != 0u
                                ? TYPE_CONSTRUCTIBLE : 0u;
        if (cyclic && (*flags & (TS_INHABITED | TS_OPEN)) == 0u &&
            id < scan->bad) {
            scan->bad = id;
        }
    }
    scan->npending = first;
}

/* Tarjan's algorithm from one root, on an explicit stack. */
static void type_scan_from(Sema *s, TypeScan *scan, TypeId root) {
    TypeId base = scan->base;
    if (scan->order[root - base] != 0u) {
        return;
    }
    memset(&scan->visits[0], 0, sizeof(TypeVisit));
    scan->visits[0].id = root;
    scan->nvisits = 1;
    while (scan->nvisits > 0) {
        TypeVisit *v = &scan->visits[scan->nvisits - 1u];
        TypeId id = v->id;
        TypeId to = TID_INVALID;
        size_t k = id - base;
        if (scan->order[k] == 0u) {
            scan->order[k] = scan->next;
            scan->low[k] = scan->next++;
            scan->flags[k] = TS_PENDING;
            scan->pending[scan->npending++] = id;
        }
        if (type_visit_next(s, v, &to)) {
            if (to == TID_INVALID || (size_t)to >= s->prog->ntypes) {
                scan->flags[k] = (uint8_t)(scan->flags[k] | TS_OPEN);
            } else if (to == id) {
                scan->flags[k] = (uint8_t)(scan->flags[k] | TS_SELF);
            } else if (to >= base && scan->order[to - base] == 0u) {
                v = &scan->visits[scan->nvisits++];
                memset(v, 0, sizeof(*v));
                v->id = to;
            } else if (to >= base) {
                uint8_t f = scan->flags[to - base];
                if ((f & TS_PENDING) == 0u) {
                    scan->flags[k] = (uint8_t)(scan->flags[k] | (f & TS_OPEN));
                } else if (scan->order[to - base] < scan->low[k]) {
                    scan->low[k] = scan->order[to - base];
                }
            }
            continue;
        }
        scan->nvisits--;
        if (scan->low[k] == scan->order[k]) {
            type_scan_component(s, scan, id);
        }
        if (scan->nvisits > 0) {
            size_t up = scan->visits[scan->nvisits - 1u].id - base;
            scan->flags[up] = (uint8_t)(scan->flags[up] |
                                        (scan->flags[k] & TS_OPEN));
            if ((scan->flags[k] & TS_PENDING) != 0u &&
                scan->low[k] < scan->low[up]) {
                scan->low[up] = scan->low[k];
            }
        }
    }
}

/* Report the first part of `id` that leads back to it. */
static void report_infinite_type(Sema *s, TypeId id) {
    TypeVisit v;
    TypeId to = TID_INVALID;
    memset(&v, 0, sizeof(v));
    v.id = id;
    while (type_visit_next(s, &v, &to)) {
        const TypeDef *td = &s->prog->types[id];
        MarkSet *seen;
        bool cyclic;
        if (to == TID_INVALID) {
            continue;
        }
        seen = marks_begin(s);
        cyclic = type_reaches_id(s, to, id, seen);
        marks_end(s, seen);
        if (cyclic) {
            const TypeRef *part =
                td->kind == TY_STRUCT
                    ? &td->st->fields[v.part - 1u].type
                    : &td->en->variants[v.part].payload[v.sub - 1u];
            diag_set(s->diag, E0328, part->span.offset,
                     "recursive aggregate type has infinite size");
            return;
        }
    }
    internal_error_fatal("infinite type without a cycle");
}

/* A recursive aggregate is accepted only when it has a finite construction
 * base (a non-recursive enum variant such as Option::None); otherwise it has
 * infinite construction depth and is E0328. Runs once when all declarations
 * are resolved and then for the types each later instantiation adds. */
static bool check_aggregate_cycles(Sema *s) {
    TypeScan scan;
    size_t n = s->prog->ntypes - s->types_scanned;
    size_t i;
    if (!s->types_resolved || n == 0) {
        return true;
    }
    if (s->type_state_cap < s->prog->ntypes) {
        size_t cap = s->prog->ntypes * 2u;
        s->type_state = (uint8_t *)arena_grow(s->arena, s->type_state,
                                              s->types_scanned, cap, 1u);
        s->type_state_cap = cap;
    }
    memset(&scan, 0, sizeof(scan));
    scan.base = (TypeId)s->types_scanned;
    scan.next = 1u;
    scan.bad = TID_INVALID;
    scan.order = (uint32_t *)xcalloc_or_fatal(n, sizeof(uint32_t));
    scan.low = (uint32_t *)xcalloc_or_fatal(n, sizeof(uint32_t));
    scan.flags = (uint8_t *)xcalloc_or_fatal(n, sizeof(uint8_t));
    scan.pending = (TypeId *)xcalloc_or_fatal(n, sizeof(TypeId));
    scan.visits = (TypeVisit *)xcalloc_or_fatal(n, sizeof(TypeVisit));
    for (i = s->types_scanned; i < s->prog->ntypes; i++) {
        type_scan_from(s, &scan, (TypeId)i);
    }
    s->types_scanned = s->prog->ntypes;
    free(scan.order);
    free(scan.low);
    free(scan.flags);
    free(scan.pending);
    free(scan.visits);
    if (scan.bad != TID_INVALID) {
        report_infinite_type(s, scan.bad);
        return false;
    }
    return true;
}

/* Depth-first reachability: does `id` own a value with a declared destructor?
 * `seen` marks stay set, so shared and recursive types are visited once. */
static bool type_contains_drop_depth(const Sema *s, TypeId id,
                                     MarkSet *seen) {
    const TypeDef *td;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        seen->incomplete = true;
        return false;
    }
    td = &s->prog->types[id];
    if ((td->kind != TY_STRUCT && td->kind != TY_ENUM &&
         td->kind != TY_ARRAY) || seen->marks[id] != 0u) {
        return false;
    }
    switch (type_memo_get(s, id, TM_DROP)) {
    case TM_YES:
        return true;
    case TM_NO:
        return false;
    default:
        break;
    }
    marks_set(seen, id, 1u);
    if (td->kind == TY_STRUCT) {
        const StructDecl *sd = td->st;
        if (sd == NULL) {
            seen->incomplete = true;
            return false;
        }
        if (sd->drop_fn != NULL) {
            return true;
        }
        if (sd->origin != NULL && sd->origin->drop_fn != NULL) {
            seen->incomplete = true; /* destructor instance is on its way */
        }
        if (sd->fields == NULL) {
            seen->incomplete = seen->incomplete || sd->nfields > 0;
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (type_contains_drop_depth(s, sd->fields[i].type.resolved,
                                         seen)) {
                return true;
            }
        }
        return false;
    }
    if (td->kind == TY_ENUM) {
        const EnumDecl *ed = td->en;
        if (ed == NULL || ed->variants == NULL) {
            seen->incomplete = true;
            return false;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            if (ed->variants[i].payload == NULL) {
                seen->incomplete = seen->incomplete ||
                                   ed->variants[i].npayload > 0;
                continue;
            }
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                if (type_contains_drop_depth(
                        s, ed->variants[i].payload[pi].resolved, seen)) {
                    return true;
                }
            }
        }
        return false;
    }
    if (td->kind == TY_ARRAY) {
        return type_contains_drop_depth(s, td->base, seen);
    }
    return false;
}

/* A type is drop-managed when it declares a destructor or transitively owns a
 * value that does. */
static bool type_is_recursive_depth(const Sema *s, TypeId root, TypeId id,
                                    uint8_t *seen) {
    const TypeDef *td;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    td = &s->prog->types[id];
    if (td->kind == TY_STRUCT && td->st != NULL && td->st->fields != NULL) {
        if (seen[id]) {
            return false;
        }
        seen[id] = 1u;
        for (i = 0; i < td->st->nfields; i++) {
            TypeId fty = td->st->fields[i].type.resolved;
            if (fty == root || type_is_recursive_depth(s, root, fty, seen)) {
                return true;
            }
        }
    } else if (td->kind == TY_ENUM && td->en != NULL &&
               td->en->variants != NULL) {
        if (seen[id]) {
            return false;
        }
        seen[id] = 1u;
        for (i = 0; i < td->en->nvariants; i++) {
            size_t pi;
            const VariantDecl *vd = &td->en->variants[i];
            if (vd->payload == NULL) {
                continue;
            }
            for (pi = 0; pi < vd->npayload; pi++) {
                TypeId pty = vd->payload[pi].resolved;
                if (pty == root ||
                    type_is_recursive_depth(s, root, pty, seen)) {
                    return true;
                }
            }
        }
    } else if (td->kind == TY_ARRAY) {
        return td->base == root ||
               type_is_recursive_depth(s, root, td->base, seen);
    }
    return false;
}

static bool type_is_recursive_sema(const Sema *s, TypeId id) {
    uint8_t *seen;
    bool out;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    if (s->prog->types[id].kind != TY_STRUCT &&
        s->prog->types[id].kind != TY_ENUM) {
        return false;
    }
    seen = (uint8_t *)xcalloc_or_fatal(
        s->prog->ntypes == 0 ? 1u : s->prog->ntypes, sizeof(uint8_t));
    out = type_is_recursive_depth(s, id, id, seen);
    free(seen);
    return out;
}

static bool type_contains_box_depth(const Sema *s, TypeId id, MarkSet *seen) {
    const TypeDef *td;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        seen->incomplete = true;
        return false;
    }
    td = &s->prog->types[id];
    if ((td->kind != TY_STRUCT && td->kind != TY_ENUM &&
         td->kind != TY_ARRAY) || seen->marks[id] != 0u) {
        return false;
    }
    switch (type_memo_get(s, id, TM_BOX)) {
    case TM_YES:
        return true;
    case TM_NO:
        return false;
    default:
        break;
    }
    marks_set(seen, id, 1u);
    if (td->kind == TY_STRUCT) {
        const StructDecl *sd = td->st;
        if (sd == NULL || sd->fields == NULL) {
            seen->incomplete = true;
            return false;
        }
        if (type_is_recursive_sema(s, id)) {
            return true;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (type_contains_box_depth(s, sd->fields[i].type.resolved, seen)) {
                return true;
            }
        }
        return false;
    }
    if (td->kind == TY_ENUM) {
        const EnumDecl *ed = td->en;
        if (ed == NULL || ed->variants == NULL) {
            seen->incomplete = true;
            return false;
        }
        if (type_is_recursive_sema(s, id)) {
            return true;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            if (ed->variants[i].payload == NULL) {
                seen->incomplete = seen->incomplete ||
                                   ed->variants[i].npayload > 0;
                continue;
            }
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                if (type_contains_box_depth(
                        s, ed->variants[i].payload[pi].resolved, seen)) {
                    return true;
                }
            }
        }
        return false;
    }
    return type_contains_box_depth(s, td->base, seen);
}

static bool type_has_box(const Sema *s, TypeId id) {
    MarkSet *seen;
    bool out;
    TypeKind k;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    k = s->prog->types[id].kind;
    if (k != TY_STRUCT && k != TY_ENUM && k != TY_ARRAY) {
        return false;
    }
    /* Recursive boxes are rare; skip early when none have been seen yet. */
    switch (type_memo_get(s, id, TM_BOX)) {
    case TM_YES:
        return true;
    case TM_NO:
        return false;
    default:
        break;
    }
    seen = marks_begin(s);
    out = type_contains_box_depth(s, id, seen);
    type_memo_finish(s, seen, id, TM_BOX, out);
    marks_end(s, seen);
    return out;
}

static bool type_contains_str_depth(const Sema *s, TypeId id, MarkSet *seen) {
    const TypeDef *td;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    td = &s->prog->types[id];
    if (td->kind == TY_STR) {
        return true;
    }
    if ((td->kind != TY_STRUCT && td->kind != TY_ENUM &&
         td->kind != TY_ARRAY) || seen->marks[id] != 0u) {
        return false;
    }
    switch (type_memo_get(s, id, TM_STR)) {
    case TM_YES:
        return true;
    case TM_NO:
        return false;
    default:
        break;
    }
    marks_set(seen, id, 1u);
    if (td->kind == TY_STRUCT) {
        const StructDecl *sd = td->st;
        if (sd == NULL || sd->fields == NULL) {
            seen->incomplete = true;
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (type_contains_str_depth(s, sd->fields[i].type.resolved, seen)) {
                return true;
            }
        }
        return false;
    }
    if (td->kind == TY_ENUM) {
        const EnumDecl *ed = td->en;
        if (ed == NULL || ed->variants == NULL) {
            seen->incomplete = true;
            return false;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            if (ed->variants[i].payload == NULL) {
                seen->incomplete = seen->incomplete ||
                                   ed->variants[i].npayload > 0;
                continue;
            }
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                if (type_contains_str_depth(
                        s, ed->variants[i].payload[pi].resolved, seen)) {
                    return true;
                }
            }
        }
        return false;
    }
    return type_contains_str_depth(s, td->base, seen);
}

static bool type_has_str(const Sema *s, TypeId id) {
    MarkSet *seen;
    bool out;
    TypeKind k;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    k = s->prog->types[id].kind;
    if (k == TY_STR) {
        return true;
    }
    if (k != TY_STRUCT && k != TY_ENUM && k != TY_ARRAY) {
        return false;
    }
    switch (type_memo_get(s, id, TM_STR)) {
    case TM_YES:
        return true;
    case TM_NO:
        return false;
    default:
        break;
    }
    seen = marks_begin(s);
    out = type_contains_str_depth(s, id, seen);
    type_memo_finish(s, seen, id, TM_STR, out);
    marks_end(s, seen);
    return out;
}

static bool type_needs_drop(const Sema *s, TypeId id);

static bool type_needs_flag(const Sema *s, TypeId id) {
    return type_needs_drop(s, id) || type_has_box(s, id) ||
           (!type_is_copy_id(s, id) && type_has_str(s, id));
}

static bool type_needs_copy_str_rc(const Sema *s, TypeId id) {
    return type_is_copy_id(s, id) && type_has_str(s, id);
}

static bool type_needs_cleanup(const Sema *s, TypeId id) {
    return type_needs_flag(s, id) || type_has_str(s, id);
}

static bool type_needs_drop(const Sema *s, TypeId id) {
    MarkSet *seen;
    bool out;
    TypeKind k;
    if (!s->has_drop || id == TID_INVALID ||
        (size_t)id >= s->prog->ntypes) {
        return false;
    }
    k = s->prog->types[id].kind;
    if (k != TY_STRUCT && k != TY_ENUM && k != TY_ARRAY) {
        return false;
    }
    switch (type_memo_get(s, id, TM_DROP)) {
    case TM_YES:
        return true;
    case TM_NO:
        return false;
    default:
        break;
    }
    seen = marks_begin(s);
    out = type_contains_drop_depth(s, id, seen);
    type_memo_finish(s, seen, id, TM_DROP, out);
    marks_end(s, seen);
    return out;
}

/* True when a struct owns drop-managed values besides any `drop` of its own. */
static bool type_has_drop_fields(const Sema *s, TypeId id) {
    const StructDecl *sd;
    size_t i;
    if ((size_t)id >= s->prog->ntypes ||
        s->prog->types[id].kind != TY_STRUCT ||
        s->prog->types[id].st == NULL) {
        return false;
    }
    sd = s->prog->types[id].st;
    for (i = 0; i < sd->nfields; i++) {
        if (type_needs_drop(s, sd->fields[i].type.resolved)) {
            return true;
        }
    }
    return false;
}

static TypeId sema_add_type(Sema *s, TypeKind kind, TypeId base,
                            uint32_t array_len, StructDecl *sd,
                            EnumDecl *ed) {
    if (s->prog->ntypes == s->prog->types_cap) {
        size_t new_cap = s->prog->types_cap == 0 ? 16 : s->prog->types_cap * 2;
        if (new_cap < s->prog->types_cap) {
            internal_error_fatal("type table vector overflow");
        }
        s->prog->types = (TypeDef *)arena_grow(
            s->arena, s->prog->types, s->prog->ntypes, new_cap,
            sizeof(TypeDef));
        s->prog->types_cap = new_cap;
    }
    {
        TypeDef *td = &s->prog->types[s->prog->ntypes];
        memset(td, 0, sizeof(*td));
        td->kind = kind;
        td->base = base;
        td->array_len = array_len;
        td->st = sd;
        td->en = ed;
        return (TypeId)s->prog->ntypes++;
    }
}

static void sema_push_bind(Sema *s, GenericParamDecl *params,
                           const TypeId *args, size_t n) {
    if (s->nbind >= 32) {
        internal_error_fatal("generic binding stack overflow");
    }
    s->binds[s->nbind].params = params;
    s->binds[s->nbind].args = args;
    s->binds[s->nbind].n = n;
    s->nbind++;
}

static void sema_pop_bind(Sema *s) {
    if (s->nbind == 0) {
        internal_error_fatal("generic binding stack underflow");
    }
    s->nbind--;
}

static bool sema_type_param_lookup_full(const Sema *s, Ident name,
                                        TypeId *out,
                                        const GenericParamDecl **gp_out) {
    size_t bi;
    for (bi = s->nbind; bi > 0; bi--) {
        size_t i;
        for (i = 0; i < s->binds[bi - 1].n; i++) {
            if (ident_eq(s->binds[bi - 1].params[i].name, name)) {
                *out = s->binds[bi - 1].args[i];
                if (gp_out != NULL) {
                    *gp_out = &s->binds[bi - 1].params[i];
                }
                return true;
            }
        }
    }
    return false;
}

static TypeRef clone_typeref(Sema *s, const TypeRef *in);
static Expr *clone_expr(Sema *s, const Expr *in);
static Stmt *clone_stmt(Sema *s, const Stmt *in);
static MatchArm *clone_match_arms(Sema *s, const MatchArm *in, size_t n);

static TypeRef clone_typeref(Sema *s, const TypeRef *in) {
    TypeRef out = *in;
    out.resolved = TID_INVALID;
    out.type_args = NULL;
    out.ntype_args = 0;
    out.fn_params = NULL;
    out.nfn_params = 0;
    out.fn_ret = NULL;
    if (in->ntype_args > 0 && in->type_args != NULL) {
        size_t i;
        out.type_args = (TypeRef *)arena_alloc(
            s->arena, in->ntype_args * sizeof(TypeRef));
        for (i = 0; i < in->ntype_args; i++) {
            out.type_args[i] = clone_typeref(s, &in->type_args[i]);
        }
        out.ntype_args = in->ntype_args;
    }
    if (in->is_fn) {
        size_t i;
        if (in->nfn_params > 0 && in->fn_params != NULL) {
            out.fn_params = (TypeRef *)arena_alloc(
                s->arena, in->nfn_params * sizeof(TypeRef));
            for (i = 0; i < in->nfn_params; i++) {
                out.fn_params[i] = clone_typeref(s, &in->fn_params[i]);
            }
            out.nfn_params = in->nfn_params;
        }
        if (in->fn_ret != NULL) {
            out.fn_ret = (TypeRef *)arena_alloc(s->arena, sizeof(TypeRef));
            *out.fn_ret = clone_typeref(s, in->fn_ret);
        }
    }
    return out;
}

static ContractClause *clone_clauses(Sema *s, const ContractClause *in,
                                     size_t n) {
    ContractClause *out;
    size_t i;
    if (n == 0 || in == NULL) {
        return NULL;
    }
    out = (ContractClause *)arena_alloc(s->arena, n * sizeof(ContractClause));
    for (i = 0; i < n; i++) {
        out[i] = in[i];
        out[i].expr = clone_expr(s, in[i].expr);
        out[i].slot = 0;
        out[i].temp_slot = 0;
        out[i].index = 0;
    }
    return out;
}

static Expr *clone_expr(Sema *s, const Expr *in) {
    Expr *e;
    if (in == NULL) {
        return NULL;
    }
    e = ast_expr_new(s->arena, in->kind);
    e->span = in->span;
    switch (in->kind) {
    case EX_INT:
        e->u.int_lit.value = in->u.int_lit.value;
        break;
    case EX_FLOAT:
        e->u.float_lit = in->u.float_lit;
        break;
    case EX_BOOL:
        e->u.bool_lit.value = in->u.bool_lit.value;
        break;
    case EX_STR:
        e->u.str_lit = in->u.str_lit;
        break;
    case EX_VAR:
        e->u.var = in->u.var;
        break;
    case EX_CALL: {
        size_t i;
        e->u.call.callee = in->u.call.callee;
        e->u.call.nargs = in->u.call.nargs;
        e->u.call.args = NULL;
        if (in->u.call.nargs > 0) {
            e->u.call.args = (Expr **)arena_alloc(
                s->arena, in->u.call.nargs * sizeof(Expr *));
            for (i = 0; i < in->u.call.nargs; i++) {
                e->u.call.args[i] = clone_expr(s, in->u.call.args[i]);
            }
        }
        e->u.call.ntype_args = in->u.call.ntype_args;
        if (in->u.call.ntype_args > 0 && in->u.call.type_args != NULL) {
            e->u.call.type_args = (TypeRef *)arena_alloc(
                s->arena, in->u.call.ntype_args * sizeof(TypeRef));
            for (i = 0; i < in->u.call.ntype_args; i++) {
                e->u.call.type_args[i] =
                    clone_typeref(s, &in->u.call.type_args[i]);
            }
        }
        break;
    }
    case EX_UNARY:
        e->u.unary = in->u.unary;
        e->u.unary.operand = clone_expr(s, in->u.unary.operand);
        break;
    case EX_CHAIN: {
        size_t i;
        e->u.chain.first = clone_expr(s, in->u.chain.first);
        e->u.chain.count = in->u.chain.count;
        if (in->u.chain.count > 0) {
            e->u.chain.rest = (Expr **)arena_alloc(
                s->arena, in->u.chain.count * sizeof(Expr *));
            e->u.chain.ops = (ChainOp *)arena_alloc(
                s->arena, in->u.chain.count * sizeof(ChainOp));
            for (i = 0; i < in->u.chain.count; i++) {
                e->u.chain.rest[i] = clone_expr(s, in->u.chain.rest[i]);
                e->u.chain.ops[i] = in->u.chain.ops[i];
            }
        }
        break;
    }
    case EX_GROUP:
        e->u.group.inner = clone_expr(s, in->u.group.inner);
        break;
    case EX_TRY:
        e->u.try_expr = in->u.try_expr;
        e->u.try_expr.operand = clone_expr(s, in->u.try_expr.operand);
        break;
    case EX_LAMBDA: {
        size_t i;
        e->u.lambda.ret_type = clone_typeref(s, &in->u.lambda.ret_type);
        e->u.lambda.kw_offset = in->u.lambda.kw_offset;
        e->u.lambda.nparams = in->u.lambda.nparams;
        e->u.lambda.lambda_fn_index = 0;
        e->u.lambda.fn_type_id = 0;
        e->u.lambda.cap_names = NULL;
        e->u.lambda.cap_slots = NULL;
        e->u.lambda.cap_types = NULL;
        e->u.lambda.ncap = 0;
        if (in->u.lambda.nparams > 0) {
            e->u.lambda.params = (Param *)arena_alloc(
                s->arena, in->u.lambda.nparams * sizeof(Param));
            memset(e->u.lambda.params, 0,
                   in->u.lambda.nparams * sizeof(Param));
            for (i = 0; i < in->u.lambda.nparams; i++) {
                e->u.lambda.params[i].name = in->u.lambda.params[i].name;
                e->u.lambda.params[i].type = clone_typeref(
                    s, &in->u.lambda.params[i].type);
            }
        }
        e->u.lambda.body = clone_stmt(s, in->u.lambda.body);
        break;
    }
    case EX_FIELD:
        e->u.field = in->u.field;
        e->u.field.base = clone_expr(s, in->u.field.base);
        break;
    case EX_BORROW:
        e->u.borrow = in->u.borrow;
        e->u.borrow.operand = clone_expr(s, in->u.borrow.operand);
        break;
    case EX_CAST:
        e->u.cast.operand = clone_expr(s, in->u.cast.operand);
        e->u.cast.type = clone_typeref(s, &in->u.cast.type);
        e->u.cast.as_offset = in->u.cast.as_offset;
        break;
    case EX_STRUCT_LIT: {
        size_t i;
        e->u.struct_lit.type_name = in->u.struct_lit.type_name;
        e->u.struct_lit.name_offset = in->u.struct_lit.name_offset;
        e->u.struct_lit.nfields = in->u.struct_lit.nfields;
        e->u.struct_lit.struct_type = TID_INVALID;
        if (in->u.struct_lit.nfields > 0) {
            e->u.struct_lit.fields = (FieldInit *)arena_alloc(
                s->arena, in->u.struct_lit.nfields * sizeof(FieldInit));
            for (i = 0; i < in->u.struct_lit.nfields; i++) {
                e->u.struct_lit.fields[i] = in->u.struct_lit.fields[i];
                e->u.struct_lit.fields[i].value =
                    clone_expr(s, in->u.struct_lit.fields[i].value);
                e->u.struct_lit.fields[i].field_index = 0;
                e->u.struct_lit.fields[i].temp_slot = 0;
            }
        }
        e->u.struct_lit.ntype_args = in->u.struct_lit.ntype_args;
        if (in->u.struct_lit.ntype_args > 0 &&
            in->u.struct_lit.type_args != NULL) {
            e->u.struct_lit.type_args = (TypeRef *)arena_alloc(
                s->arena, in->u.struct_lit.ntype_args * sizeof(TypeRef));
            for (i = 0; i < in->u.struct_lit.ntype_args; i++) {
                e->u.struct_lit.type_args[i] = clone_typeref(
                    s, &in->u.struct_lit.type_args[i]);
            }
        }
        break;
    }
    case EX_VARIANT: {
        size_t i;
        e->u.variant.type_name = in->u.variant.type_name;
        e->u.variant.name_offset = in->u.variant.name_offset;
        e->u.variant.variant = in->u.variant.variant;
        e->u.variant.variant_offset = in->u.variant.variant_offset;
        e->u.variant.nargs = in->u.variant.nargs;
        if (in->u.variant.nargs > 0) {
            e->u.variant.args = (Expr **)arena_alloc(
                s->arena, in->u.variant.nargs * sizeof(Expr *));
            for (i = 0; i < in->u.variant.nargs; i++) {
                e->u.variant.args[i] =
                    clone_expr(s, in->u.variant.args[i]);
            }
        }
        e->u.variant.ntype_args = in->u.variant.ntype_args;
        if (in->u.variant.ntype_args > 0 &&
            in->u.variant.type_args != NULL) {
            e->u.variant.type_args = (TypeRef *)arena_alloc(
                s->arena, in->u.variant.ntype_args * sizeof(TypeRef));
            for (i = 0; i < in->u.variant.ntype_args; i++) {
                e->u.variant.type_args[i] = clone_typeref(
                    s, &in->u.variant.type_args[i]);
            }
        }
        break;
    }
    case EX_SPAWN: {
        size_t i;
        e->u.spawn.callee = in->u.spawn.callee;
        e->u.spawn.nargs = in->u.spawn.nargs;
        e->u.spawn.kw_offset = in->u.spawn.kw_offset;
        e->u.spawn.is_async = in->u.spawn.is_async;
        e->u.spawn.is_scoped = in->u.spawn.is_scoped;
        if (in->u.spawn.nargs > 0) {
            e->u.spawn.args = (Expr **)arena_alloc(
                s->arena, in->u.spawn.nargs * sizeof(Expr *));
            for (i = 0; i < in->u.spawn.nargs; i++) {
                e->u.spawn.args[i] = clone_expr(s, in->u.spawn.args[i]);
            }
        }
        break;
    }
    case EX_INDEX:
        e->u.index = in->u.index;
        e->u.index.base = clone_expr(s, in->u.index.base);
        e->u.index.index = clone_expr(s, in->u.index.index);
        break;
    case EX_SLICE:
        e->u.slice = in->u.slice;
        e->u.slice.base = clone_expr(s, in->u.slice.base);
        e->u.slice.lo = clone_expr(s, in->u.slice.lo);
        e->u.slice.hi = clone_expr(s, in->u.slice.hi);
        break;
    case EX_ARRAY_LIT: {
        size_t i;
        e->u.array_lit.count = in->u.array_lit.count;
        e->u.array_lit.lbracket_offset = in->u.array_lit.lbracket_offset;
        if (in->u.array_lit.count > 0) {
            e->u.array_lit.items = (Expr **)arena_alloc(
                s->arena, in->u.array_lit.count * sizeof(Expr *));
            for (i = 0; i < in->u.array_lit.count; i++) {
                e->u.array_lit.items[i] =
                    clone_expr(s, in->u.array_lit.items[i]);
            }
        }
        break;
    }
    case EX_MATCH:
        e->u.match_e.scrutinee = clone_expr(s, in->u.match_e.scrutinee);
        e->u.match_e.narms = in->u.match_e.narms;
        e->u.match_e.kw_offset = in->u.match_e.kw_offset;
        e->u.match_e.rbrace_offset = in->u.match_e.rbrace_offset;
        e->u.match_e.arms = clone_match_arms(s, in->u.match_e.arms,
                                             in->u.match_e.narms);
        break;
    case EX_METHOD_CALL: {
        size_t i;
        e->u.method_call.receiver =
            clone_expr(s, in->u.method_call.receiver);
        e->u.method_call.method = in->u.method_call.method;
        e->u.method_call.method_offset = in->u.method_call.method_offset;
        e->u.method_call.dot_offset = in->u.method_call.dot_offset;
        e->u.method_call.nargs = in->u.method_call.nargs;
        if (in->u.method_call.nargs > 0) {
            e->u.method_call.args = (Expr **)arena_alloc(
                s->arena, in->u.method_call.nargs * sizeof(Expr *));
            for (i = 0; i < in->u.method_call.nargs; i++) {
                e->u.method_call.args[i] =
                    clone_expr(s, in->u.method_call.args[i]);
            }
        }
        e->u.method_call.ntype_args = in->u.method_call.ntype_args;
        if (in->u.method_call.ntype_args > 0 &&
            in->u.method_call.type_args != NULL) {
            e->u.method_call.type_args = (TypeRef *)arena_alloc(
                s->arena,
                in->u.method_call.ntype_args * sizeof(TypeRef));
            for (i = 0; i < in->u.method_call.ntype_args; i++) {
                e->u.method_call.type_args[i] = clone_typeref(
                    s, &in->u.method_call.type_args[i]);
            }
        }
        break;
    }
    case EX_INTERP: {
        size_t i;
        e->u.interp.nparts = in->u.interp.nparts;
        e->u.interp.quote_offset = in->u.interp.quote_offset;
        if (in->u.interp.nparts > 0) {
            e->u.interp.parts = (InterpPart *)arena_alloc(
                s->arena, in->u.interp.nparts * sizeof(InterpPart));
            for (i = 0; i < in->u.interp.nparts; i++) {
                e->u.interp.parts[i] = in->u.interp.parts[i];
                if (e->u.interp.parts[i].is_expr) {
                    e->u.interp.parts[i].expr =
                        clone_expr(s, in->u.interp.parts[i].expr);
                }
            }
        }
        break;
    }
    }
    return e;
}

static ConstDecl *clone_const_decl(Sema *s, const ConstDecl *in) {
    ConstDecl *cd;
    if (in == NULL) {
        return NULL;
    }
    cd = (ConstDecl *)arena_alloc(s->arena, sizeof(ConstDecl));
    memset(cd, 0, sizeof(*cd));
    cd->name = in->name;
    cd->name_offset = in->name_offset;
    cd->kw_offset = in->kw_offset;
    cd->span = in->span;
    cd->type = clone_typeref(s, &in->type);
    cd->init = clone_expr(s, in->init);
    cd->index = in->index;
    cd->type_id = TID_INVALID;
    cd->eval_state = 0;
    return cd;
}

static Stmt *clone_stmt(Sema *s, const Stmt *in) {
    Stmt *st;
    size_t i;
    if (in == NULL) {
        return NULL;
    }
    st = ast_stmt_new(s->arena, in->kind);
    st->span = in->span;
    switch (in->kind) {
    case ST_BLOCK:
        st->u.block.count = in->u.block.count;
        st->u.block.rbrace_offset = in->u.block.rbrace_offset;
        if (in->u.block.count > 0) {
            st->u.block.items = (Stmt **)arena_alloc(
                s->arena, in->u.block.count * sizeof(Stmt *));
            for (i = 0; i < in->u.block.count; i++) {
                st->u.block.items[i] = clone_stmt(s, in->u.block.items[i]);
            }
        }
        break;
    case ST_LOCAL:
        st->u.local.type = clone_typeref(s, &in->u.local.type);
        st->u.local.name = in->u.local.name;
        st->u.local.init = clone_expr(s, in->u.local.init);
        break;
    case ST_IF:
        st->u.if_s.cond = clone_expr(s, in->u.if_s.cond);
        st->u.if_s.then_stmt = clone_stmt(s, in->u.if_s.then_stmt);
        st->u.if_s.else_stmt = clone_stmt(s, in->u.if_s.else_stmt);
        break;
    case ST_WHILE:
        st->u.while_s.cond = clone_expr(s, in->u.while_s.cond);
        st->u.while_s.body = clone_stmt(s, in->u.while_s.body);
        st->u.while_s.nclauses = in->u.while_s.nclauses;
        st->u.while_s.clauses = clone_clauses(
            s, in->u.while_s.clauses, in->u.while_s.nclauses);
        st->u.while_s.has_label = in->u.while_s.has_label;
        st->u.while_s.label = in->u.while_s.label;
        st->u.while_s.loop_id = in->u.while_s.loop_id;
        st->u.while_s.label_id = 0;
        st->u.while_s.has_backward_goto = false;
        break;
    case ST_RETURN:
        st->u.return_s.value = clone_expr(s, in->u.return_s.value);
        st->u.return_s.kw_offset = in->u.return_s.kw_offset;
        break;
    case ST_BREAK:
    case ST_CONTINUE:
        st->u.jump.kw_offset = in->u.jump.kw_offset;
        st->u.jump.has_label = in->u.jump.has_label;
        st->u.jump.label = in->u.jump.label;
        st->u.jump.target_loop_id = in->u.jump.target_loop_id;
        break;
    case ST_ASSIGN:
        st->u.assign.target = clone_expr(s, in->u.assign.target);
        st->u.assign.value = clone_expr(s, in->u.assign.value);
        st->u.assign.op = in->u.assign.op;
        st->u.assign.op_offset = in->u.assign.op_offset;
        st->u.assign.is_compound = in->u.assign.is_compound;
        break;
    case ST_EXPR:
        st->u.expr_s.expr = clone_expr(s, in->u.expr_s.expr);
        break;
    case ST_EMPTY:
        break;
    case ST_MATCH:
        st->u.match_s.scrutinee = clone_expr(s, in->u.match_s.scrutinee);
        st->u.match_s.narms = in->u.match_s.narms;
        st->u.match_s.kw_offset = in->u.match_s.kw_offset;
        st->u.match_s.rbrace_offset = in->u.match_s.rbrace_offset;
        st->u.match_s.scrutinee_is_temp = false;
        st->u.match_s.arms = clone_match_arms(s, in->u.match_s.arms,
                                              in->u.match_s.narms);
        break;
    case ST_FOR:
        st->u.for_s.init = clone_stmt(s, in->u.for_s.init);
        st->u.for_s.cond = clone_expr(s, in->u.for_s.cond);
        st->u.for_s.step = clone_stmt(s, in->u.for_s.step);
        st->u.for_s.body = clone_stmt(s, in->u.for_s.body);
        st->u.for_s.nclauses = in->u.for_s.nclauses;
        st->u.for_s.clauses = clone_clauses(
            s, in->u.for_s.clauses, in->u.for_s.nclauses);
        st->u.for_s.kw_offset = in->u.for_s.kw_offset;
        st->u.for_s.has_label = in->u.for_s.has_label;
        st->u.for_s.label = in->u.for_s.label;
        st->u.for_s.loop_id = in->u.for_s.loop_id;
        st->u.for_s.label_id = 0;
        st->u.for_s.has_backward_goto = false;
        break;
    case ST_DEFER:
        st->u.defer_s.body = clone_stmt(s, in->u.defer_s.body);
        break;
    case ST_UNCHECKED:
        st->u.unchecked_s.proof = in->u.unchecked_s.proof;
        st->u.unchecked_s.proof_len = in->u.unchecked_s.proof_len;
        st->u.unchecked_s.kw_offset = in->u.unchecked_s.kw_offset;
        st->u.unchecked_s.proof_offset = in->u.unchecked_s.proof_offset;
        st->u.unchecked_s.body = clone_stmt(s, in->u.unchecked_s.body);
        break;
    case ST_CONST:
        st->u.const_stmt.decl = clone_const_decl(s, in->u.const_stmt.decl);
        break;
    case ST_LOOP:
        st->u.loop_s.body = clone_stmt(s, in->u.loop_s.body);
        st->u.loop_s.has_label = in->u.loop_s.has_label;
        st->u.loop_s.label = in->u.loop_s.label;
        st->u.loop_s.loop_id = in->u.loop_s.loop_id;
        st->u.loop_s.label_id = 0;
        st->u.loop_s.has_backward_goto = false;
        break;
    case ST_DO_WHILE:
        st->u.do_s.body = clone_stmt(s, in->u.do_s.body);
        st->u.do_s.cond = clone_expr(s, in->u.do_s.cond);
        st->u.do_s.has_label = in->u.do_s.has_label;
        st->u.do_s.label = in->u.do_s.label;
        st->u.do_s.loop_id = in->u.do_s.loop_id;
        st->u.do_s.label_id = 0;
        st->u.do_s.has_backward_goto = false;
        break;
    case ST_LABEL:
        st->u.label_s.label = in->u.label_s.label;
        st->u.label_s.body = clone_stmt(s, in->u.label_s.body);
        st->u.label_s.label_id = 0;
        st->u.label_s.has_backward_goto = false;
        break;
    case ST_GOTO:
        st->u.goto_s.label = in->u.goto_s.label;
        st->u.goto_s.kw_offset = in->u.goto_s.kw_offset;
        st->u.goto_s.label_id = 0;
        break;
    case ST_THROW:
        st->u.throw_s.value = clone_expr(s, in->u.throw_s.value);
        st->u.throw_s.kw_offset = in->u.throw_s.kw_offset;
        break;
    case ST_TRY:
        st->u.try_s.body = clone_stmt(s, in->u.try_s.body);
        st->u.try_s.catch_name = in->u.try_s.catch_name;
        st->u.try_s.catch_body = clone_stmt(s, in->u.try_s.catch_body);
        st->u.try_s.kw_offset = in->u.try_s.kw_offset;
        st->u.try_s.catch_name_offset = in->u.try_s.catch_name_offset;
        st->u.try_s.catch_slot = UINT32_MAX;
        break;
    case ST_SCOPE:
        st->u.scope_s.body = clone_stmt(s, in->u.scope_s.body);
        break;
    case ST_SELECT: {
        size_t ai;
        st->u.select_s.narms = in->u.select_s.narms;
        st->u.select_s.kw_offset = in->u.select_s.kw_offset;
        st->u.select_s.rbrace_offset = in->u.select_s.rbrace_offset;
        if (in->u.select_s.narms > 0) {
            st->u.select_s.arms = (SelectArm *)arena_alloc(
                s->arena, in->u.select_s.narms * sizeof(SelectArm));
            for (ai = 0; ai < in->u.select_s.narms; ai++) {
                const SelectArm *ia = &in->u.select_s.arms[ai];
                SelectArm *oa = &st->u.select_s.arms[ai];
                memset(oa, 0, sizeof(*oa));
                oa->kind = ia->kind;
                oa->span = ia->span;
                oa->action = clone_expr(s, ia->action);
                oa->body = clone_stmt(s, ia->body);
                oa->chan_type = ia->chan_type;
                oa->payload_type = ia->payload_type;
            }
        }
        break;
    }
    }
    return st;
}

static MatchArm *clone_match_arms(Sema *s, const MatchArm *in, size_t n) {
    MatchArm *out;
    size_t i;
    if (n == 0 || in == NULL) {
        return NULL;
    }
    out = (MatchArm *)arena_alloc(s->arena, n * sizeof(MatchArm));
    for (i = 0; i < n; i++) {
        const MatchArm *ia = &in[i];
        MatchArm *oa = &out[i];
        memset(oa, 0, sizeof(*oa));
        oa->pat_kind = ia->pat_kind;
        oa->pattern_span = ia->pattern_span;
        oa->enum_name = ia->enum_name;
        oa->enum_span = ia->enum_span;
        oa->variant = ia->variant;
        oa->variant_span = ia->variant_span;
        oa->rparen_offset = ia->rparen_offset;
        oa->bool_value = ia->bool_value;
        oa->int_neg = ia->int_neg;
        oa->int_mag = ia->int_mag;
        oa->guard_if_offset = ia->guard_if_offset;
        oa->nbinds = ia->nbinds;
        if (ia->nbinds > 0) {
            oa->binds = (Ident *)arena_alloc(
                s->arena, ia->nbinds * sizeof(Ident));
            memcpy(oa->binds, ia->binds, ia->nbinds * sizeof(Ident));
        }
        oa->ntype_args = ia->ntype_args;
        if (ia->ntype_args > 0 && ia->type_args != NULL) {
            size_t ti;
            oa->type_args = (TypeRef *)arena_alloc(
                s->arena, ia->ntype_args * sizeof(TypeRef));
            for (ti = 0; ti < ia->ntype_args; ti++) {
                oa->type_args[ti] = clone_typeref(s, &ia->type_args[ti]);
            }
        }
        oa->guard = clone_expr(s, ia->guard);
        oa->body = clone_stmt(s, ia->body);
        oa->value = clone_expr(s, ia->value);
    }
    return out;
}

static TypeId intern_ref(Sema *s, TypeId inner, bool is_mut) {
    TypeKind want = is_mut ? TY_REF_MUT : TY_REF_SHARED;
    TypeId found = type_map_find_base(s, want, inner, 0);
    if (found != TID_INVALID) {
        return found;
    }
    return sema_add_type(s, want, inner, 0, NULL, NULL);
}

static TypeId intern_slice(Sema *s, TypeId inner, bool is_mut) {
    TypeKind want = is_mut ? TY_SLICE_MUT : TY_SLICE_SHARED;
    TypeId found = type_map_find_base(s, want, inner, 0);
    if (found != TID_INVALID) {
        return found;
    }
    return sema_add_type(s, want, inner, 0, NULL, NULL);
}

static TypeId intern_ptr(Sema *s, TypeId inner, bool is_mut) {
    TypeKind want = is_mut ? TY_PTR_MUT : TY_PTR;
    TypeId found = type_map_find_base(s, want, inner, 0);
    if (found != TID_INVALID) {
        return found;
    }
    return sema_add_type(s, want, inner, 0, NULL, NULL);
}

static TypeId intern_fn_ptr(Sema *s, TypeId ret, const TypeId *params,
                            size_t nparams) {
    TypeDef want;
    TypeId id;
    TypeId *copy = NULL;
    if (nparams > 0) {
        copy = (TypeId *)arena_alloc(s->arena, nparams * sizeof(TypeId));
        memcpy(copy, params, nparams * sizeof(TypeId));
    }
    memset(&want, 0, sizeof(want));
    want.kind = TY_FN_PTR;
    want.base = ret;
    want.nfn_params = (uint32_t)nparams;
    want.fn_params = copy;
    id = type_map_find(s, &want);
    if (id != TID_INVALID) {
        return id;
    }
    id = sema_add_type(s, TY_FN_PTR, ret, 0, NULL, NULL);
    s->prog->types[id].nfn_params = (uint32_t)nparams;
    s->prog->types[id].fn_params = copy;
    return id;
}

static TypeId intern_handle_type(Sema *s, TypeKind kind, TypeId payload) {
    TypeId found;
    if (kind == TY_CHAN && payload == TID_I64) {
        return TID_CHAN;
    }
    if (kind == TY_ATOMIC && payload == TID_I64) {
        return TID_ATOMIC;
    }
    found = type_map_find_base(s, kind, payload, 0);
    if (found != TID_INVALID) {
        return found;
    }
    return sema_add_type(s, kind, payload, 0, NULL, NULL);
}

static bool validate_handle_payload(Sema *s, TypeKind kind, TypeId payload,
                                    size_t off) {
    TypeKind pk;
    if (payload == TID_INVALID || (size_t)payload >= s->prog->ntypes) {
        diag_set(s->diag, E0343, off, "invalid handle payload type");
        return false;
    }
    pk = type_kind(s, payload);
    if (pk == TY_VOID) {
        diag_set(s->diag, E0319, off, NULL);
        return false;
    }
    if (pk == TY_THREAD) {
        diag_set(s->diag, E0343, off,
                 "Thread cannot be stored in a concurrency payload");
        return false;
    }
    if (pk == TY_REF_SHARED || pk == TY_REF_MUT) {
        diag_set(s->diag, E0327, off,
                 "references cannot be used as concurrency payloads");
        return false;
    }
    if (type_needs_drop(s, payload)) {
        diag_set(s->diag, E0349, off,
                 "drop types cannot be stored in concurrency payloads");
        return false;
    }
    if (kind == TY_ATOMIC) {
        if (!(payload == TID_BOOL || payload == TID_I32 ||
              payload == TID_I64 || payload == TID_U32 ||
              payload == TID_U64)) {
            diag_set(s->diag, E0343, off,
                     "atomic payload must be bool or an integer type");
            return false;
        }
        return true;
    }
    if (!type_is_send_id(s, payload)) {
        diag_set(s->diag, E0332, off, NULL);
        return false;
    }
    return true;
}


static bool resolve_type(Sema *s, TypeRef *tr, bool allow_ref);

static bool type_decl_lookup(const Sema *s, Ident name, StructDecl **out_s,
                             EnumDecl **out_e, bool *out_is_struct) {
    StructDecl *sd = (StructDecl *)name_map_get(&s->struct_names, name);
    EnumDecl *ed;
    if (sd != NULL) {
        if (out_s != NULL) {
            *out_s = sd;
        }
        if (out_e != NULL) {
            *out_e = NULL;
        }
        if (out_is_struct != NULL) {
            *out_is_struct = true;
        }
        return true;
    }
    ed = (EnumDecl *)name_map_get(&s->enum_names, name);
    if (ed != NULL) {
        if (out_s != NULL) {
            *out_s = NULL;
        }
        if (out_e != NULL) {
            *out_e = ed;
        }
        if (out_is_struct != NULL) {
            *out_is_struct = false;
        }
        return true;
    }
    return false;
}

static bool sema_push_struct(Sema *s, StructDecl *sd) {
    if (s->prog->nstructs == s->prog->structs_cap) {
        size_t new_cap = s->prog->structs_cap == 0 ? 8
                                                   : s->prog->structs_cap * 2;
        if (new_cap < s->prog->structs_cap) {
            return false;
        }
        s->prog->structs = (StructDecl **)arena_grow(
            s->arena, s->prog->structs, s->prog->nstructs, new_cap,
            sizeof(StructDecl *));
        s->prog->structs_cap = new_cap;
    }
    s->prog->structs[s->prog->nstructs++] = sd;
    return true;
}

static bool sema_push_enum(Sema *s, EnumDecl *ed) {
    if (s->prog->nenums == s->prog->enums_cap) {
        size_t new_cap = s->prog->enums_cap == 0 ? 8
                                                 : s->prog->enums_cap * 2;
        if (new_cap < s->prog->enums_cap) {
            return false;
        }
        s->prog->enums = (EnumDecl **)arena_grow(
            s->arena, s->prog->enums, s->prog->nenums, new_cap,
            sizeof(EnumDecl *));
        s->prog->enums_cap = new_cap;
    }
    s->prog->enums[s->prog->nenums++] = ed;
    return true;
}

/* ------------------------------------------------------------------ */
/* Trait and constraint helpers                                       */
/* ------------------------------------------------------------------ */

typedef struct TraitSolve {
    struct {
        Ident trait;
        TypeId type;
        TypeId args[AEGIR_MAX_GENERIC_PARAMS];
        size_t nargs;
    } stack[64];
    size_t depth;
} TraitSolve;

typedef enum TPatKind {
    TP_VAR = 0,
    TP_BUILTIN,
    TP_NAMED,
    TP_REF,
    TP_ARRAY
} TPatKind;

typedef struct TPat {
    TPatKind kind;
    int var;
    bool rigid;
    TypeKind builtin;
    const void *decl;
    int special; /* 1 Thread, 2 buf */
    bool ref_mut;
    uint32_t array_len;
    struct TPat *child;
    struct TPat **args;
    size_t nargs;
} TPat;

typedef struct TPatCtx {
    Sema *s;
    GenericParamDecl *p1;
    size_t n1;
    int base1;
    GenericParamDecl *p2;
    size_t n2;
    int base2;
    bool allow_self;
    TPat *self_pat;
    bool rigid_vars;
    bool ok;
    const TraitDecl *trait_sub;
    const ImplDecl *impl_sub;
} TPatCtx;

static int generic_param_index(GenericParamDecl *params, size_t n,
                               Ident name) {
    size_t i;
    if (params == NULL) {
        return -1;
    }
    for (i = 0; i < n; i++) {
        if (ident_eq(params[i].name, name)) {
            return (int)i;
        }
    }
    return -1;
}

static GenericParamDecl *lookup_generic_param(GenericParamDecl *p1, size_t n1,
                                              GenericParamDecl *p2, size_t n2,
                                              Ident name) {
    int idx = generic_param_index(p1, n1, name);
    if (idx >= 0) {
        return &p1[idx];
    }
    idx = generic_param_index(p2, n2, name);
    if (idx >= 0) {
        return &p2[idx];
    }
    return NULL;
}

static TraitDecl *trait_lookup_name(const Sema *s, Ident name) {
    return (TraitDecl *)name_map_get(&s->trait_names, name);
}

static AssocTypeDecl *trait_assoc_lookup_direct(const TraitDecl *td,
                                                Ident name) {
    size_t i;
    if (td == NULL) {
        return NULL;
    }
    for (i = 0; i < td->nassoc_types; i++) {
        if (ident_eq(td->assoc_types[i].name, name)) {
            return &td->assoc_types[i];
        }
    }
    return NULL;
}

static bool trait_find_assoc_decl(const Sema *s, const TraitDecl *td,
                                  Ident name, size_t depth) {
    size_t i;
    if (td == NULL || depth > 64u) {
        return false;
    }
    if (trait_assoc_lookup_direct(td, name) != NULL) {
        return true;
    }
    for (i = 0; i < td->nsupertraits; i++) {
        TraitDecl *st = trait_lookup_name(s, td->supertraits[i].name);
        if (st != NULL && trait_find_assoc_decl(s, st, name, depth + 1u)) {
            return true;
        }
    }
    return false;
}

static TraitDecl *trait_declaring_assoc(const Sema *s, TraitDecl *td,
                                        Ident name, size_t depth) {
    size_t i;
    if (td == NULL || depth > 64u) {
        return NULL;
    }
    if (trait_assoc_lookup_direct(td, name) != NULL) {
        return td;
    }
    for (i = 0; i < td->nsupertraits; i++) {
        TraitDecl *st = trait_lookup_name(s, td->supertraits[i].name);
        TraitDecl *found = trait_declaring_assoc(s, st, name, depth + 1u);
        if (found != NULL) {
            return found;
        }
    }
    return NULL;
}


static bool validate_typeref_semantics(Sema *s, TypeRef *tr, bool allow_self,
                                       GenericParamDecl *p1, size_t n1,
                                       GenericParamDecl *p2, size_t n2,
                                       bool allow_ref, bool allow_void);
static bool resolve_type_arg_for_param(Sema *s, const TypeRef *tr,
                                       GenericParamDecl *param,
                                       bool allow_ref, TypeId *out);

static bool validate_typeref_with_kind(Sema *s, TypeRef *tr,
                                       GenericParamDecl *expected,
                                       bool allow_self,
                                       GenericParamDecl *p1, size_t n1,
                                       GenericParamDecl *p2, size_t n2) {
    if (expected != NULL && expected->kind_arity > 0) {
        if (tr->is_ref || tr->is_slice || tr->is_ptr || tr->is_array ||
            tr->is_projection) {
            diag_set(s->diag, E0422, tr->span.offset,
                     "higher-kinded type argument must be a type constructor");
            return false;
        }
        if (!tr->is_named) {
            diag_set(s->diag, E0422, tr->base_span.offset,
                     "higher-kinded type argument must be a type constructor");
            return false;
        }
        if (tr->ntype_args == 0) {
            GenericParamDecl *gp = lookup_generic_param(p1, n1, p2, n2,
                                                        tr->name);
            if (gp != NULL) {
                if (gp->kind_arity != expected->kind_arity) {
                    diag_set(s->diag, E0422, tr->base_span.offset,
                             "type constructor kind mismatch");
                    return false;
                }
                return true;
            }
            {
                StructDecl *sd = NULL;
                EnumDecl *ed = NULL;
                bool is_struct = false;
                size_t arity;
                if (type_decl_lookup(s, tr->name, &sd, &ed, &is_struct)) {
                    arity = is_struct ? sd->ntype_params : ed->ntype_params;
                    if (arity == expected->kind_arity) {
                        if (!require_visible(s,
                                             is_struct ? sd->name_offset
                                                       : ed->name_offset,
                                             is_struct ? sd->is_pub
                                                       : ed->is_pub,
                                             tr->base_span.offset)) {
                            return false;
                        }
                        return true;
                    }
                }
            }
            diag_set(s->diag, E0422, tr->base_span.offset,
                     "higher-kinded type argument must be a type constructor");
            return false;
        }
        diag_set(s->diag, E0422, tr->base_span.offset,
                 "higher-kinded type argument must be a type constructor");
        return false;
    }
    return validate_typeref_semantics(s, tr, allow_self, p1, n1, p2, n2,
                                      false, false);
}

static bool validate_generic_param_bounds(Sema *s, GenericParamDecl *params,
                                          size_t nparams,
                                          GenericParamDecl *outer,
                                          size_t nouter, bool allow_self) {
    size_t i;
    for (i = 0; i < nparams; i++) {
        size_t bi;
        GenericParamDecl *gp = &params[i];
        if (gp->kind_arity > 0 && gp->nbounds > 0) {
            diag_set(s->diag, E0422, gp->bounds[0].offset,
                     "bounds on higher-kinded type parameters are unsupported");
            return false;
        }
        for (bi = 0; bi < gp->nbounds; bi++) {
            TraitBoundRef *b = &gp->bounds[bi];
            size_t bj;
            TraitDecl *bd;
            bd = trait_lookup_name(s, b->name);
            if (bd == NULL) {
                diag_set(s->diag, E0362, b->offset,
                         "unknown trait in bound");
                return false;
            }
            if (!require_visible(s, bd->name_offset, bd->is_pub, b->offset)) {
                return false;
            }
            if (b->ntype_args != bd->ntype_params) {
                diag_set(s->diag, E0421, b->offset,
                         "wrong number of trait arguments");
                return false;
            }
            for (bj = 0; bj < b->ntype_args; bj++) {
                if (!validate_typeref_with_kind(s, &b->type_args[bj],
                                                &bd->type_params[bj],
                                                allow_self, params, nparams,
                                                outer, nouter)) {
                    return false;
                }
            }
            for (bj = 0; bj < bi; bj++) {
                if (ident_eq(gp->bounds[bj].name, b->name)) {
                    diag_set(s->diag, E0362, b->offset,
                             "duplicate trait bound");
                    return false;
                }
            }
        }
    }
    return true;
}

static bool trait_implies_depth(const Sema *s, const TraitDecl *from,
                                Ident want, size_t depth) {
    size_t i;
    if (from == NULL || depth > 64u) {
        return false;
    }
    if (ident_eq(from->name, want)) {
        return true;
    }
    for (i = 0; i < from->nsupertraits; i++) {
        TraitDecl *st = trait_lookup_name(s, from->supertraits[i].name);
        if (st != NULL && trait_implies_depth(s, st, want, depth + 1u)) {
            return true;
        }
    }
    return false;
}

static bool trait_implies(const Sema *s, const TraitDecl *from, Ident want) {
    return trait_implies_depth(s, from, want, 0);
}

static bool validate_typeref_semantics(Sema *s, TypeRef *tr, bool allow_self,
                                       GenericParamDecl *p1, size_t n1,
                                       GenericParamDecl *p2, size_t n2,
                                       bool allow_ref, bool allow_void) {
    TypeKind ek;
    size_t i;
    if (tr->is_ref) {
        if (!allow_ref) {
            diag_set(s->diag, E0327, tr->span.offset, NULL);
            return false;
        }
        if (tr->is_array) {
            diag_set(s->diag, E0343, tr->span.offset,
                     "arrays cannot be the base of a reference type");
            return false;
        }
    }
    if (tr->is_projection) {
        if (tr->is_named) {
            Ident bnm = tr->name;
            if (allow_self && ident_eq_cstr(bnm, "Self", 4)) {
                if (tr->ntype_args != 0) {
                    diag_set(s->diag, E0422, tr->base_span.offset,
                             "Self cannot take type arguments");
                    return false;
                }
                if (s->cur_trait != NULL &&
                    !trait_find_assoc_decl(s, s->cur_trait, tr->projection,
                                           0)) {
                    diag_set(s->diag, E0420, tr->projection_offset,
                             "unknown associated type");
                    return false;
                }
                if (s->cur_trait == NULL && s->cur_impl != NULL) {
                    if (s->cur_impl->is_inherent ||
                        s->cur_impl->trait == NULL ||
                        !trait_find_assoc_decl(s, s->cur_impl->trait,
                                               tr->projection, 0)) {
                        diag_set(s->diag, E0420, tr->projection_offset,
                                 "unknown associated type");
                        return false;
                    }
                }
            } else {
                GenericParamDecl *gp = lookup_generic_param(p1, n1, p2, n2,
                                                            bnm);
                if (gp != NULL) {
                    size_t bi;
                    bool found = false;
                    if (gp->kind_arity > 0) {
                        if (tr->ntype_args != gp->kind_arity) {
                            diag_set(s->diag, E0422, tr->base_span.offset,
                                     "invalid higher-kinded type application");
                            return false;
                        }
                    } else if (tr->ntype_args != 0) {
                        diag_set(s->diag, E0422, tr->base_span.offset,
                                 "type parameter does not accept type arguments");
                        return false;
                    }
                    for (bi = 0; bi < gp->nbounds; bi++) {
                        TraitDecl *bd = trait_lookup_name(s,
                                                          gp->bounds[bi].name);
                        if (bd != NULL &&
                            trait_find_assoc_decl(s, bd, tr->projection, 0)) {
                            found = true;
                            break;
                        }
                    }
                    if (!found) {
                        diag_set(s->diag, E0420, tr->projection_offset,
                                 "unknown associated type");
                        return false;
                    }
                    for (i = 0; i < tr->ntype_args; i++) {
                        if (!validate_typeref_semantics(s, &tr->type_args[i],
                                                        allow_self, p1, n1,
                                                        p2, n2, false,
                                                        false)) {
                            return false;
                        }
                    }
                } else if (trait_lookup_name(s, bnm) != NULL) {
                    diag_set(s->diag, E0420, tr->projection_offset,
                             "trait projections are unsupported");
                    return false;
                } else if (ident_eq_cstr(bnm, "Thread", 6) ||
                           ident_eq_cstr(bnm, "buf", 3)) {
                    diag_set(s->diag, E0420, tr->projection_offset,
                             "unknown associated type");
                    return false;
                } else {
                    TypeRef base = *tr;
                    base.is_projection = false;
                    base.is_ref = false;
                    base.is_array = false;
                    base.is_slice = false;
                    base.is_ptr = false;
                    if (!validate_typeref_semantics(s, &base, allow_self,
                                                    p1, n1, p2, n2, false,
                                                    false)) {
                        return false;
                    }
                }
            }
        } else if (tr->builtin == TY_VOID && !allow_void) {
            diag_set(s->diag, E0319, tr->base_span.offset, NULL);
            return false;
        }
    } else if (tr->is_named) {
        Ident nm = tr->name;
        GenericParamDecl *gp = NULL;
        if (allow_self && ident_eq_cstr(nm, "Self", 4)) {
            if (tr->ntype_args != 0) {
                diag_set(s->diag, E0422, tr->base_span.offset,
                         "Self cannot take type arguments");
                return false;
            }
        } else if ((gp = lookup_generic_param(p1, n1, p2, n2, nm)) != NULL) {
            if (gp->kind_arity > 0) {
                if (tr->ntype_args != gp->kind_arity) {
                    diag_set(s->diag, E0422, tr->base_span.offset,
                             "invalid higher-kinded type application");
                    return false;
                }
                for (i = 0; i < tr->ntype_args; i++) {
                    if (!validate_typeref_semantics(s, &tr->type_args[i],
                                                    allow_self, p1, n1, p2,
                                                    n2, false, false)) {
                        return false;
                    }
                }
            } else if (tr->ntype_args != 0) {
                diag_set(s->diag, E0422, tr->base_span.offset,
                         "type parameter does not accept type arguments");
                return false;
            }
        } else if (ident_eq_cstr(nm, "Thread", 6) ||
                   ident_eq_cstr(nm, "buf", 3)) {
            if (tr->ntype_args != 0) {
                diag_set(s->diag, E0342, tr->base_span.offset,
                         "type takes no type arguments");
                return false;
            }
        } else if (trait_lookup_name(s, nm) != NULL) {
            TraitDecl *td_vis = trait_lookup_name(s, nm);
            if (!require_visible(s, td_vis->name_offset, td_vis->is_pub,
                                 tr->base_span.offset)) {
                return false;
            }
            diag_set(s->diag, E0366, tr->base_span.offset,
                     "traits cannot be used as value types (trait objects are unsupported)");
            return false;
        } else {
            StructDecl *sd = NULL;
            EnumDecl *ed = NULL;
            bool is_struct = false;
            size_t expect_args;
            GenericParamDecl *expect_params;
            if (!type_decl_lookup(s, nm, &sd, &ed, &is_struct)) {
                diag_set(s->diag, E0303, tr->base_span.offset, NULL);
                return false;
            }
            if (!require_visible(s, is_struct ? sd->name_offset : ed->name_offset,
                                 is_struct ? sd->is_pub : ed->is_pub,
                                 tr->base_span.offset)) {
                return false;
            }
            expect_args = is_struct ? sd->ntype_params : ed->ntype_params;
            expect_params = is_struct ? sd->type_params : ed->type_params;
            if (tr->ntype_args != expect_args) {
                diag_set(s->diag, E0342, tr->base_span.offset,
                         "wrong number of type arguments");
                return false;
            }
            for (i = 0; i < tr->ntype_args; i++) {
                if (!validate_typeref_with_kind(s, &tr->type_args[i],
                                                &expect_params[i],
                                                allow_self, p1, n1, p2, n2)) {
                    return false;
                }
            }
        }
    } else if (tr->builtin == TY_VOID && !allow_void) {
        diag_set(s->diag, E0319, tr->base_span.offset, NULL);
        return false;
    }
    if (tr->is_array) {
        bool defer_elem = false;
        if (tr->is_projection) {
            defer_elem = true;
        } else if (tr->is_named) {
            GenericParamDecl *gp = lookup_generic_param(p1, n1, p2, n2,
                                                        tr->name);
            if (allow_self && ident_eq_cstr(tr->name, "Self", 4)) {
                defer_elem = true;
            } else if (gp != NULL) {
                if (gp->kind_arity > 0 && tr->ntype_args > 0) {
                    defer_elem = true;
                }
            } else if (ident_eq_cstr(tr->name, "Thread", 6) ||
                       ident_eq_cstr(tr->name, "buf", 3)) {
                diag_set(s->diag, E0343, tr->base_span.offset,
                         "array element type must be Copy scalar or str");
                return false;
            } else {
                diag_set(s->diag, E0343, tr->base_span.offset,
                         "array element type must be Copy scalar or str");
                return false;
            }
        } else {
            ek = tr->builtin;
            if (ek == TY_VOID) {
                diag_set(s->diag, E0319, tr->base_span.offset, NULL);
                return false;
            }
            if (!typekind_is_copy_scalar(ek)) {
                diag_set(s->diag, E0343, tr->base_span.offset,
                         "array element type must be Copy scalar or str");
                return false;
            }
        }
        (void)defer_elem;
        if (tr->array_len == 0 || tr->array_len > AEGIR_MAX_ARRAY_LEN) {
            diag_set(s->diag, E0343, tr->span.offset,
                     "array length must be 1..65536");
            return false;
        }
    }
    return true;
}

static TPat *tpat_new(TPatCtx *ctx, TPatKind kind) {
    TPat *p = (TPat *)arena_alloc(ctx->s->arena, sizeof(TPat));
    memset(p, 0, sizeof(*p));
    p->kind = kind;
    return p;
}

static TPat *build_tpat(TPatCtx *ctx, const TypeRef *tr) {
    TPat *base = NULL;
    if (!ctx->ok || tr == NULL) {
        ctx->ok = false;
        return NULL;
    }
    if (tr->is_named) {
        int idx;
        if (ctx->allow_self && ident_eq_cstr(tr->name, "Self", 4)) {
            if (ctx->self_pat == NULL) {
                ctx->ok = false;
                return NULL;
            }
            base = ctx->self_pat;
        } else if (ctx->trait_sub != NULL && ctx->impl_sub != NULL &&
                   (idx = generic_param_index(ctx->trait_sub->type_params,
                                              ctx->trait_sub->ntype_params,
                                              tr->name)) >= 0) {
            if ((size_t)idx >= ctx->impl_sub->ntrait_args ||
                tr->ntype_args != 0) {
                ctx->ok = false;
                return NULL;
            }
            {
                TPatCtx sub = *ctx;
                sub.trait_sub = NULL;
                sub.impl_sub = NULL;
                base = build_tpat(&sub, &ctx->impl_sub->trait_args[idx]);
                if (!sub.ok) {
                    ctx->ok = false;
                    return NULL;
                }
            }
        } else if ((idx = generic_param_index(ctx->p1, ctx->n1,
                                              tr->name)) >= 0) {
            base = tpat_new(ctx, TP_VAR);
            base->var = ctx->base1 + idx;
            base->rigid = ctx->rigid_vars;
        } else if ((idx = generic_param_index(ctx->p2, ctx->n2,
                                              tr->name)) >= 0) {
            base = tpat_new(ctx, TP_VAR);
            base->var = ctx->base2 + idx;
            base->rigid = ctx->rigid_vars;
        } else if (ident_eq_cstr(tr->name, "Thread", 6)) {
            base = tpat_new(ctx, TP_NAMED);
            base->special = 1;
        } else if (ident_eq_cstr(tr->name, "buf", 3)) {
            base = tpat_new(ctx, TP_NAMED);
            base->special = 2;
        } else {
            StructDecl *sd = NULL;
            EnumDecl *ed = NULL;
            bool is_struct = false;
            size_t i;
            if (!type_decl_lookup(ctx->s, tr->name, &sd, &ed, &is_struct)) {
                ctx->ok = false;
                return NULL;
            }
            base = tpat_new(ctx, TP_NAMED);
            base->decl = is_struct ? (const void *)sd : (const void *)ed;
            base->nargs = tr->ntype_args;
            if (tr->ntype_args > 0) {
                base->args = (TPat **)arena_alloc(
                    ctx->s->arena, tr->ntype_args * sizeof(TPat *));
                for (i = 0; i < tr->ntype_args; i++) {
                    base->args[i] = build_tpat(ctx, &tr->type_args[i]);
                    if (!ctx->ok) {
                        return NULL;
                    }
                }
            }
        }
    } else {
        base = tpat_new(ctx, TP_BUILTIN);
        base->builtin = tr->builtin;
    }
    if (tr->is_ref) {
        TPat *r = tpat_new(ctx, TP_REF);
        r->child = base;
        r->ref_mut = tr->ref_mut;
        base = r;
    }
    if (tr->is_array) {
        TPat *a = tpat_new(ctx, TP_ARRAY);
        a->child = base;
        a->array_len = tr->array_len;
        base = a;
    }
    return base;
}

static bool tpat_equal(const TPat *a, const TPat *b) {
    size_t i;
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case TP_VAR:
        return a->var == b->var;
    case TP_BUILTIN:
        return a->builtin == b->builtin;
    case TP_NAMED:
        if (a->special != b->special || a->decl != b->decl ||
            a->nargs != b->nargs) {
            return false;
        }
        for (i = 0; i < a->nargs; i++) {
            if (!tpat_equal(a->args[i], b->args[i])) {
                return false;
            }
        }
        return true;
    case TP_REF:
        return a->ref_mut == b->ref_mut &&
               tpat_equal(a->child, b->child);
    case TP_ARRAY:
        return a->array_len == b->array_len &&
               tpat_equal(a->child, b->child);
    }
    return false;
}

static TPat *tpat_deref(TPat *p, TPat **bindings) {
    while (p != NULL && p->kind == TP_VAR && !p->rigid &&
           bindings[p->var] != NULL) {
        p = bindings[p->var];
    }
    return p;
}

static bool tpat_occurs(TPat *p, int var, TPat **bindings) {
    size_t i;
    p = tpat_deref(p, bindings);
    if (p == NULL) {
        return false;
    }
    if (p->kind == TP_VAR) {
        return !p->rigid && p->var == var;
    }
    if (p->child != NULL && tpat_occurs(p->child, var, bindings)) {
        return true;
    }
    for (i = 0; i < p->nargs; i++) {
        if (tpat_occurs(p->args[i], var, bindings)) {
            return true;
        }
    }
    return false;
}

static bool tpat_unify(TPat *a, TPat *b, TPat **bindings) {
    size_t i;
    a = tpat_deref(a, bindings);
    b = tpat_deref(b, bindings);
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a == b) {
        return true;
    }
    if (a->kind == TP_VAR && a->rigid) {
        if (b->kind == TP_VAR && b->rigid) {
            return a->var == b->var;
        }
        if (b->kind == TP_VAR && !b->rigid) {
            if (tpat_occurs(a, b->var, bindings)) {
                return false;
            }
            bindings[b->var] = a;
            return true;
        }
        return false;
    }
    if (b->kind == TP_VAR && b->rigid) {
        if (a->kind == TP_VAR && !a->rigid) {
            if (tpat_occurs(b, a->var, bindings)) {
                return false;
            }
            bindings[a->var] = b;
            return true;
        }
        return false;
    }
    if (a->kind == TP_VAR) {
        if (tpat_occurs(b, a->var, bindings)) {
            return false;
        }
        bindings[a->var] = b;
        return true;
    }
    if (b->kind == TP_VAR) {
        if (tpat_occurs(a, b->var, bindings)) {
            return false;
        }
        bindings[b->var] = a;
        return true;
    }
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case TP_BUILTIN:
        return a->builtin == b->builtin;
    case TP_NAMED:
        if (a->special != b->special || a->decl != b->decl ||
            a->nargs != b->nargs) {
            return false;
        }
        for (i = 0; i < a->nargs; i++) {
            if (!tpat_unify(a->args[i], b->args[i], bindings)) {
                return false;
            }
        }
        return true;
    case TP_REF:
        return a->ref_mut == b->ref_mut &&
               tpat_unify(a->child, b->child, bindings);
    case TP_ARRAY:
        return a->array_len == b->array_len &&
               tpat_unify(a->child, b->child, bindings);
    case TP_VAR:
        break;
    }
    return false;
}

static void tpat_ctx_init(TPatCtx *ctx, Sema *s, GenericParamDecl *p1,
                          size_t n1, int base1) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->s = s;
    ctx->p1 = p1;
    ctx->n1 = n1;
    ctx->base1 = base1;
    ctx->ok = true;
}

static bool impl_targets_overlap(Sema *s, ImplDecl *a, ImplDecl *b) {
    TPatCtx ca;
    TPatCtx cb;
    TPat *pa;
    TPat *pb;
    TPat *bindings[24];
    size_t i;
    size_t nargs;
    if (a->trait != b->trait) {
        return false;
    }
    memset(bindings, 0, sizeof(bindings));
    tpat_ctx_init(&ca, s, a->type_params, a->ntype_params, 0);
    tpat_ctx_init(&cb, s, b->type_params, b->ntype_params,
                  (int)a->ntype_params);
    pa = build_tpat(&ca, &a->target);
    pb = build_tpat(&cb, &b->target);
    if (!ca.ok || !cb.ok || pa == NULL || pb == NULL) {
        return false;
    }
    if (!tpat_unify(pa, pb, bindings)) {
        return false;
    }
    nargs = a->trait != NULL ? a->trait->ntype_params : 0;
    if (a->ntrait_args != nargs || b->ntrait_args != nargs) {
        return false;
    }
    for (i = 0; i < nargs; i++) {
        TPat *ta = build_tpat(&ca, &a->trait_args[i]);
        TPat *tb = build_tpat(&cb, &b->trait_args[i]);
        if (!ca.ok || !cb.ok || ta == NULL || tb == NULL) {
            return false;
        }
        if (!tpat_unify(ta, tb, bindings)) {
            return false;
        }
    }
    return true;
}

static bool impl_trait_args_overlap(Sema *s, ImplDecl *a, ImplDecl *b) {
    size_t i;
    if (a->ntrait_args != b->ntrait_args) {
        return false;
    }
    for (i = 0; i < a->ntrait_args; i++) {
        TPatCtx ca;
        TPatCtx cb;
        TPat *pa;
        TPat *pb;
        TPat *bindings[16];
        memset(bindings, 0, sizeof(bindings));
        tpat_ctx_init(&ca, s, a->type_params, a->ntype_params, 0);
        tpat_ctx_init(&cb, s, b->type_params, b->ntype_params,
                      (int)a->ntype_params);
        pa = build_tpat(&ca, &a->trait_args[i]);
        pb = build_tpat(&cb, &b->trait_args[i]);
        if (!ca.ok || !cb.ok || pa == NULL || pb == NULL ||
            !tpat_unify(pa, pb, bindings)) {
            return false;
        }
    }
    return true;
}

/* Match one impl target TypeRef shape against a concrete TypeId, binding the
 * impl's type parameters. Returns false on structural mismatch. */
static bool match_target_tr(const Sema *s, const ImplDecl *impl,
                            const TypeRef *tr, TypeId ty, TypeId *bindings) {
    size_t i;
    if ((size_t)ty >= s->prog->ntypes) {
        return false;
    }
    if (tr->is_projection) {
        return false;
    }
    if (tr->is_ref) {
        TypeKind k = type_kind(s, ty);
        TypeRef base = *tr;
        if (k != TY_REF_SHARED && k != TY_REF_MUT) {
            return false;
        }
        if ((k == TY_REF_MUT) != tr->ref_mut) {
            return false;
        }
        base.is_ref = false;
        return match_target_tr(s, impl, &base, type_def(s, ty)->base, bindings);
    }
    if (tr->is_array) {
        const TypeDef *td = type_def(s, ty);
        TypeRef base = *tr;
        if (td->kind != TY_ARRAY || td->array_len != tr->array_len) {
            return false;
        }
        base.is_array = false;
        return match_target_tr(s, impl, &base, td->base, bindings);
    }
    if (tr->is_named) {
        int idx = generic_param_index(impl->type_params,
                                      impl->ntype_params, tr->name);
        if (idx >= 0) {
            if (tr->ntype_args != 0) {
                return false;
            }
            if (bindings[idx] == TID_INVALID) {
                bindings[idx] = ty;
            } else if (bindings[idx] != ty) {
                return false;
            }
            return true;
        }
        if (ident_eq_cstr(tr->name, "Thread", 6)) {
            return ty == TID_THREAD && tr->ntype_args == 0;
        }
        if (ident_eq_cstr(tr->name, "buf", 3)) {
            return ty == TID_BUF && tr->ntype_args == 0;
        }
        {
            StructDecl *sd = NULL;
            EnumDecl *ed = NULL;
            bool is_struct = false;
            if (!type_decl_lookup(s, tr->name, &sd, &ed, &is_struct)) {
                return false;
            }
            if (tr->ntype_args == 0 && type_kind(s, ty) == TY_CTOR) {
                const TypeDef *ctd = type_def(s, ty);
                if (is_struct) {
                    return ctd->st == sd &&
                           ctd->ctor_arity == sd->ntype_params;
                }
                return ctd->en == ed &&
                       ctd->ctor_arity == ed->ntype_params;
            }
            if (is_struct) {
                const StructDecl *csd;
                const StructDecl *base;
                if (type_kind(s, ty) != TY_STRUCT) {
                    return false;
                }
                csd = type_def(s, ty)->st;
                if (csd == NULL) {
                    return false;
                }
                base = csd->origin != NULL ? csd->origin : csd;
                if (base != sd || tr->ntype_args != base->ntype_params) {
                    return false;
                }
                if (base->ntype_params > 0 && csd->origin != NULL) {
                    for (i = 0; i < tr->ntype_args; i++) {
                        if (!match_target_tr(s, impl, &tr->type_args[i],
                                             csd->type_arg_ids[i], bindings)) {
                            return false;
                        }
                    }
                }
                return true;
            } else {
                const EnumDecl *ced;
                const EnumDecl *base;
                if (type_kind(s, ty) != TY_ENUM) {
                    return false;
                }
                ced = type_def(s, ty)->en;
                if (ced == NULL) {
                    return false;
                }
                base = ced->origin != NULL ? ced->origin : ced;
                if (base != ed || tr->ntype_args != base->ntype_params) {
                    return false;
                }
                if (base->ntype_params > 0 && ced->origin != NULL) {
                    for (i = 0; i < tr->ntype_args; i++) {
                        if (!match_target_tr(s, impl, &tr->type_args[i],
                                             ced->type_arg_ids[i], bindings)) {
                            return false;
                        }
                    }
                }
                return true;
            }
        }
    }
    return ty == (TypeId)tr->builtin;
}

static bool match_impl_target_concrete(const Sema *s, const ImplDecl *impl,
                                       TypeId ty, TypeId *bindings) {
    size_t i;
    for (i = 0; i < impl->ntype_params; i++) {
        bindings[i] = TID_INVALID;
    }
    if (!match_target_tr(s, impl, &impl->target, ty, bindings)) {
        return false;
    }
    for (i = 0; i < impl->ntype_params; i++) {
        if (bindings[i] == TID_INVALID) {
            return false;
        }
    }
    return true;
}

static bool require_trait_impl_ex(Sema *s, TypeId ty, Ident trait_name,
                                  const TypeId *trait_args, size_t ntrait_args,
                                  size_t off, TraitSolve *ts, bool emit);

static bool resolve_bound_args_current(Sema *s, const TraitBoundRef *b,
                                       size_t off, TypeId *out,
                                       size_t *nout, bool emit) {
    TraitDecl *bd = trait_lookup_name(s, b->name);
    size_t i;
    *nout = 0;
    if (bd == NULL) {
        if (emit) {
            diag_set(s->diag, E0362, off, "unknown trait");
        }
        return false;
    }
    if (b->ntype_args != bd->ntype_params) {
        if (emit) {
            diag_set(s->diag, E0421, off,
                     "wrong number of trait arguments");
        }
        return false;
    }
    for (i = 0; i < bd->ntype_params; i++) {
        if (!resolve_type_arg_for_param(s, &b->type_args[i],
                                        &bd->type_params[i], false,
                                        &out[i])) {
            return false;
        }
    }
    *nout = bd->ntype_params;
    return true;
}

static bool resolve_bound_args_for_impl(Sema *s, const TraitBoundRef *b,
                                        ImplDecl *impl,
                                        const TypeId *bindings, size_t off,
                                        TypeId *out, size_t *nout,
                                        bool emit) {
    bool ok;
    bool pushed = false;
    if (impl != NULL && impl->ntype_params > 0 && bindings != NULL) {
        sema_push_bind(s, impl->type_params, bindings, impl->ntype_params);
        pushed = true;
    }
    ok = resolve_bound_args_current(s, b, off, out, nout, emit);
    if (pushed) {
        sema_pop_bind(s);
    }
    return ok;
}

static bool impl_trait_args_match(Sema *s, ImplDecl *impl,
                                  const TypeId *bindings,
                                  const TypeId *req_args, size_t nreq) {
    size_t i;
    if (impl->trait == NULL || impl->trait->ntype_params != nreq) {
        return false;
    }
    if (impl->ntrait_args != nreq) {
        return false;
    }
    if (nreq == 0) {
        return true;
    }
    if (impl->ntype_params > 0) {
        sema_push_bind(s, impl->type_params, bindings, impl->ntype_params);
    }
    for (i = 0; i < nreq; i++) {
        TypeId got = TID_INVALID;
        if (!resolve_type_arg_for_param(s, &impl->trait_args[i],
                                        &impl->trait->type_params[i], false,
                                        &got)) {
            if (impl->ntype_params > 0) {
                sema_pop_bind(s);
            }
            return false;
        }
        if (got != req_args[i]) {
            if (impl->ntype_params > 0) {
                sema_pop_bind(s);
            }
            return false;
        }
    }
    if (impl->ntype_params > 0) {
        sema_pop_bind(s);
    }
    return true;
}

static bool impl_bounds_hold(Sema *s, ImplDecl *impl, const TypeId *bindings,
                             size_t off, TraitSolve *ts, bool emit) {
    size_t i;
    for (i = 0; i < impl->ntype_params; i++) {
        GenericParamDecl *gp = &impl->type_params[i];
        size_t bi;
        for (bi = 0; bi < gp->nbounds; bi++) {
            TypeId bargs[AEGIR_MAX_GENERIC_PARAMS];
            size_t nbargs = 0;
            if (!resolve_bound_args_for_impl(s, &gp->bounds[bi], impl,
                                             bindings, off, bargs, &nbargs,
                                             emit)) {
                return false;
            }
            if (!require_trait_impl_ex(s, bindings[i],
                                       gp->bounds[bi].name, bargs, nbargs,
                                       off, ts, emit)) {
                return false;
            }
        }
    }
    return true;
}

static bool require_trait_impl_ex(Sema *s, TypeId ty, Ident trait_name,
                                  const TypeId *trait_args, size_t ntrait_args,
                                  size_t off, TraitSolve *ts, bool emit) {
    ImplIter it;
    ImplDecl *impl;
    TraitDecl *td;
    size_t i;
    int nmatch = 0;
    bool ok;
    if (ts->depth >= 64u || ntrait_args > AEGIR_MAX_GENERIC_PARAMS) {
        if (emit) {
            diag_set(s->diag, E0367, off, "recursive trait constraint");
        }
        return false;
    }
    td = trait_lookup_name(s, trait_name);
    if (td == NULL) {
        if (emit) {
            diag_set(s->diag, E0362, off, "unknown trait");
        }
        return false;
    }
    if (td->ntype_params != ntrait_args) {
        if (emit) {
            diag_set(s->diag, E0421, off,
                     "wrong number of trait arguments");
        }
        return false;
    }
    if (td == s->builtin_send || td == s->builtin_share ||
        td == s->builtin_copy) {
        bool marker_ok = td == s->builtin_send    ? type_is_send_id(s, ty)
                         : td == s->builtin_share ? type_is_share_id(s, ty)
                                                  : type_is_copy_id(s, ty);
        if (!marker_ok && emit) {
            diag_set(s->diag, E0363, off,
                     "type does not implement required trait");
        }
        return marker_ok;
    }
    for (i = 0; i < ts->depth; i++) {
        if (ts->stack[i].type == ty &&
            ident_eq(ts->stack[i].trait, trait_name) &&
            ts->stack[i].nargs == ntrait_args &&
            (ntrait_args == 0 ||
             memcmp(ts->stack[i].args, trait_args,
                    ntrait_args * sizeof(TypeId)) == 0)) {
            if (emit) {
                diag_set(s->diag, E0367, off, "recursive trait constraint");
            }
            return false;
        }
    }
    ts->stack[ts->depth].trait = trait_name;
    ts->stack[ts->depth].type = ty;
    ts->stack[ts->depth].nargs = ntrait_args;
    for (i = 0; i < ntrait_args; i++) {
        ts->stack[ts->depth].args[i] = trait_args[i];
    }
    ts->depth++;
    if (td->ntype_params > 0) {
        sema_push_bind(s, td->type_params, trait_args, ntrait_args);
        for (i = 0; i < td->ntype_params; i++) {
            GenericParamDecl *gp = &td->type_params[i];
            size_t bi;
            for (bi = 0; bi < gp->nbounds; bi++) {
                TypeId bargs[AEGIR_MAX_GENERIC_PARAMS];
                size_t nbargs = 0;
                if (!resolve_bound_args_current(s, &gp->bounds[bi], off,
                                                bargs, &nbargs, emit)) {
                    sema_pop_bind(s);
                    ts->depth--;
                    return false;
                }
                if (!require_trait_impl_ex(s, trait_args[i],
                                           gp->bounds[bi].name, bargs,
                                           nbargs, off, ts, emit)) {
                    sema_pop_bind(s);
                    ts->depth--;
                    return false;
                }
            }
        }
        sema_pop_bind(s);
    }
    impl_iter_trait(s, &it, td, ty, trait_args, ntrait_args);
    while ((impl = impl_iter_next(&it)) != NULL) {
        TypeId bindings[AEGIR_MAX_GENERIC_PARAMS];
        if (impl->is_inherent || impl->trait != td) {
            continue;
        }
        if (!decl_visible_from(s, impl->kw_offset, impl->is_pub)) {
            continue;
        }
        if (!match_impl_target_concrete(s, impl, ty, bindings)) {
            continue;
        }
        if (!impl_trait_args_match(s, impl, bindings, trait_args,
                                   ntrait_args)) {
            continue;
        }
        if (!impl_bounds_hold(s, impl, bindings, off, ts, false)) {
            continue;
        }
        nmatch++;
    }
    if (nmatch == 0) {
        ts->depth--;
        if (emit) {
            diag_set(s->diag, E0363, off,
                     "type does not implement required trait");
        }
        return false;
    }
    if (nmatch > 1) {
        ts->depth--;
        if (emit) {
            diag_set(s->diag, E0364, off,
                     "ambiguous trait implementation");
        }
        return false;
    }
    ok = true;
    if (td->nsupertraits > 0) {
        if (td->ntype_params > 0) {
            sema_push_bind(s, td->type_params, trait_args, ntrait_args);
        }
        for (i = 0; i < td->nsupertraits; i++) {
            TraitBoundRef *stb = &td->supertraits[i];
            TypeId sargs[AEGIR_MAX_GENERIC_PARAMS];
            size_t nsargs = 0;
            if (!resolve_bound_args_current(s, stb, off, sargs, &nsargs,
                                            emit) ||
                !require_trait_impl_ex(s, ty, stb->name, sargs, nsargs, off,
                                       ts, emit)) {
                ok = false;
                break;
            }
        }
        if (td->ntype_params > 0) {
            sema_pop_bind(s);
        }
    }
    ts->depth--;
    return ok;
}

static bool require_trait_impl_args(Sema *s, TypeId ty, Ident trait_name,
                                    const TypeId *trait_args, size_t nargs,
                                    size_t off) {
    TraitSolve ts;
    memset(&ts, 0, sizeof(ts));
    return require_trait_impl_ex(s, ty, trait_name, trait_args, nargs, off,
                                 &ts, true);
}

static bool check_generic_bounds(Sema *s, GenericParamDecl *params,
                                 size_t nparams, const TypeId *args,
                                 const TypeRef *targs, size_t nargs,
                                 size_t site_off) {
    size_t i;
    bool ok = true;
    if (nparams == 0) {
        return true;
    }
    sema_push_bind(s, params, args, nparams);
    for (i = 0; i < nparams && ok; i++) {
        GenericParamDecl *gp = &params[i];
        size_t bi;
        for (bi = 0; bi < gp->nbounds && ok; bi++) {
            size_t off = (targs != NULL && i < nargs)
                             ? targs[i].span.offset
                             : site_off;
            TypeId bargs[AEGIR_MAX_GENERIC_PARAMS];
            size_t nbargs = 0;
            if (!resolve_bound_args_current(s, &gp->bounds[bi], off, bargs,
                                            &nbargs, true)) {
                ok = false;
                break;
            }
            if (!require_trait_impl_args(s, args[i], gp->bounds[bi].name,
                                         bargs, nbargs, off)) {
                ok = false;
                break;
            }
        }
    }
    sema_pop_bind(s);
    return ok;
}

static bool validate_impl_target_bounds(Sema *s, ImplDecl *impl,
                                        const TypeRef *tr, size_t depth);

static bool typeref_mentions_outer(const TypeRef *tr,
                                   GenericParamDecl *params, size_t nparams) {
    size_t i;
    if (tr == NULL) {
        return false;
    }
    if (tr->is_named && tr->ntype_args == 0 && !tr->is_projection &&
        generic_param_index(params, nparams, tr->name) >= 0) {
        return true;
    }
    for (i = 0; i < tr->ntype_args; i++) {
        if (typeref_mentions_outer(&tr->type_args[i], params, nparams)) {
            return true;
        }
    }
    return false;
}

static bool bound_args_mention_outer(const TraitBoundRef *b,
                                     GenericParamDecl *params,
                                     size_t nparams) {
    size_t i;
    for (i = 0; i < b->ntype_args; i++) {
        if (typeref_mentions_outer(&b->type_args[i], params, nparams)) {
            return true;
        }
    }
    return false;
}

static bool outer_bound_implies_pattern(Sema *s, ImplDecl *outer,
                                        GenericParamDecl *ogp,
                                        const TraitBoundRef *cand_bound) {
    size_t obi;
    TraitDecl *want = trait_lookup_name(s, cand_bound->name);
    for (obi = 0; obi < ogp->nbounds; obi++) {
        TraitBoundRef *ob = &ogp->bounds[obi];
        TraitDecl *have = trait_lookup_name(s, ob->name);
        if (have == NULL || !trait_implies(s, have, cand_bound->name)) {
            continue;
        }
        if (want == NULL || want->ntype_params == 0) {
            return true;
        }
        if (ob->ntype_args != want->ntype_params ||
            cand_bound->ntype_args != want->ntype_params) {
            continue;
        }
        {
            bool eq = true;
            size_t ci;
            for (ci = 0; ci < want->ntype_params && eq; ci++) {
                TPatCtx octx;
                TPat *op;
                TPat *cp;
                const TypeRef *a = &ob->type_args[ci];
                const TypeRef *b = &cand_bound->type_args[ci];
                tpat_ctx_init(&octx, s, outer->type_params,
                              outer->ntype_params, 0);
                octx.rigid_vars = true;
                op = build_tpat(&octx, a);
                cp = build_tpat(&octx, b);
                if (!octx.ok || op == NULL || cp == NULL ||
                    !tpat_equal(op, cp)) {
                    if (!(a->is_named && b->is_named &&
                          a->ntype_args == 0 && b->ntype_args == 0 &&
                          ident_eq(a->name, b->name))) {
                        eq = false;
                    }
                }
            }
            if (eq) {
                return true;
            }
        }
    }
    return false;
}

static bool symbolic_satisfies_trait(Sema *s, ImplDecl *outer,
                                     const TypeRef *arg,
                                     const TraitBoundRef *bound,
                                     size_t off, size_t depth) {
    ImplIter it;
    ImplDecl *cand_impl;
    Ident trait_name = bound->name;
    TraitDecl *want = trait_lookup_name(s, trait_name);
    TPat *pat;
    if (want == NULL) {
        diag_set(s->diag, E0362, off, "unknown trait");
        return false;
    }
    if (bound->ntype_args != want->ntype_params) {
        diag_set(s->diag, E0421, off, "wrong number of trait arguments");
        return false;
    }
    if (depth > 32u) {
        diag_set(s->diag, E0367, off, "recursive trait constraint");
        return false;
    }
    if (arg->is_named && !arg->is_ref && !arg->is_array &&
        arg->ntype_args == 0 && !arg->is_projection) {
        int idx = generic_param_index(outer->type_params,
                                      outer->ntype_params, arg->name);
        if (idx >= 0) {
            GenericParamDecl *gp = &outer->type_params[idx];
            size_t bi;
            for (bi = 0; bi < gp->nbounds; bi++) {
                if (outer_bound_implies_pattern(s, outer, gp, bound)) {
                    return true;
                }
            }
            diag_set(s->diag, E0363, arg->base_span.offset,
                     "type parameter bound does not imply required trait");
            return false;
        }
    }
    if (!typeref_mentions_outer(arg, outer->type_params,
                                outer->ntype_params) &&
        !bound_args_mention_outer(bound, outer->type_params,
                                  outer->ntype_params)) {
        TypeRef tmp = *arg;
        TypeId tid;
        TypeId bargs[AEGIR_MAX_GENERIC_PARAMS];
        size_t nbargs = 0;
        tmp.resolved = TID_INVALID;
        if (!resolve_type(s, &tmp, false)) {
            return false;
        }
        tid = tmp.resolved;
        if (!resolve_bound_args_for_impl(s, bound, outer, NULL,
                                         arg->span.offset, bargs, &nbargs,
                                         true)) {
            return false;
        }
        return require_trait_impl_args(s, tid, trait_name, bargs, nbargs,
                                       arg->span.offset);
    }
    {
        TPatCtx outer_ctx;
        TPatCtx cand;
        TPat *cpat;
        TPat *want_pats[AEGIR_MAX_GENERIC_PARAMS];
        TPat *bindings[24];
        size_t ii;
        tpat_ctx_init(&outer_ctx, s, outer->type_params,
                      outer->ntype_params, 0);
        outer_ctx.rigid_vars = true;
        pat = build_tpat(&outer_ctx, arg);
        if (!outer_ctx.ok || pat == NULL) {
            diag_set(s->diag, E0363, arg->span.offset,
                     "type does not implement required trait");
            return false;
        }
        memset(want_pats, 0, sizeof(want_pats));
        for (ii = 0; ii < want->ntype_params; ii++) {
            TPatCtx wctx = outer_ctx;
            want_pats[ii] = build_tpat(&wctx, &bound->type_args[ii]);
            if (!wctx.ok || want_pats[ii] == NULL) {
                diag_set(s->diag, E0363, arg->span.offset,
                         "type does not implement required trait");
                return false;
            }
        }
        impl_iter_trait_heads(s, &it, want, head_of_typeref(s, outer, arg),
                              want->ntype_params == 0
                                  ? HEAD_ANY
                                  : head_of_typeref(s, outer,
                                                    &bound->type_args[0]));
        while ((cand_impl = impl_iter_next(&it)) != NULL) {
            size_t ti;
            if (cand_impl->is_inherent || cand_impl->trait != want) {
                continue;
            }
            if (!decl_visible_from(s, cand_impl->kw_offset,
                                   cand_impl->is_pub)) {
                continue;
            }
            memset(bindings, 0, sizeof(bindings));
            tpat_ctx_init(&cand, s, cand_impl->type_params,
                          cand_impl->ntype_params, 0);
            cpat = build_tpat(&cand, &cand_impl->target);
            if (!cand.ok || cpat == NULL) {
                continue;
            }
            if (!tpat_unify(cpat, pat, bindings)) {
                continue;
            }
            if (want->ntype_params > 0) {
                bool targs_ok = true;
                if (cand_impl->ntrait_args != want->ntype_params) {
                    continue;
                }
                for (ti = 0; ti < want->ntype_params; ti++) {
                    TPatCtx tctx = cand;
                    TPat *ct = build_tpat(&tctx, &cand_impl->trait_args[ti]);
                    if (!tctx.ok || ct == NULL ||
                        !tpat_unify(ct, want_pats[ti], bindings)) {
                        targs_ok = false;
                        break;
                    }
                }
                if (!targs_ok) {
                    continue;
                }
            }
            {
                bool bounds_ok = true;
                size_t pi;
                for (pi = 0; pi < cand_impl->ntype_params && bounds_ok; pi++) {
                    TPat *bpat = tpat_deref(bindings[pi], bindings);
                    GenericParamDecl *gp = &cand_impl->type_params[pi];
                    size_t bi;
                    for (bi = 0; bi < gp->nbounds && bounds_ok; bi++) {
                        if (bpat != NULL && bpat->kind == TP_VAR &&
                            bpat->rigid) {
                            GenericParamDecl *ogp;
                            if (bpat->var < 0 ||
                                (size_t)bpat->var >= outer->ntype_params) {
                                bounds_ok = false;
                                break;
                            }
                            ogp = &outer->type_params[bpat->var];
                            if (!outer_bound_implies_pattern(
                                    s, outer, ogp, &gp->bounds[bi])) {
                                bounds_ok = false;
                            }
                        } else {
                            bounds_ok = false;
                        }
                    }
                }
                if (bounds_ok) {
                    return true;
                }
            }
        }
        diag_set(s->diag, E0363, arg->span.offset,
                 "type does not implement required trait");
        return false;
    }
}

static bool validate_impl_target_bounds(Sema *s, ImplDecl *impl,
                                        const TypeRef *tr, size_t depth) {
    size_t i;
    if (depth > 32u) {
        diag_set(s->diag, E0367, tr->span.offset,
                 "recursive trait constraint");
        return false;
    }
    if (tr->is_ref || tr->is_array) {
        TypeRef base = *tr;
        base.is_ref = false;
        base.is_array = false;
        return validate_impl_target_bounds(s, impl, &base, depth + 1u);
    }
    if (tr->is_named) {
        int idx = generic_param_index(impl->type_params, impl->ntype_params,
                                      tr->name);
        if (idx >= 0) {
            return true;
        }
        if (ident_eq_cstr(tr->name, "Thread", 6) ||
            ident_eq_cstr(tr->name, "buf", 3)) {
            return true;
        }
        {
            StructDecl *sd = NULL;
            EnumDecl *ed = NULL;
            bool is_struct = false;
            GenericParamDecl *params;
            size_t nparams;
            if (!type_decl_lookup(s, tr->name, &sd, &ed, &is_struct)) {
                diag_set(s->diag, E0303, tr->base_span.offset, NULL);
                return false;
            }
            params = is_struct ? sd->type_params : ed->type_params;
            nparams = is_struct ? sd->ntype_params : ed->ntype_params;
            for (i = 0; i < nparams && i < tr->ntype_args; i++) {
                GenericParamDecl *gp = &params[i];
                TypeRef *arg = &tr->type_args[i];
                size_t bi;
                if (!validate_impl_target_bounds(s, impl, arg,
                                                 depth + 1u)) {
                    return false;
                }
                if (gp->kind_arity > 0) {
                    continue;
                }
                for (bi = 0; bi < gp->nbounds; bi++) {
                    if (!symbolic_satisfies_trait(s, impl, arg,
                                                  &gp->bounds[bi],
                                                  arg->span.offset,
                                                  depth + 1u)) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

static bool instantiate_struct(Sema *s, StructDecl *tmpl,
                               const TypeId *args, size_t nargs, size_t off,
                               TypeId *out);
static bool instantiate_enum(Sema *s, EnumDecl *tmpl, const TypeId *args,
                             size_t nargs, size_t off, TypeId *out);

static uint32_t ident_hash32(Ident name) {
    return (uint32_t)ident_hash(name);
}

static TypeId intern_ctor_type(Sema *s, bool is_struct, void *decl,
                               uint8_t arity, Ident name) {
    TypeId tid;
    TypeDef *td;
    TypeDef want;
    memset(&want, 0, sizeof(want));
    want.kind = TY_CTOR;
    want.ctor_arity = arity;
    want.st = is_struct ? (StructDecl *)decl : NULL;
    want.en = is_struct ? NULL : (EnumDecl *)decl;
    tid = type_map_find(s, &want);
    if (tid != TID_INVALID) {
        return tid;
    }
    tid = sema_add_type(s, TY_CTOR, 0, 0,
                        is_struct ? (StructDecl *)decl : NULL,
                        is_struct ? NULL : (EnumDecl *)decl);
    td = &s->prog->types[tid];
    td->ctor_arity = arity;
    td->ctor_hash = ident_hash32(name);
    td->ctor_name = name;
    return tid;
}

static bool instantiate_ctor_type(Sema *s, TypeId ctor, const TypeId *args,
                                  const TypeRef *targs, size_t nargs,
                                  size_t off, TypeId *out,
                                  TypeKind *kind_out) {
    const TypeDef *ctd;
    if ((size_t)ctor >= s->prog->ntypes ||
        s->prog->types[ctor].kind != TY_CTOR) {
        diag_set(s->diag, E0422, off,
                 "invalid higher-kinded type application");
        return false;
    }
    ctd = &s->prog->types[ctor];
    if (nargs != ctd->ctor_arity) {
        diag_set(s->diag, E0422, off, "type constructor arity mismatch");
        return false;
    }
    if (ctd->st != NULL) {
        StructDecl *tmpl = ctd->st;
        if (!check_generic_bounds(s, tmpl->type_params, tmpl->ntype_params,
                                  args, targs, nargs, off)) {
            return false;
        }
        if (!instantiate_struct(s, tmpl, args, nargs, off, out)) {
            return false;
        }
        if (kind_out != NULL) {
            *kind_out = TY_STRUCT;
        }
        return true;
    }
    if (ctd->en != NULL) {
        EnumDecl *tmpl = ctd->en;
        if (!check_generic_bounds(s, tmpl->type_params, tmpl->ntype_params,
                                  args, targs, nargs, off)) {
            return false;
        }
        if (!instantiate_enum(s, tmpl, args, nargs, off, out)) {
            return false;
        }
        if (kind_out != NULL) {
            *kind_out = TY_ENUM;
        }
        return true;
    }
    diag_set(s->diag, E0422, off, "invalid type constructor");
    return false;
}

static bool resolve_type_arg_for_param(Sema *s, const TypeRef *tr,
                                       GenericParamDecl *param,
                                       bool allow_ref, TypeId *out) {
    if (param->kind_arity > 0) {
        if (tr->is_ref || tr->is_slice || tr->is_ptr || tr->is_array ||
            tr->is_projection) {
            diag_set(s->diag, E0422, tr->span.offset,
                     "higher-kinded type argument must be a type constructor");
            return false;
        }
        if (!tr->is_named || tr->ntype_args != 0) {
            diag_set(s->diag, E0422, tr->base_span.offset,
                     "higher-kinded type argument must be a type constructor");
            return false;
        }
        {
            TypeId bound = TID_INVALID;
            const GenericParamDecl *gp = NULL;
            if (sema_type_param_lookup_full(s, tr->name, &bound, &gp)) {
                if (gp->kind_arity != param->kind_arity ||
                    (size_t)bound >= s->prog->ntypes ||
                    type_kind(s, bound) != TY_CTOR) {
                    diag_set(s->diag, E0422, tr->base_span.offset,
                             "type constructor kind mismatch");
                    return false;
                }
                *out = bound;
                return true;
            }
        }
        {
            StructDecl *sd = NULL;
            EnumDecl *ed = NULL;
            bool is_struct = false;
            size_t arity;
            if (type_decl_lookup(s, tr->name, &sd, &ed, &is_struct)) {
                if (is_struct) {
                    arity = sd->ntype_params;
                    if (!require_visible(s, sd->name_offset, sd->is_pub,
                                         tr->base_span.offset)) {
                        return false;
                    }
                } else {
                    arity = ed->ntype_params;
                    if (!require_visible(s, ed->name_offset, ed->is_pub,
                                         tr->base_span.offset)) {
                        return false;
                    }
                }
                if (arity != param->kind_arity) {
                    diag_set(s->diag, E0422, tr->base_span.offset,
                             "type constructor arity mismatch");
                    return false;
                }
                *out = intern_ctor_type(
                    s, is_struct, is_struct ? (void *)sd : (void *)ed,
                    (uint8_t)arity, tr->name);
                return true;
            }
        }
        if (trait_lookup_name(s, tr->name) != NULL) {
            diag_set(s->diag, E0366, tr->base_span.offset,
                     "traits cannot be used as type constructors");
            return false;
        }
        diag_set(s->diag, E0422, tr->base_span.offset,
                 "higher-kinded type argument must be a type constructor");
        return false;
    }
    {
        TypeRef copy = *tr;
        if (!resolve_type(s, &copy, allow_ref)) {
            return false;
        }
        if (type_kind(s, copy.resolved) == TY_CTOR) {
            diag_set(s->diag, E0422, tr->base_span.offset,
                     "type constructor requires type arguments");
            return false;
        }
        *out = copy.resolved;
        return true;
    }
}


static ImplDecl *sema_current_impl(const Sema *s) {
    if (s->cur_impl != NULL) {
        return s->cur_impl;
    }
    if (s->cur_fn != NULL && s->cur_fn->is_impl_method) {
        return s->cur_fn->impl_decl;
    }
    return NULL;
}

static const AssocTypeBinding *impl_assoc_binding_lookup(const ImplDecl *impl,
                                                         Ident name) {
    size_t i;
    if (impl == NULL) {
        return NULL;
    }
    for (i = 0; i < impl->nassoc_bindings; i++) {
        if (ident_eq(impl->assoc_bindings[i].name, name)) {
            return &impl->assoc_bindings[i];
        }
    }
    return NULL;
}

static bool resolve_impl_assoc_binding(Sema *s, ImplDecl *impl,
                                       TypeId self_tid,
                                       const TypeId *bindings,
                                       bool have_bindings, Ident assoc,
                                       size_t off, TypeId *out) {
    const AssocTypeBinding *ab = impl_assoc_binding_lookup(impl, assoc);
    TypeRef copy;
    ImplDecl *saved_impl;
    bool ok;
    bool pushed_params = false;
    GenericParamDecl self_gp;
    if (ab == NULL) {
        diag_set(s->diag, E0420, off, "unknown associated type");
        return false;
    }
    if (s->assoc_depth > 32u) {
        diag_set(s->diag, E0419, off,
                 "recursive associated type binding");
        return false;
    }
    copy = clone_typeref(s, &ab->type);
    saved_impl = s->cur_impl;
    s->cur_impl = impl;
    s->assoc_depth++;
    if (have_bindings) {
        if (impl->ntype_params > 0 && bindings != NULL) {
            sema_push_bind(s, impl->type_params, bindings,
                           impl->ntype_params);
            pushed_params = true;
        }
        memset(&self_gp, 0, sizeof(self_gp));
        self_gp.name.data = "Self";
        self_gp.name.len = 4u;
        self_gp.name.offset = impl->kw_offset;
        sema_push_bind(s, &self_gp, &self_tid, 1);
    }
    ok = resolve_type(s, &copy, true);
    if (have_bindings) {
        sema_pop_bind(s);
        if (pushed_params) {
            sema_pop_bind(s);
        }
    }
    s->assoc_depth--;
    s->cur_impl = saved_impl;
    if (!ok) {
        return false;
    }
    *out = copy.resolved;
    return true;
}

static bool resolve_projection_with_trait(Sema *s, TypeId ty,
                                          TraitDecl *decl_trait,
                                          const TypeId *req_args, size_t nreq,
                                          Ident assoc, size_t off,
                                          TypeId *out) {
    ImplIter it;
    ImplDecl *impl;
    size_t nmatch = 0;
    ImplDecl *chosen = NULL;
    TypeId chosen_bindings[AEGIR_MAX_GENERIC_PARAMS];
    memset(chosen_bindings, 0, sizeof(chosen_bindings));
    if (decl_trait == NULL) {
        diag_set(s->diag, E0420, off, "unknown associated type");
        return false;
    }
    if (decl_trait->ntype_params != nreq) {
        diag_set(s->diag, E0421, off, "wrong number of trait arguments");
        return false;
    }
    impl_iter_trait(s, &it, decl_trait, ty, req_args, nreq);
    while ((impl = impl_iter_next(&it)) != NULL) {
        TypeId bindings[AEGIR_MAX_GENERIC_PARAMS];
        TraitSolve ts;
        if (impl->is_inherent || impl->trait != decl_trait) {
            continue;
        }
        if (impl_assoc_binding_lookup(impl, assoc) == NULL) {
            continue;
        }
        if (!decl_visible_from(s, impl->kw_offset, impl->is_pub)) {
            continue;
        }
        if (!match_impl_target_concrete(s, impl, ty, bindings)) {
            continue;
        }
        if (!impl_trait_args_match(s, impl, bindings, req_args, nreq)) {
            continue;
        }
        memset(&ts, 0, sizeof(ts));
        if (!impl_bounds_hold(s, impl, bindings, off, &ts, false)) {
            continue;
        }
        nmatch++;
        if (nmatch == 1) {
            chosen = impl;
            memcpy(chosen_bindings, bindings, sizeof(chosen_bindings));
        }
    }
    if (nmatch == 0) {
        diag_set(s->diag, E0420, off,
                 "associated type is not implemented for this type");
        return false;
    }
    if (nmatch > 1) {
        diag_set(s->diag, E0420, off, "ambiguous associated type projection");
        return false;
    }
    return resolve_impl_assoc_binding(s, chosen, ty, chosen_bindings, true,
                                      assoc, off, out);
}

static bool resolve_projection_for_any_impl(Sema *s, TypeId base_ty,
                                            Ident assoc, size_t off,
                                            TypeId *out) {
    ImplIter it;
    ImplDecl *impl;
    size_t nmatch = 0;
    ImplDecl *chosen = NULL;
    TypeId chosen_bindings[AEGIR_MAX_GENERIC_PARAMS];
    memset(chosen_bindings, 0, sizeof(chosen_bindings));
    impl_iter_head(s, &it, IK_ASSOC, ident_hash(assoc),
                   head_of_type(s, base_ty));
    while ((impl = impl_iter_next(&it)) != NULL) {
        TypeId bindings[AEGIR_MAX_GENERIC_PARAMS];
        TraitSolve ts;
        if (impl->is_inherent || impl->trait == NULL ||
            impl_assoc_binding_lookup(impl, assoc) == NULL ||
            trait_assoc_lookup_direct(impl->trait, assoc) == NULL) {
            continue;
        }
        if (!decl_visible_from(s, impl->kw_offset, impl->is_pub)) {
            continue;
        }
        if (!match_impl_target_concrete(s, impl, base_ty, bindings)) {
            continue;
        }
        memset(&ts, 0, sizeof(ts));
        if (!impl_bounds_hold(s, impl, bindings, off, &ts, false)) {
            continue;
        }
        nmatch++;
        if (nmatch == 1) {
            chosen = impl;
            memcpy(chosen_bindings, bindings, sizeof(chosen_bindings));
        }
    }
    if (nmatch == 0) {
        diag_set(s->diag, E0420, off,
                 "associated type is not implemented for this type");
        return false;
    }
    if (nmatch > 1) {
        diag_set(s->diag, E0420, off, "ambiguous associated type projection");
        return false;
    }
    return resolve_impl_assoc_binding(s, chosen, base_ty, chosen_bindings,
                                      true, assoc, off, out);
}

static bool resolve_projection(Sema *s, TypeRef *tr, TypeId *out) {
    size_t off = tr->projection_offset;
    if (!tr->is_named) {
        /* Concrete builtin base, e.g. i32::Item. */
        TypeId base_ty;
        TypeRef base = *tr;
        base.is_projection = false;
        base.is_ref = false;
        base.is_slice = false;
        base.is_ptr = false;
        base.is_array = false;
        if (!resolve_type(s, &base, false)) {
            return false;
        }
        base_ty = base.resolved;
        return resolve_projection_for_any_impl(s, base_ty, tr->projection,
                                               off, out);
    }
    if (ident_eq_cstr(tr->name, "Self", 4)) {
        ImplDecl *impl = sema_current_impl(s);
        TypeId self_tid = TID_INVALID;
        bool have_lookup;
        if (impl == NULL) {
            diag_set(s->diag, E0420, off,
                     "Self associated type projection outside implementation");
            return false;
        }
        have_lookup = sema_type_param_lookup_full(s, tr->name, &self_tid,
                                                  NULL);
        if (have_lookup) {
            if (impl_assoc_binding_lookup(impl, tr->projection) != NULL) {
                return resolve_impl_assoc_binding(s, impl, self_tid, NULL,
                                                  false, tr->projection, off,
                                                  out);
            }
        } else if (impl->target_resolved) {
            self_tid = impl->self_type_id;
            return resolve_impl_assoc_binding(s, impl, self_tid, NULL, true,
                                              tr->projection, off, out);
        } else if (impl->ntype_params == 0) {
            TypeRef tmp = impl->target;
            tmp.resolved = TID_INVALID;
            if (!resolve_type(s, &tmp, true)) {
                return false;
            }
            self_tid = tmp.resolved;
            if (impl_assoc_binding_lookup(impl, tr->projection) != NULL) {
                return resolve_impl_assoc_binding(s, impl, self_tid, NULL,
                                                  true, tr->projection, off,
                                                  out);
            }
        } else {
            diag_set(s->diag, E0420, off,
                     "associated type projection requires a concrete implementation");
            return false;
        }
        if (impl->trait != NULL) {
            TraitDecl *dt = trait_declaring_assoc(s, impl->trait,
                                                  tr->projection, 0);
            if (dt != NULL && dt != impl->trait) {
                if (dt->ntype_params == 0) {
                    return resolve_projection_with_trait(
                        s, self_tid, dt, NULL, 0, tr->projection, off, out);
                }
                {
                    TypeId ctargs[AEGIR_MAX_GENERIC_PARAMS];
                    size_t ci;
                    bool pushed = false;
                    bool ok = true;
                    for (ci = 0; ci < impl->trait->ntype_params; ci++) {
                        if (!resolve_type_arg_for_param(
                                s, &impl->trait_args[ci],
                                &impl->trait->type_params[ci], false,
                                &ctargs[ci])) {
                            return false;
                        }
                    }
                    if (impl->trait->ntype_params > 0) {
                        sema_push_bind(s, impl->trait->type_params, ctargs,
                                       impl->trait->ntype_params);
                        pushed = true;
                    }
                    for (ci = 0; ci < impl->trait->nsupertraits; ci++) {
                        TraitBoundRef *sb = &impl->trait->supertraits[ci];
                        TraitDecl *st = trait_lookup_name(s, sb->name);
                        if (st == dt) {
                            TypeId sargs[AEGIR_MAX_GENERIC_PARAMS];
                            size_t ns = 0;
                            if (!resolve_bound_args_current(s, sb, off,
                                                            sargs, &ns,
                                                            true)) {
                                ok = false;
                                break;
                            }
                            if (pushed) {
                                sema_pop_bind(s);
                            }
                            return resolve_projection_with_trait(
                                s, self_tid, dt, sargs, ns, tr->projection,
                                off, out);
                        }
                    }
                    if (pushed) {
                        sema_pop_bind(s);
                    }
                    if (!ok) {
                        return false;
                    }
                }
            }
        }
        diag_set(s->diag, E0420, off, "unknown associated type");
        return false;
    }
    {
        TypeId bound = TID_INVALID;
        const GenericParamDecl *gp = NULL;
        if (sema_type_param_lookup_full(s, tr->name, &bound, &gp)) {
            if (gp->kind_arity > 0 && tr->ntype_args == gp->kind_arity) {
                TypeRef base = *tr;
                base.is_projection = false;
                base.is_ref = false;
                base.is_slice = false;
                base.is_ptr = false;
                base.is_array = false;
                if (!resolve_type(s, &base, false)) {
                    return false;
                }
                return resolve_projection_for_any_impl(s, base.resolved,
                                                       tr->projection, off,
                                                       out);
            }
            if (gp->kind_arity != 0 || tr->ntype_args != 0) {
                diag_set(s->diag, E0422, tr->base_span.offset,
                         "invalid higher-kinded type application");
                return false;
            }
            {
                TraitDecl *decl_trait = NULL;
                TypeId decl_args[AEGIR_MAX_GENERIC_PARAMS];
                size_t decl_nargs = 0;
                size_t bi;
                bool ambiguous = false;
                for (bi = 0; bi < gp->nbounds; bi++) {
                    TraitDecl *bd = trait_lookup_name(s,
                                                      gp->bounds[bi].name);
                    TraitDecl *dt;
                    TypeId targs[AEGIR_MAX_GENERIC_PARAMS];
                    size_t ntargs = 0;
                    if (bd == NULL) {
                        continue;
                    }
                    dt = trait_declaring_assoc(s, bd, tr->projection, 0);
                    if (dt == NULL) {
                        continue;
                    }
                    if (!resolve_bound_args_current(s, &gp->bounds[bi], off,
                                                    targs, &ntargs, true)) {
                        return false;
                    }
                    if (dt != bd) {
                        if (dt->ntype_params != 0) {
                            diag_set(s->diag, E0420, off,
                                     "associated type on a generic supertrait requires an explicit impl");
                            return false;
                        }
                        ntargs = 0;
                    }
                    if (decl_trait == NULL) {
                        decl_trait = dt;
                        decl_nargs = ntargs;
                        if (ntargs > 0) {
                            memcpy(decl_args, targs,
                                   ntargs * sizeof(TypeId));
                        }
                    } else {
                        if (decl_trait != dt ||
                            decl_nargs != ntargs ||
                            (ntargs > 0 &&
                             memcmp(decl_args, targs,
                                    ntargs * sizeof(TypeId)) != 0)) {
                            ambiguous = true;
                        }
                    }
                }
                if (ambiguous) {
                    diag_set(s->diag, E0420, off,
                             "ambiguous associated type projection");
                    return false;
                }
                if (decl_trait == NULL) {
                    diag_set(s->diag, E0420, off,
                             "unknown associated type");
                    return false;
                }
                return resolve_projection_with_trait(s, bound, decl_trait,
                                                     decl_args, decl_nargs,
                                                     tr->projection, off,
                                                     out);
            }
        }
    }
    {
        TypeId base_ty;
        if (tr->is_array) {
            TypeRef base = *tr;
            base.is_projection = false;
            base.is_ref = false;
            base.is_slice = false;
            base.is_ptr = false;
            if (!resolve_type(s, &base, false)) {
                return false;
            }
            base_ty = base.resolved;
            tr->is_array = false;
        } else {
            TypeRef base = *tr;
            base.is_projection = false;
            base.is_ref = false;
            base.is_slice = false;
            base.is_ptr = false;
            base.is_array = false;
            if (!resolve_type(s, &base, false)) {
                return false;
            }
            base_ty = base.resolved;
        }
        return resolve_projection_for_any_impl(s, base_ty, tr->projection, off,
                                               out);
    }
}

static bool validate_field_type(Sema *s, TypeRef *tr, TypeId self_id,
                                bool is_field, bool allow_slice) {
    TypeId t;
    TypeKind k;
    if (!resolve_type(s, tr, true)) {
        return false;
    }
    t = tr->resolved;
    k = type_kind(s, t);
    if (k == TY_VOID) {
        diag_set(s->diag, E0319, tr->span.offset, NULL);
        return false;
    }
    if (k == TY_THREAD) {
        diag_set(s->diag, E0343, tr->span.offset,
                 "Thread cannot be stored in an aggregate");
        return false;
    }
    if ((k == TY_SLICE_SHARED || k == TY_SLICE_MUT) && !allow_slice) {
        diag_set(s->diag, E0327, tr->span.offset, NULL);
        return false;
    }
    (void)self_id;
    (void)is_field;
    return true;
}

static bool instantiate_function(Sema *s, FunctionDecl *tmpl, TypeId *args,
                                 size_t nargs, size_t off,
                                 FunctionDecl **out);

/* Instantiate `drop[T] Name[T]` for one concrete instance of `Name`. */
static bool instantiate_struct_drop(Sema *s, StructDecl *sd, size_t off) {
    FunctionDecl *fn = NULL;
    if (!instantiate_function(s, sd->origin->drop_fn, sd->type_arg_ids,
                              sd->ntype_args, off, &fn)) {
        return false;
    }
    sd->drop_fn = fn;
    return true;
}

static bool instantiate_struct(Sema *s, StructDecl *tmpl,
                               const TypeId *args, size_t nargs, size_t off,
                               TypeId *out) {
    size_t i;
    StructDecl *sd;
    TypeId tid;
    if (s->inst_depth > 32) {
        diag_set(s->diag, E0343, off, "generic instantiation depth exceeded");
        return false;
    }
    {
        StructDecl *existing = (StructDecl *)inst_map_get(
            &s->struct_insts, tmpl, args, nargs, NULL, 0);
        if (existing != NULL) {
            *out = existing->type_id;
            return true;
        }
    }
    sd = (StructDecl *)arena_alloc(s->arena, sizeof(StructDecl));
    memset(sd, 0, sizeof(*sd));
    sd->name = tmpl->name;
    sd->name_offset = tmpl->name_offset;
    sd->is_pub = tmpl->is_pub;
    sd->is_sealed = tmpl->is_sealed;
    sd->nfields = tmpl->nfields;
    sd->type_params = tmpl->type_params;
    sd->ntype_params = tmpl->ntype_params;
    sd->origin = tmpl;
    sd->ntype_args = nargs;
    if (nargs > 0) {
        sd->type_arg_ids = (TypeId *)arena_alloc(
            s->arena, nargs * sizeof(TypeId));
        memcpy(sd->type_arg_ids, args, nargs * sizeof(TypeId));
    }
    if (tmpl->nfields > 0) {
        sd->fields = (FieldDecl *)arena_alloc(
            s->arena, tmpl->nfields * sizeof(FieldDecl));
        for (i = 0; i < tmpl->nfields; i++) {
            sd->fields[i] = tmpl->fields[i];
            sd->fields[i].type = clone_typeref(s, &tmpl->fields[i].type);
        }
    }
    tid = sema_add_type(s, TY_STRUCT, 0, 0, sd, NULL);
    sd->type_id = tid;
    if (!sema_push_struct(s, sd)) {
        internal_error_fatal("struct vector overflow");
    }
    inst_map_insert(s, &s->struct_insts, tmpl, sd->type_arg_ids,
                    sd->ntype_args, NULL, 0, sd);
    {
        size_t saved_mod = s->cur_mod;
        sema_set_mod(s, tmpl->name_offset);
    sema_push_bind(s, tmpl->type_params, args, nargs);
    s->inst_depth++;
    for (i = 0; i < sd->nfields; i++) {
        if (!validate_field_type(s, &sd->fields[i].type, tid, true, false)) {
            s->inst_depth--;
            sema_pop_bind(s);
            return false;
        }
        {
            size_t j;
            for (j = 0; j < i; j++) {
                if (ident_eq(sd->fields[j].name, sd->fields[i].name)) {
                    s->inst_depth--;
                    sema_pop_bind(s);
                    diag_set(s->diag, E0302, sd->fields[i].name.offset,
                             NULL);
                    return false;
                }
            }
        }
    }
        s->inst_depth--;
        sema_pop_bind(s);
        s->cur_mod = saved_mod;
    }
    if (tmpl->drop_fn != NULL && !instantiate_struct_drop(s, sd, off)) {
        return false;
    }
    if (s->inst_depth == 0 && !check_aggregate_cycles(s)) {
        return false;
    }
    *out = tid;
    return true;
}



static bool instantiate_enum(Sema *s, EnumDecl *tmpl,
                             const TypeId *args, size_t nargs, size_t off,
                             TypeId *out) {
    size_t i;
    EnumDecl *ed;
    TypeId tid;
    if (s->inst_depth > 32) {
        diag_set(s->diag, E0343, off, "generic instantiation depth exceeded");
        return false;
    }
    {
        EnumDecl *existing = (EnumDecl *)inst_map_get(
            &s->enum_insts, tmpl, args, nargs, NULL, 0);
        if (existing != NULL) {
            *out = existing->type_id;
            return true;
        }
    }
    ed = (EnumDecl *)arena_alloc(s->arena, sizeof(EnumDecl));
    memset(ed, 0, sizeof(*ed));
    ed->name = tmpl->name;
    ed->name_offset = tmpl->name_offset;
    ed->nvariants = tmpl->nvariants;
    ed->type_params = tmpl->type_params;
    ed->ntype_params = tmpl->ntype_params;
    ed->origin = tmpl;
    ed->ntype_args = nargs;
    if (nargs > 0) {
        ed->type_arg_ids = (TypeId *)arena_alloc(
            s->arena, nargs * sizeof(TypeId));
        memcpy(ed->type_arg_ids, args, nargs * sizeof(TypeId));
    }
    if (tmpl->nvariants > 0) {
        ed->variants = (VariantDecl *)arena_alloc(
            s->arena, tmpl->nvariants * sizeof(VariantDecl));
        for (i = 0; i < tmpl->nvariants; i++) {
            size_t pi;
            ed->variants[i] = tmpl->variants[i];
            ed->variants[i].payload = NULL;
            if (tmpl->variants[i].npayload > 0) {
                ed->variants[i].payload = (TypeRef *)arena_alloc(
                    s->arena, tmpl->variants[i].npayload * sizeof(TypeRef));
                for (pi = 0; pi < tmpl->variants[i].npayload; pi++) {
                    ed->variants[i].payload[pi] = clone_typeref(
                        s, &tmpl->variants[i].payload[pi]);
                }
            }
        }
    }
    tid = sema_add_type(s, TY_ENUM, 0, 0, NULL, ed);
    ed->type_id = tid;
    if (!sema_push_enum(s, ed)) {
        internal_error_fatal("enum vector overflow");
    }
    inst_map_insert(s, &s->enum_insts, tmpl, ed->type_arg_ids,
                    ed->ntype_args, NULL, 0, ed);
    {
        size_t saved_mod = s->cur_mod;
        sema_set_mod(s, tmpl->name_offset);
    sema_push_bind(s, tmpl->type_params, args, nargs);
    s->inst_depth++;
    for (i = 0; i < ed->nvariants; i++) {
        size_t pi;
        size_t vi;
        for (vi = 0; vi < i; vi++) {
            if (ident_eq(ed->variants[vi].name, ed->variants[i].name)) {
                s->inst_depth--;
                sema_pop_bind(s);
                diag_set(s->diag, E0302, ed->variants[i].name.offset, NULL);
                return false;
            }
        }
        for (pi = 0; pi < ed->variants[i].npayload; pi++) {
            if (!validate_field_type(s, &ed->variants[i].payload[pi], tid,
                                     true, false)) {
                s->inst_depth--;
                sema_pop_bind(s);
                return false;
            }
        }
    }
        s->inst_depth--;
        sema_pop_bind(s);
        s->cur_mod = saved_mod;
    }
    if (s->inst_depth == 0 && !check_aggregate_cycles(s)) {
        return false;
    }
    *out = tid;
    return true;
}



static bool resolve_named_ref(Sema *s, bool allow_ref_types, Ident name,
                              TypeRef *targs, size_t nargs, size_t off,
                              TypeId *out, TypeKind *kind_out) {
    TypeId bound;
    StructDecl *sd = NULL;
    EnumDecl *ed = NULL;
    bool is_struct = false;
    if (ident_eq_cstr(name, SEMA_THREAD_TYPE_NAME,
                      sizeof(SEMA_THREAD_TYPE_NAME) - 1u)) {
        if (nargs != 0) {
            diag_set(s->diag, E0342, off, "Thread takes no type arguments");
            return false;
        }
        *out = TID_THREAD;
        if (kind_out != NULL) {
            *kind_out = TY_THREAD;
        }
        return true;
    }
    if (ident_eq_cstr(name, "buf", 3)) {
        if (nargs != 0) {
            diag_set(s->diag, E0342, off, "buf takes no type arguments");
            return false;
        }
        *out = TID_BUF;
        if (kind_out != NULL) {
            *kind_out = TY_BUF;
        }
        return true;
    }
    {
        const GenericParamDecl *gp = NULL;
        if (sema_type_param_lookup_full(s, name, &bound, &gp)) {
            if (gp->kind_arity > 0) {
                TypeId cargs[AEGIR_MAX_GENERIC_PARAMS];
                const TypeDef *ctd;
                size_t ci;
                if (nargs != gp->kind_arity) {
                    diag_set(s->diag, E0422, off,
                             "type constructor arity mismatch");
                    return false;
                }
                if ((size_t)bound >= s->prog->ntypes ||
                    type_kind(s, bound) != TY_CTOR) {
                    diag_set(s->diag, E0422, off,
                             "invalid higher-kinded type parameter binding");
                    return false;
                }
                ctd = type_def(s, bound);
                for (ci = 0; ci < nargs; ci++) {
                    GenericParamDecl dummy;
                    GenericParamDecl *expect = &dummy;
                    memset(&dummy, 0, sizeof(dummy));
                    if (ctd->st != NULL && ci < ctd->st->ntype_params) {
                        expect = &ctd->st->type_params[ci];
                    } else if (ctd->en != NULL &&
                               ci < ctd->en->ntype_params) {
                        expect = &ctd->en->type_params[ci];
                    }
                    if (!resolve_type_arg_for_param(s, &targs[ci], expect,
                                                    false, &cargs[ci])) {
                        return false;
                    }
                }
                return instantiate_ctor_type(s, bound, cargs, targs, nargs,
                                             off, out, kind_out);
            }
            if (nargs != 0) {
                diag_set(s->diag, E0422, off,
                         "type parameter does not accept type arguments");
                return false;
            }
            *out = bound;
            if (kind_out != NULL) {
                *kind_out = type_kind(s, bound);
            }
            return true;
        }
    }
    if (trait_lookup_name(s, name) != NULL) {
        diag_set(s->diag, E0366, off,
                 "traits cannot be used as value types (trait objects are unsupported)");
        return false;
    }
    if (!type_decl_lookup(s, name, &sd, &ed, &is_struct)) {
        return false;
    }
    if (!require_visible(s, is_struct ? sd->name_offset : ed->name_offset,
                         is_struct ? sd->is_pub : ed->is_pub, off)) {
        return false;
    }
    if (is_struct) {
        if (sd->ntype_params > 0) {
            TypeId args[AEGIR_MAX_GENERIC_PARAMS];
            size_t i;
            if (nargs != sd->ntype_params) {
                diag_set(s->diag, E0342, off,
                         "wrong number of type arguments");
                return false;
            }
            for (i = 0; i < nargs; i++) {
                if (!resolve_type_arg_for_param(s, &targs[i],
                                                &sd->type_params[i],
                                                allow_ref_types, &args[i])) {
                    return false;
                }
            }
            if (!check_generic_bounds(s, sd->type_params, sd->ntype_params,
                                      args, targs, nargs, off)) {
                return false;
            }
            if (!instantiate_struct(s, sd, args, nargs, off, out)) {
                return false;
            }
        } else {
            if (nargs != 0) {
                diag_set(s->diag, E0342, off,
                         "non-generic type takes no type arguments");
                return false;
            }
            *out = sd->type_id;
        }
        if (kind_out != NULL) {
            *kind_out = TY_STRUCT;
        }
        return true;
    }
    {
        if (ed->ntype_params > 0) {
            TypeId args[AEGIR_MAX_GENERIC_PARAMS];
            size_t i;
            if (nargs != ed->ntype_params) {
                diag_set(s->diag, E0342, off,
                         "wrong number of type arguments");
                return false;
            }
            for (i = 0; i < nargs; i++) {
                if (!resolve_type_arg_for_param(s, &targs[i],
                                                &ed->type_params[i],
                                                allow_ref_types, &args[i])) {
                    return false;
                }
            }
            if (!check_generic_bounds(s, ed->type_params, ed->ntype_params,
                                      args, targs, nargs, off)) {
                return false;
            }
            if (!instantiate_enum(s, ed, args, nargs, off, out)) {
                return false;
            }
        } else {
            if (nargs != 0) {
                diag_set(s->diag, E0342, off,
                         "non-generic type takes no type arguments");
                return false;
            }
            *out = ed->type_id;
        }
        if (kind_out != NULL) {
            *kind_out = TY_ENUM;
        }
        return true;
    }
}

static const StructDecl *struct_of_type(const Sema *s, TypeId id) {
    const TypeDef *td = type_def(s, id);
    if (td->kind != TY_STRUCT || td->st == NULL) {
        return NULL;
    }
    return td->st;
}

static bool type_is_ffi_safe_depth(const Sema *s, TypeId id,
                                   MarkSet *visiting) {
    TypeKind k;
    const TypeDef *td;
    const StructDecl *sd;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    td = &s->prog->types[id];
    k = td->kind;
    if (k == TY_BOOL || typekind_is_integer(k) || typekind_is_float(k) ||
        k == TY_STR) {
        return true;
    }
    if (k == TY_SLICE_SHARED || k == TY_SLICE_MUT) {
        return true;
    }
    if (k == TY_PTR || k == TY_PTR_MUT || k == TY_REF_SHARED ||
        k == TY_REF_MUT) {
        TypeKind bk;
        if (td->base == TID_INVALID || (size_t)td->base >= s->prog->ntypes) {
            return false;
        }
        if (td->base == TID_VOID) {
            return k == TY_PTR || k == TY_PTR_MUT;
        }
        bk = s->prog->types[td->base].kind;
        if (bk == TY_BOOL || typekind_is_integer(bk) ||
            typekind_is_float(bk) || bk == TY_STR) {
            return true;
        }
        if (bk == TY_STRUCT) {
            if (visiting->marks[td->base] != 0u) {
                return true; /* in progress or known safe */
            }
            return type_is_ffi_safe_depth(s, td->base, visiting);
        }
        return false;
    }
    if (k == TY_FN_PTR) {
        uint32_t pi;
        if (td->base == TID_INVALID || (size_t)td->base >= s->prog->ntypes ||
            td->nfn_params > 16u ||
            (td->nfn_params > 0 && td->fn_params == NULL)) {
            return false;
        }
        if (td->base != TID_VOID) {
            if (!type_is_ffi_safe_depth(s, td->base, visiting)) {
                return false;
            }
        }
        for (pi = 0; pi < td->nfn_params; pi++) {
            TypeId pt = td->fn_params[pi];
            if (pt == TID_VOID || !type_is_ffi_safe_depth(s, pt, visiting)) {
                return false;
            }
        }
        return true;
    }
    if (k == TY_STRUCT) {
        sd = td->st;
        if (visiting->marks[id] == 2u) {
            return true;
        }
        if (sd == NULL || (sd->nfields > 0 && sd->fields == NULL) ||
            visiting->marks[id] != 0u) {
            return false;
        }
        marks_set(visiting, id, 1u);
        for (i = 0; i < sd->nfields; i++) {
            if (!type_is_ffi_safe_depth(s, sd->fields[i].type.resolved,
                                        visiting)) {
                return false;
            }
        }
        marks_set(visiting, id, 2u);
        return true;
    }
    return false;
}

static bool type_is_ffi_safe(Sema *s, TypeId id) {
    MarkSet *visiting;
    bool ok;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes ||
        s->prog->ntypes == 0) {
        return false;
    }
    visiting = marks_begin(s);
    ok = type_is_ffi_safe_depth(s, id, visiting);
    marks_end(s, visiting);
    return ok;
}

static const EnumDecl *enum_of_type(const Sema *s, TypeId id) {
    const TypeDef *td = type_def(s, id);
    if (td->kind != TY_ENUM || td->en == NULL) {
        return NULL;
    }
    return td->en;
}

static void set_real(Expr *e, TypeId t) {
    e->resolved_type = t;
}

static void set_const_lit(Expr *e, TypeId t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    e->resolved_type = t;
    e->has_int_const = true;
    e->int_const_neg = neg;
    e->int_const_mag = mag;
}

static bool parse_float_for_type(TypeId t, const uint8_t *text, size_t len,
                                 bool neg, uint64_t *bits_out) {
    uint64_t bits = 0;
    if (!aegir_float_literal_parse(text, len, t == TID_F32, &bits)) {
        return false;
    }
    if (neg) {
        bits |= (t == TID_F32) ? UINT64_C(0x80000000)
                               : UINT64_C(0x8000000000000000);
    }
    *bits_out = bits;
    return true;
}

static void set_float_const(Expr *e, TypeId t, uint64_t bits) {
    e->resolved_type = t;
    e->has_float_const = true;
    e->float_const_bits = bits;
}

static SType make_real(TypeId t) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_REAL;
    out.type = t;
    return out;
}

static SType make_untyped(void) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_UNTYPED;
    return out;
}

static SType make_intlit(bool neg, uint64_t mag, size_t pos) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_INTLIT;
    out.lit_neg = (mag == 0) ? false : neg;
    out.lit_mag = mag;
    out.lit_pos = pos;
    return out;
}

static SType make_floatlit(const uint8_t *text, size_t len, bool neg,
                           size_t pos) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_FLOATLIT;
    out.lit_pos = pos;
    out.flit_text = text;
    out.flit_len = len;
    out.flit_neg = neg;
    return out;
}

static SType make_untyped_float(void) {
    SType out;
    memset(&out, 0, sizeof(out));
    out.kind = SK_UNTYPED_FLOAT;
    return out;
}

static bool range_ok(TypeId t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    switch ((TypeKind)t) {
    case TY_I32:
        return neg ? (mag <= 2147483648ULL) : (mag <= 2147483647ULL);
    case TY_I64:
        return neg ? (mag <= 9223372036854775808ULL)
                   : (mag <= 9223372036854775807ULL);
    case TY_U32:
        return !neg && mag <= 4294967295ULL;
    case TY_U64:
        return !neg;
    default:
        return false;
    }
}

static bool builtin_lookup(const Sema *s, Ident name, BuiltinId *out_id) {
    const BuiltinId *hit =
        (const BuiltinId *)name_map_get(&s->builtin_names, name);
    if (hit == NULL) {
        return false;
    }
    *out_id = *hit;
    return true;
}

/* True for builtins and every declared function name, templates included.
 * Instances, implementation methods and lambdas add no spellable name. */
static bool function_name_any(const Sema *s, Ident name) {
    BuiltinId bid;
    return builtin_lookup(s, name, &bid) ||
           name_map_get(&s->func_names, name) != NULL ||
           name_map_get(&s->template_names, name) != NULL ||
           name_map_get(&s->proto_names, name) != NULL;
}

static FunctionDecl *function_lookup(const Sema *s, Ident name) {
    return (FunctionDecl *)name_map_get(&s->func_names, name);
}

static FunctionDecl *function_template_lookup(const Sema *s, Ident name) {
    return (FunctionDecl *)name_map_get(&s->template_names, name);
}

static ConstDecl *const_lookup(const Sema *s, Ident name) {
    return (ConstDecl *)name_map_get(&s->const_names, name);
}

static GlobalDecl *global_lookup(const Sema *s, Ident name) {
    return (GlobalDecl *)name_map_get(&s->global_names, name);
}

typedef enum TopDeclKind {
    TD_FUNCTION,
    TD_PROTOTYPE,
    TD_EXTERN,
    TD_CONST,
    TD_GLOBAL
} TopDeclKind;

/* Duplicate check over the single top-level value namespace in source/program
 * offset order. The only permitted shared name is one non-generic body
 * definition paired with one non-generic prototype. */
static bool top_decl_conflict(const Sema *s, Ident name, size_t offset,
                              TopDeclKind kind, bool generic) {
    const TopDeclNode *node;
    BuiltinId bid;
    int n_def = 0;
    int n_proto_g = 0;
    int n_proto_n = 0;
    int n_generic = 0;
    int n_other = 0;
    if (builtin_lookup(s, name, &bid)) {
        return true;
    }
    for (node = (const TopDeclNode *)name_map_get(&s->top_decls, name);
         node != NULL; node = node->next) {
        const TopItem *it = node->item;
        Ident n;
        size_t off;
        if (it->kind == TOP_FUNCTION) {
            FunctionDecl *fn = (FunctionDecl *)it->ptr;
            if (fn->is_drop) {
                continue;
            }
            n = fn->name;
            off = fn->name_offset;
            if (off >= offset || !ident_eq(n, name)) {
                continue;
            }
            if (fn->is_extern || fn->is_export) {
                n_other++;
            } else if (fn->is_prototype) {
                if (fn->ntype_params > 0) {
                    n_proto_g++;
                } else {
                    n_proto_n++;
                }
            } else if (fn->is_template) {
                n_generic++;
            } else {
                n_def++;
            }
        } else if (it->kind == TOP_PROTOTYPE) {
            FunctionDecl *fn = (FunctionDecl *)it->ptr;
            n = fn->name;
            off = fn->name_offset;
            if (off >= offset || !ident_eq(n, name)) {
                continue;
            }
            if (fn->ntype_params > 0) {
                n_proto_g++;
            } else {
                n_proto_n++;
            }
        } else if (it->kind == TOP_CONST) {
            ConstDecl *cd = (ConstDecl *)it->ptr;
            n = cd->name;
            off = cd->name_offset;
            if (off >= offset || !ident_eq(n, name)) {
                continue;
            }
            n_other++;
        } else if (it->kind == TOP_GLOBAL) {
            GlobalDecl *gd = (GlobalDecl *)it->ptr;
            n = gd->name;
            off = gd->name_offset;
            if (off >= offset || !ident_eq(n, name)) {
                continue;
            }
            n_other++;
        }
    }
    if (n_other > 0) {
        return true;
    }
    (void)generic;
    if (kind == TD_PROTOTYPE) {
        return n_proto_g > 0 || n_proto_n > 0 || n_def > 0 ||
               n_generic > 0;
    }
    if (kind == TD_FUNCTION) {
        if (generic) {
            return n_generic > 0 || n_def > 0 ||
                   (n_proto_g + n_proto_n) > 1;
        }
        return n_def > 0 || n_generic > 0 ||
               (n_proto_g + n_proto_n) > 1;
    }
    return n_def > 0 || n_generic > 0 || n_proto_g > 0 ||
           n_proto_n > 0;
}

static bool eval_const_decl(Sema *s, ConstDecl *cd);
static bool resolve_const_ref(Sema *s, Expr *e, ConstDecl *cd);

typedef struct GlobalWalk {
    Sema *s;
    uint8_t *seen;
    size_t *offsets;
    size_t nglobals;
    uint8_t *fn_seen;
    size_t nfn;
    bool follow_calls;
    bool saw_spawn;
} GlobalWalk;

static void walk_global_stmt(GlobalWalk *gw, Stmt *st);

static void walk_global_fn(GlobalWalk *gw, FunctionDecl *fn) {
    if (fn == NULL || fn->body == NULL || gw->fn_seen == NULL ||
        (size_t)fn->index >= gw->nfn) {
        return;
    }
    if (gw->fn_seen[fn->index] != 0u) {
        return;
    }
    gw->fn_seen[fn->index] = 1u;
    walk_global_stmt(gw, fn->body);
}

static void walk_global_expr(GlobalWalk *gw, Expr *e) {
    size_t i;
    if (e == NULL) {
        return;
    }
    switch (e->kind) {
    case EX_INT:
    case EX_FLOAT:
    case EX_BOOL:
    case EX_STR:
        break;
    case EX_VAR:
        if (e->is_global && gw->seen != NULL &&
            (size_t)e->global_index < gw->nglobals) {
            gw->seen[e->global_index] = 1u;
            if (gw->offsets != NULL &&
                gw->offsets[e->global_index] == SIZE_MAX) {
                gw->offsets[e->global_index] = e->span.offset;
            }
        }
        break;
    case EX_CALL:
        for (i = 0; i < e->u.call.nargs; i++) {
            walk_global_expr(gw, e->u.call.args[i]);
        }
        if (gw->follow_calls && !e->call_is_builtin &&
            e->call_target < gw->s->prog->nfuncs) {
            walk_global_fn(gw, gw->s->prog->funcs[e->call_target]);
        }
        break;
    case EX_UNARY:
        walk_global_expr(gw, e->u.unary.operand);
        break;
    case EX_CHAIN:
        walk_global_expr(gw, e->u.chain.first);
        for (i = 0; i < e->u.chain.count; i++) {
            walk_global_expr(gw, e->u.chain.rest[i]);
        }
        break;
    case EX_GROUP:
        walk_global_expr(gw, e->u.group.inner);
        break;
    case EX_FIELD:
        walk_global_expr(gw, e->u.field.base);
        break;
    case EX_BORROW:
        walk_global_expr(gw, e->u.borrow.operand);
        break;
    case EX_CAST:
        walk_global_expr(gw, e->u.cast.operand);
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            walk_global_expr(gw, e->u.struct_lit.fields[i].value);
        }
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++) {
            walk_global_expr(gw, e->u.variant.args[i]);
        }
        break;
    case EX_SPAWN:
        gw->saw_spawn = true;
        for (i = 0; i < e->u.spawn.nargs; i++) {
            walk_global_expr(gw, e->u.spawn.args[i]);
        }
        break;
    case EX_INDEX:
        walk_global_expr(gw, e->u.index.base);
        walk_global_expr(gw, e->u.index.index);
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++) {
            walk_global_expr(gw, e->u.array_lit.items[i]);
        }
        break;
    case EX_SLICE:
        walk_global_expr(gw, e->u.slice.base);
        walk_global_expr(gw, e->u.slice.lo);
        walk_global_expr(gw, e->u.slice.hi);
        break;
    case EX_TRY:
        walk_global_expr(gw, e->u.try_expr.operand);
        break;
    case EX_LAMBDA:
        break;
    case EX_MATCH:
        walk_global_expr(gw, e->u.match_e.scrutinee);
        for (i = 0; i < e->u.match_e.narms; i++) {
            MatchArm *arm = &e->u.match_e.arms[i];
            walk_global_expr(gw, arm->guard);
            walk_global_expr(gw, arm->value);
        }
        break;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr) {
                walk_global_expr(gw, e->u.interp.parts[i].expr);
            }
        }
        break;
    case EX_METHOD_CALL:
        walk_global_expr(gw, e->u.method_call.receiver);
        for (i = 0; i < e->u.method_call.nargs; i++) {
            walk_global_expr(gw, e->u.method_call.args[i]);
        }
        break;
    }
}

static void walk_global_clauses(GlobalWalk *gw, ContractClause *clauses,
                                size_t nclauses) {
    size_t i;
    for (i = 0; i < nclauses; i++) {
        walk_global_expr(gw, clauses[i].expr);
    }
}

static void walk_global_stmt(GlobalWalk *gw, Stmt *st) {
    size_t i;
    if (st == NULL) {
        return;
    }
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            walk_global_stmt(gw, st->u.block.items[i]);
        }
        break;
    case ST_LOCAL:
        walk_global_expr(gw, st->u.local.init);
        break;
    case ST_IF:
        walk_global_expr(gw, st->u.if_s.cond);
        walk_global_stmt(gw, st->u.if_s.then_stmt);
        walk_global_stmt(gw, st->u.if_s.else_stmt);
        break;
    case ST_WHILE:
        walk_global_expr(gw, st->u.while_s.cond);
        walk_global_clauses(gw, st->u.while_s.clauses,
                            st->u.while_s.nclauses);
        walk_global_stmt(gw, st->u.while_s.body);
        break;
    case ST_RETURN:
        walk_global_expr(gw, st->u.return_s.value);
        break;
    case ST_BREAK:
    case ST_CONTINUE:
        break;
    case ST_ASSIGN:
        walk_global_expr(gw, st->u.assign.target);
        walk_global_expr(gw, st->u.assign.value);
        break;
    case ST_EXPR:
        walk_global_expr(gw, st->u.expr_s.expr);
        break;
    case ST_THROW:
        walk_global_expr(gw, st->u.throw_s.value);
        break;
    case ST_TRY:
        walk_global_stmt(gw, st->u.try_s.body);
        walk_global_stmt(gw, st->u.try_s.catch_body);
        break;
    case ST_EMPTY:
        break;
    case ST_MATCH:
        walk_global_expr(gw, st->u.match_s.scrutinee);
        for (i = 0; i < st->u.match_s.narms; i++) {
            MatchArm *arm = &st->u.match_s.arms[i];
            walk_global_expr(gw, arm->guard);
            walk_global_stmt(gw, arm->body);
        }
        break;
    case ST_FOR:
        walk_global_stmt(gw, st->u.for_s.init);
        walk_global_expr(gw, st->u.for_s.cond);
        walk_global_stmt(gw, st->u.for_s.step);
        walk_global_clauses(gw, st->u.for_s.clauses,
                            st->u.for_s.nclauses);
        walk_global_stmt(gw, st->u.for_s.body);
        break;
    case ST_UNCHECKED:
        walk_global_stmt(gw, st->u.unchecked_s.body);
        break;
    case ST_CONST:
        if (st->u.const_stmt.decl != NULL) {
            walk_global_expr(gw, st->u.const_stmt.decl->init);
        }
        break;
    case ST_LOOP:
        walk_global_stmt(gw, st->u.loop_s.body);
        break;
    case ST_DO_WHILE:
        walk_global_stmt(gw, st->u.do_s.body);
        walk_global_expr(gw, st->u.do_s.cond);
        break;
    case ST_DEFER:
        walk_global_stmt(gw, st->u.defer_s.body);
        break;
    case ST_LABEL:
        walk_global_stmt(gw, st->u.label_s.body);
        break;
    case ST_GOTO:
        break;
    case ST_SCOPE:
        walk_global_stmt(gw, st->u.scope_s.body);
        break;
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            SelectArm *arm = &st->u.select_s.arms[i];
            walk_global_expr(gw, arm->action);
            walk_global_stmt(gw, arm->body);
        }
        break;
    }
}

static bool program_scan_spawn(Sema *s, bool *out_spawn) {
    size_t i;
    bool spawn = false;
    for (i = 0; i < s->prog->nfuncs; i++) {
        FunctionDecl *fn = s->prog->funcs[i];
        GlobalWalk gw;
        if (fn == NULL || fn->body == NULL) {
            continue;
        }
        memset(&gw, 0, sizeof(gw));
        gw.s = s;
        gw.follow_calls = false;
        walk_global_stmt(&gw, fn->body);
        if (gw.saw_spawn) {
            spawn = true;
            break;
        }
    }
    *out_spawn = spawn;
    return true;
}

static bool expr_is_const_candidate(Sema *s, Expr *e) {
    size_t i;
    if (e == NULL) {
        return false;
    }
    switch (e->kind) {
    case EX_INT:
    case EX_BOOL:
    case EX_STR:
        return true;
    case EX_FLOAT:
        return false;
    case EX_VAR:
        return global_lookup(s, e->u.var.name) == NULL;
    case EX_GROUP:
        return expr_is_const_candidate(s, e->u.group.inner);
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF) {
            return false;
        }
        return expr_is_const_candidate(s, e->u.unary.operand);
    case EX_CHAIN:
        if (!expr_is_const_candidate(s, e->u.chain.first)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!expr_is_const_candidate(s, e->u.chain.rest[i])) {
                return false;
            }
        }
        return true;
    case EX_CAST:
        return expr_is_const_candidate(s, e->u.cast.operand);
    default:
        return false;
    }
}

static void sema_push_function(Sema *s, FunctionDecl *fn) {
    if (s->prog->nfuncs == s->prog->funcs_cap) {
        size_t new_cap = s->prog->funcs_cap == 0 ? 8 : s->prog->funcs_cap * 2;
        if (new_cap < s->prog->funcs_cap) {
            internal_error_fatal("function vector overflow");
        }
        s->prog->funcs = (FunctionDecl **)arena_grow(
            s->arena, s->prog->funcs, s->prog->nfuncs, new_cap,
            sizeof(FunctionDecl *));
        s->prog->funcs_cap = new_cap;
    }
    fn->index = (uint32_t)s->prog->nfuncs;
    s->prog->funcs[s->prog->nfuncs++] = fn;
}

static bool error_type_lookup(Sema *s, size_t off, TypeId *out) {
    static const char err_name[] = "Error";
    Ident name;
    StructDecl *sd = NULL;
    EnumDecl *ed = NULL;
    bool is_struct = false;
    name.data = err_name;
    name.len = 5u;
    name.offset = off;
    if (!type_decl_lookup(s, name, &sd, &ed, &is_struct) || is_struct ||
        ed == NULL || ed->ntype_params != 0 || ed->origin != NULL ||
        ed->type_id == TID_INVALID) {
        diag_set(s->diag, E0369, off, "prelude Error enum is unavailable");
        return false;
    }
    if (ed->nvariants != 2 ||
        !ident_eq_cstr(ed->variants[0].name, "Message", 7) ||
        ed->variants[0].npayload != 1 ||
        ed->variants[0].payload[0].resolved != TID_STR ||
        !ident_eq_cstr(ed->variants[1].name, "Code", 4) ||
        ed->variants[1].npayload != 1 ||
        ed->variants[1].payload[0].resolved != TID_I64) {
        diag_set(s->diag, E0369, off,
                 "prelude Error must have variants Message(str) and Code(i64)");
        return false;
    }
    *out = ed->type_id;
    return true;
}

static bool instantiate_function(Sema *s, FunctionDecl *tmpl, TypeId *args,
                                 size_t nargs, size_t off,
                                 FunctionDecl **out) {
    size_t i;
    FunctionDecl *fn;
    if (s->inst_depth > 32) {
        diag_set(s->diag, E0342, off,
                 "generic instantiation depth exceeded");
        return false;
    }
    {
        FunctionDecl *existing = (FunctionDecl *)inst_map_get(
            &s->func_insts, tmpl, args, nargs, NULL, 0);
        if (existing != NULL) {
            *out = existing;
            return true;
        }
    }
    fn = (FunctionDecl *)arena_alloc(s->arena, sizeof(FunctionDecl));
    memset(fn, 0, sizeof(*fn));
    fn->ret_type = clone_typeref(s, &tmpl->ret_type);
    fn->name = tmpl->name;
    fn->name_offset = tmpl->name_offset;
    fn->nparams = tmpl->nparams;
    if (tmpl->nparams > 0) {
        fn->params = (Param *)arena_alloc(
            s->arena, tmpl->nparams * sizeof(Param));
        for (i = 0; i < tmpl->nparams; i++) {
            fn->params[i] = tmpl->params[i];
            fn->params[i].type = clone_typeref(s, &tmpl->params[i].type);
            fn->params[i].is_fn_param = false;
            fn->params[i].fn_target = NULL;
        }
    }
    fn->body = clone_stmt(s, tmpl->body);
    fn->clauses = clone_clauses(s, tmpl->clauses, tmpl->nclauses);
    fn->nclauses = tmpl->nclauses;
    fn->type_params = tmpl->type_params;
    fn->ntype_params = tmpl->ntype_params;
    fn->origin = tmpl;
    fn->ntype_args = nargs;
    if (nargs > 0) {
        fn->type_arg_ids = (TypeId *)arena_alloc(
            s->arena, nargs * sizeof(TypeId));
        memcpy(fn->type_arg_ids, args, nargs * sizeof(TypeId));
    }
    fn->is_template = false;
    fn->is_extern = false;
    fn->is_drop = tmpl->is_drop;
    fn->drop_type_name = tmpl->drop_type_name;
    fn->drop_type_offset = tmpl->drop_type_offset;
    fn->emitted = false;
    fn->result_slot = UINT32_MAX;
    fn->ret_type_id = TID_INVALID;
    sema_push_function(s, fn);
    inst_map_insert(s, &s->func_insts, tmpl, fn->type_arg_ids,
                    fn->ntype_args, NULL, 0, fn);
    {
        size_t saved_mod = s->cur_mod;
        sema_set_mod(s, tmpl->name_offset);
    sema_push_bind(s, tmpl->type_params, args, nargs);
    s->inst_depth++;
    if (!resolve_type(s, &fn->ret_type, true)) {
        s->inst_depth--;
        sema_pop_bind(s);
        return false;
    }
    fn->ret_type_id = fn->ret_type.resolved;
    for (i = 0; i < fn->nparams; i++) {
        Param *pm = &fn->params[i];
        size_t pj;
        if (!resolve_type(s, &pm->type, true)) {
            s->inst_depth--;
            sema_pop_bind(s);
            return false;
        }
        if (!pm->type.is_ref &&
            type_kind(s, pm->type.resolved) == TY_VOID) {
            s->inst_depth--;
            sema_pop_bind(s);
            diag_set(s->diag, E0319, pm->type.span.offset, NULL);
            return false;
        }
        for (pj = 0; pj < i; pj++) {
            if (ident_eq(fn->params[pj].name, pm->name)) {
                s->inst_depth--;
                sema_pop_bind(s);
                diag_set(s->diag, E0313, pm->name.offset, NULL);
                return false;
            }
        }
    }
        s->inst_depth--;
        sema_pop_bind(s);
        s->cur_mod = saved_mod;
    }
    *out = fn;
    return true;
}



static bool instantiate_impl_method(Sema *s, ImplDecl *impl,
                                    FunctionDecl *tmpl, TypeId self_tid,
                                    const TypeId *impl_args,
                                    const TypeId *method_args,
                                    size_t nmethod_args, size_t off,
                                    FunctionDecl **out) {
    static const char self_name_bytes[] = "Self";
    GenericParamDecl combo_params[AEGIR_MAX_GENERIC_PARAMS * 3u + 1u];
    TypeId combo_args[AEGIR_MAX_GENERIC_PARAMS * 3u + 1u];
    TypeId bind_tmp[AEGIR_MAX_GENERIC_PARAMS];
    size_t ntrait = impl->trait != NULL ? impl->trait->ntype_params : 0u;
    size_t ncombo = 1u + ntrait + impl->ntype_params + nmethod_args;
    size_t i;
    size_t trait_base = 1u;
    size_t impl_base = 1u + ntrait;
    size_t method_base = impl_base + impl->ntype_params;
    FunctionDecl *fn;
    if (ncombo > AEGIR_MAX_GENERIC_PARAMS * 3u + 1u) {
        internal_error_fatal("impl method type parameter overflow");
    }
    if (s->inst_depth > 32) {
        diag_set(s->diag, E0343, off,
                 "generic instantiation depth exceeded");
        return false;
    }
    memset(combo_params, 0, sizeof(combo_params));
    memset(combo_args, 0, sizeof(combo_args));
    combo_params[0].name.data = self_name_bytes;
    combo_params[0].name.len = 4u;
    combo_params[0].name.offset = tmpl->name_offset;
    combo_args[0] = self_tid;
    for (i = 0; i < ntrait; i++) {
        combo_params[trait_base + i] = impl->trait->type_params[i];
    }
    if (ntrait > 0) {
        if (impl->ntrait_args != ntrait) {
            diag_set(s->diag, E0342, off,
                     "wrong number of trait type arguments");
            return false;
        }
        if (impl->ntype_params > 0) {
            size_t bi;
            for (bi = 0; bi < impl->ntype_params; bi++) {
                bind_tmp[bi] = impl_args[bi];
            }
            sema_push_bind(s, impl->type_params, bind_tmp,
                           impl->ntype_params);
        }
        for (i = 0; i < ntrait; i++) {
            TypeRef tr = clone_typeref(s, &impl->trait_args[i]);
            if (!resolve_type_arg_for_param(
                    s, &tr, &impl->trait->type_params[i], false,
                    &combo_args[trait_base + i])) {
                if (impl->ntype_params > 0) {
                    sema_pop_bind(s);
                }
                return false;
            }
        }
        if (impl->ntype_params > 0) {
            sema_pop_bind(s);
        }
    }
    for (i = 0; i < impl->ntype_params; i++) {
        combo_params[impl_base + i] = impl->type_params[i];
        combo_args[impl_base + i] = impl_args[i];
    }
    for (i = 0; i < nmethod_args; i++) {
        combo_params[method_base + i] = tmpl->type_params[i];
        combo_args[method_base + i] = method_args[i];
    }
    {
        FunctionDecl *existing = (FunctionDecl *)inst_map_get(
            &s->func_insts, tmpl, combo_args, ncombo, NULL, 0);
        if (existing != NULL) {
            *out = existing;
            return true;
        }
    }
    fn = (FunctionDecl *)arena_alloc(s->arena, sizeof(FunctionDecl));
    memset(fn, 0, sizeof(*fn));
    fn->ret_type = clone_typeref(s, &tmpl->ret_type);
    fn->name = tmpl->name;
    fn->name_offset = tmpl->name_offset;
    fn->nparams = tmpl->nparams;
    if (tmpl->nparams > 0) {
        fn->params = (Param *)arena_alloc(
            s->arena, tmpl->nparams * sizeof(Param));
        for (i = 0; i < tmpl->nparams; i++) {
            fn->params[i] = tmpl->params[i];
            fn->params[i].type = clone_typeref(s, &tmpl->params[i].type);
        }
    }
    fn->body = clone_stmt(s, tmpl->body);
    fn->clauses = clone_clauses(s, tmpl->clauses, tmpl->nclauses);
    fn->nclauses = tmpl->nclauses;
    fn->type_params = (GenericParamDecl *)arena_alloc(
        s->arena, ncombo * sizeof(GenericParamDecl));
    memcpy(fn->type_params, combo_params, ncombo * sizeof(GenericParamDecl));
    fn->ntype_params = ncombo;
    fn->origin = tmpl;
    fn->ntype_args = ncombo;
    fn->type_arg_ids = (TypeId *)arena_alloc(
        s->arena, ncombo * sizeof(TypeId));
    memcpy(fn->type_arg_ids, combo_args, ncombo * sizeof(TypeId));
    fn->is_template = false;
    fn->is_extern = false;
    fn->is_impl_method = true;
    fn->impl_decl = impl;
    fn->trait_method = tmpl->trait_method;
    fn->emitted = false;
    fn->result_slot = UINT32_MAX;
    fn->ret_type_id = TID_INVALID;
    sema_push_function(s, fn);
    inst_map_insert(s, &s->func_insts, tmpl, fn->type_arg_ids,
                    fn->ntype_args, NULL, 0, fn);
    {
        size_t saved_mod = s->cur_mod;
        ImplDecl *saved_impl = s->cur_impl;
        sema_set_mod(s, impl->kw_offset);
        s->cur_impl = impl;
    sema_push_bind(s, fn->type_params, fn->type_arg_ids, ncombo);
    s->inst_depth++;
    if (!resolve_type(s, &fn->ret_type, true)) {
        s->inst_depth--;
        sema_pop_bind(s);
        s->cur_impl = saved_impl;
        return false;
    }
    fn->ret_type_id = fn->ret_type.resolved;
    for (i = 0; i < fn->nparams; i++) {
        Param *pm = &fn->params[i];
        size_t pj;
        if (!resolve_type(s, &pm->type, true)) {
            s->inst_depth--;
            sema_pop_bind(s);
            s->cur_impl = saved_impl;
            return false;
        }
        if (!pm->type.is_ref &&
            type_kind(s, pm->type.resolved) == TY_VOID) {
            s->inst_depth--;
            sema_pop_bind(s);
            s->cur_impl = saved_impl;
            diag_set(s->diag, E0319, pm->type.span.offset, NULL);
            return false;
        }
        for (pj = 0; pj < i; pj++) {
            if (ident_eq(fn->params[pj].name, pm->name)) {
                s->inst_depth--;
                sema_pop_bind(s);
                s->cur_impl = saved_impl;
                diag_set(s->diag, E0313, pm->name.offset, NULL);
                return false;
            }
        }
    }
        s->inst_depth--;
        sema_pop_bind(s);
        s->cur_mod = saved_mod;
        s->cur_impl = saved_impl;
    }
    *out = fn;
    return true;
}

#define SEMA_SCOPE_INDEX_MIN 12u



#define SEMA_SCOPE_INDEX_MIN 12u

static void scope_index_rebuild(Sema *s, Scope *sc, size_t new_cap) {
    ScopeSlot *fresh;
    size_t i;
    if (new_cap < 16u) {
        new_cap = 16u;
    }
    if (new_cap > SIZE_MAX / sizeof(ScopeSlot)) {
        internal_error_fatal("scope index capacity overflow");
    }
    fresh = (ScopeSlot *)arena_alloc(s->arena, new_cap * sizeof(ScopeSlot));
    for (i = 0; i < sc->len; i++) {
        size_t mask = new_cap - 1u;
        size_t j = (size_t)ident_hash(sc->entries[i].name) & mask;
        while (fresh[j].name.data != NULL) {
            if (ident_eq(fresh[j].name, sc->entries[i].name)) {
                fresh[j].index = i;
                j = SIZE_MAX;
                break;
            }
            j = (j + 1u) & mask;
        }
        if (j != SIZE_MAX) {
            fresh[j].name = sc->entries[i].name;
            fresh[j].index = i;
        }
    }
    sc->slots = fresh;
    sc->slot_cap = new_cap;
}

static void scope_index_put(Scope *sc, Ident name, size_t index) {
    size_t mask;
    size_t i;
    if (sc->slot_cap == 0) {
        return;
    }
    mask = sc->slot_cap - 1u;
    i = (size_t)ident_hash(name) & mask;
    while (sc->slots[i].name.data != NULL) {
        if (ident_eq(sc->slots[i].name, name)) {
            sc->slots[i].index = index;
            return;
        }
        i = (i + 1u) & mask;
    }
    sc->slots[i].name = name;
    sc->slots[i].index = index;
}

static bool scope_index_get(const Scope *sc, Ident name, size_t *out_index) {
    size_t mask;
    size_t i;
    if (sc->slot_cap == 0) {
        return false;
    }
    mask = sc->slot_cap - 1u;
    i = (size_t)ident_hash(name) & mask;
    while (sc->slots[i].name.data != NULL) {
        if (ident_eq(sc->slots[i].name, name)) {
            *out_index = sc->slots[i].index;
            return true;
        }
        i = (i + 1u) & mask;
    }
    return false;
}

static void scope_index_add(Sema *s, Scope *sc, Ident name, size_t index) {
    if (sc->slot_cap == 0) {
        if (sc->len > SEMA_SCOPE_INDEX_MIN) {
            scope_index_rebuild(s, sc, 32u);
        }
        return;
    }
    if ((sc->len + 1u) * 2u > sc->slot_cap) {
        scope_index_rebuild(s, sc, sc->slot_cap * 2u);
        return;
    }
    scope_index_put(sc, name, index);
}

static void push_scope(Sema *s) {
    if (s->scope_count >= SEMA_MAX_SCOPES) {
        internal_error_fatal("scope stack overflow");
    }
    memset(&s->scopes[s->scope_count], 0, sizeof(Scope));
    s->scope_count++;
}

static void pop_scope(Sema *s) {
    size_t i;
    size_t w = 0;
    uint32_t depth;
    if (s->scope_count == 0) {
        internal_error_fatal("scope stack underflow");
    }
    depth = (uint32_t)s->scope_count;
    for (i = 0; i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (br->is_lexical && br->scope_depth == depth) {
            continue;
        }
        if (w != i) {
            s->borrows[w] = *br;
        }
        w++;
    }
    s->nborrows = w;
    s->scope_count--;
}

static void scope_add(Sema *s, Scope *sc, Ident name, TypeId type,
                      uint32_t slot) {
    if (sc->len == sc->cap) {
        size_t new_cap = sc->cap == 0 ? 8 : sc->cap * 2;
        if (new_cap < sc->cap) {
            internal_error_fatal("scope capacity overflow");
        }
        sc->entries = (ScopeEntry *)arena_grow(
            s->arena, sc->entries, sc->len, new_cap, sizeof(ScopeEntry));
        sc->cap = new_cap;
    }
    sc->entries[sc->len].name = name;
    sc->entries[sc->len].type = type;
    sc->entries[sc->len].slot = slot;
    sc->entries[sc->len].cd = NULL;
    sc->len++;
    scope_index_add(s, sc, name, sc->len - 1u);
}

static void scope_add_const(Sema *s, Scope *sc, Ident name, TypeId type,
                            ConstDecl *cd) {
    if (sc->len == sc->cap) {
        size_t new_cap = sc->cap == 0 ? 8 : sc->cap * 2;
        if (new_cap < sc->cap) {
            internal_error_fatal("scope capacity overflow");
        }
        sc->entries = (ScopeEntry *)arena_grow(
            s->arena, sc->entries, sc->len, new_cap, sizeof(ScopeEntry));
        sc->cap = new_cap;
    }
    sc->entries[sc->len].name = name;
    sc->entries[sc->len].type = type;
    sc->entries[sc->len].slot = UINT32_MAX;
    sc->entries[sc->len].cd = cd;
    sc->len++;
    scope_index_add(s, sc, name, sc->len - 1u);
}

static ScopeEntry *scope_lookup_entry(Scope *sc, Ident name) {
    size_t idx;
    size_t i;
    if (sc->slot_cap != 0) {
        if (scope_index_get(sc, name, &idx) && idx < sc->len) {
            return &sc->entries[idx];
        }
        return NULL;
    }
    for (i = sc->len; i > 0; i--) {
        if (ident_eq(sc->entries[i - 1].name, name)) {
            return &sc->entries[i - 1];
        }
    }
    return NULL;
}

static ScopeEntry *scope_find_current(Sema *s, Ident name) {
    if (s->scope_count == 0) {
        return NULL;
    }
    return scope_lookup_entry(&s->scopes[s->scope_count - 1], name);
}

static ScopeEntry *lookup_scope_value(Sema *s, Ident name) {
    size_t si;
    for (si = s->scope_count; si > 0; si--) {
        ScopeEntry *ent = scope_lookup_entry(&s->scopes[si - 1], name);
        if (ent != NULL) {
            return ent;
        }
    }
    return NULL;
}

static bool lookup_local(Sema *s, Ident name, TypeId *out_type,
                         uint32_t *out_slot) {
    ScopeEntry *ent = lookup_scope_value(s, name);
    if (ent == NULL || ent->cd != NULL) {
        return false;
    }
    *out_type = ent->type;
    *out_slot = ent->slot;
    return true;
}

static void typevec_append(Sema *s, TypeId t) {
    TypeVec *v = &s->local_types;
    TypeVec *ss = &s->slot_scope;
    TypeVec *rs = &s->slot_ref_scope;
    TypeVec *rc = &s->slot_ref_src;
    U32Vec *m = &s->moved;
    U8Vec *e = &s->ref_ext;
    if (v->len == v->cap) {
        size_t new_cap = v->cap == 0 ? 8 : v->cap * 2;
        if (new_cap < v->cap) {
            internal_error_fatal("type vector overflow");
        }
        v->items = (TypeId *)arena_grow(s->arena, v->items, v->len, new_cap,
                                        sizeof(TypeId));
        v->cap = new_cap;
    }
    if (m->len == m->cap) {
        size_t new_cap = m->cap == 0 ? 8 : m->cap * 2;
        if (new_cap < m->cap) {
            internal_error_fatal("moved vector overflow");
        }
        m->items = (uint32_t *)arena_grow(s->arena, m->items, m->len, new_cap,
                                          sizeof(uint32_t));
        m->cap = new_cap;
    }
    if (e->len == e->cap) {
        size_t new_cap = e->cap == 0 ? 8 : e->cap * 2;
        if (new_cap < e->cap) {
            internal_error_fatal("reference origin vector overflow");
        }
        e->items = (uint8_t *)arena_grow(s->arena, e->items, e->len, new_cap,
                                         sizeof(uint8_t));
        e->cap = new_cap;
    }
    if (ss->len == ss->cap) {
        size_t new_cap = ss->cap == 0 ? 8 : ss->cap * 2;
        if (new_cap < ss->cap) {
            internal_error_fatal("slot scope vector overflow");
        }
        ss->items = (TypeId *)arena_grow(s->arena, ss->items, ss->len,
                                         new_cap, sizeof(TypeId));
        ss->cap = new_cap;
    }
    if (rs->len == rs->cap) {
        size_t new_cap = rs->cap == 0 ? 8 : rs->cap * 2;
        if (new_cap < rs->cap) {
            internal_error_fatal("slot reference scope vector overflow");
        }
        rs->items = (TypeId *)arena_grow(s->arena, rs->items, rs->len,
                                         new_cap, sizeof(TypeId));
        rs->cap = new_cap;
    }
    if (rc->len == rc->cap) {
        size_t new_cap = rc->cap == 0 ? 8 : rc->cap * 2;
        if (new_cap < rc->cap) {
            internal_error_fatal("slot reference source vector overflow");
        }
        rc->items = (TypeId *)arena_grow(s->arena, rc->items, rc->len,
                                         new_cap, sizeof(TypeId));
        rc->cap = new_cap;
    }
    v->items[v->len++] = t;
    rc->items[rc->len++] = 0;
    ss->items[ss->len++] = 0;
    rs->items[rs->len++] = 0;
    m->items[m->len++] = 0;
    e->items[e->len++] = 0;
}

static uint32_t slot_scope_get(const Sema *s, uint32_t slot) {
    if ((size_t)slot >= s->slot_scope.len) {
        return (uint32_t)s->scope_count;
    }
    return s->slot_scope.items[slot];
}

static void slot_scope_set(Sema *s, uint32_t slot, uint32_t depth) {
    if ((size_t)slot >= s->slot_scope.len) {
        internal_error_fatal("bad local slot for declaration scope");
    }
    s->slot_scope.items[slot] = (TypeId)depth;
}

static uint32_t slot_ref_scope_get(const Sema *s, uint32_t slot) {
    if ((size_t)slot >= s->slot_ref_scope.len) {
        return (uint32_t)s->scope_count;
    }
    return s->slot_ref_scope.items[slot];
}

static void slot_ref_scope_set(Sema *s, uint32_t slot, uint32_t depth) {
    if ((size_t)slot >= s->slot_ref_scope.len) {
        internal_error_fatal("bad local slot for reference scope");
    }
    s->slot_ref_scope.items[slot] = (TypeId)depth;
}

static uint32_t alloc_slot(Sema *s, TypeId t) {
    uint32_t slot;
    if (s->local_types.len >= (size_t)UINT32_MAX) {
        internal_error_fatal("too many local variables");
    }
    slot = (uint32_t)s->local_types.len;
    typevec_append(s, t);
    return slot;
}

static bool has_borrow_any(const Sema *s, uint32_t slot) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].target_slot == slot) {
            return true;
        }
    }
    return false;
}

static bool has_mut_borrow(const Sema *s, uint32_t slot) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].target_slot == slot && s->borrows[i].is_mut) {
            return true;
        }
    }
    return false;
}

static uint32_t add_borrow(Sema *s, uint32_t slot, bool is_mut, bool is_match) {
    BorrowRec *br;
    if (s->nborrows == s->borrows_cap) {
        size_t new_cap = s->borrows_cap == 0 ? 8 : s->borrows_cap * 2;
        if (new_cap < s->borrows_cap) {
            internal_error_fatal("borrow vector overflow");
        }
        s->borrows = (BorrowRec *)arena_grow(s->arena, s->borrows,
                                             s->nborrows, new_cap,
                                             sizeof(BorrowRec));
        s->borrows_cap = new_cap;
    }
    br = &s->borrows[s->nborrows++];
    br->id = s->next_borrow_id++;
    br->target_slot = slot;
    br->is_mut = is_mut;
    br->is_match = is_match;
    br->is_lexical = false;
    br->scope_depth = 0;
    br->owner_slot = 0;
    br->has_owner = false;
    br->release_after_stmt = UINT32_MAX;
    return br->id;
}

static void add_lexical_borrow_at(Sema *s, uint32_t slot, bool is_mut,
                                  uint32_t scope_depth) {
    BorrowRec *br;
    (void)add_borrow(s, slot, is_mut, false);
    br = &s->borrows[s->nborrows - 1];
    br->is_lexical = true;
    br->scope_depth = scope_depth;
    if (s->nll_collecting_local) {
        br->owner_slot = BORROW_OWNER_PENDING;
    }
}

static void add_lexical_borrow(Sema *s, uint32_t slot, bool is_mut) {
    add_lexical_borrow_at(s, slot, is_mut, (uint32_t)s->scope_count);
}

static void add_scoped_borrow(Sema *s, uint32_t slot, bool is_mut,
                              uint32_t depth) {
    BorrowRec *br;
    (void)add_borrow(s, slot, is_mut, false);
    br = &s->borrows[s->nborrows - 1];
    br->is_lexical = true;
    br->scope_depth = depth;
    br->owner_slot = 0;
    br->has_owner = false;
    br->release_after_stmt = UINT32_MAX;
}

static uint32_t nll_current_release_after(const Sema *s) {
    uint32_t idx;
    if (s->nll_ctx == NULL) {
        return UINT32_MAX;
    }
    idx = s->nll_ctx->cur_stmt;
    if ((size_t)idx >= s->nll_ctx->nstmts) {
        return UINT32_MAX;
    }
    if (s->nll_ctx->pinned[idx]) {
        return UINT32_MAX;
    }
    return s->nll_ctx->last_use[idx];
}

static void nll_finalize_local_borrows(Sema *s, uint32_t owner_slot,
                                       uint32_t release_after,
                                       bool attach_owner) {
    size_t i;
    uint32_t depth = (uint32_t)s->scope_count;
    for (i = 0; i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (br->is_lexical && !br->has_owner &&
            br->owner_slot == BORROW_OWNER_PENDING) {
            if (attach_owner && br->scope_depth == depth) {
                br->owner_slot = owner_slot;
                br->has_owner = true;
                br->release_after_stmt = release_after;
            } else {
                br->owner_slot = 0;
            }
        }
    }
}

static void nll_clear_pending_borrows(Sema *s) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (br->is_lexical && !br->has_owner &&
            br->owner_slot == BORROW_OWNER_PENDING) {
            br->owner_slot = 0;
        }
    }
}

static void nll_release_after_stmt(Sema *s, uint32_t stmt_idx) {
    size_t i;
    size_t w = 0;
    uint32_t depth = (uint32_t)s->scope_count;
    for (i = 0; i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (br->is_lexical && br->scope_depth == depth &&
            br->has_owner && br->release_after_stmt != UINT32_MAX &&
            stmt_idx >= br->release_after_stmt) {
            continue;
        }
        if (w != i) {
            s->borrows[w] = *br;
        }
        w++;
    }
    s->nborrows = w;
}

static void remove_borrow_id(Sema *s, uint32_t id) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].id == id) {
            /* Callers truncate to a saved length, so keep the order. */
            memmove(&s->borrows[i], &s->borrows[i + 1u],
                    (s->nborrows - i - 1u) * sizeof(BorrowRec));
            s->nborrows--;
            return;
        }
    }
}

static void clear_temp_borrows(Sema *s) {
    size_t i;
    size_t w = 0;
    for (i = 0; i < s->nborrows; i++) {
        if (s->borrows[i].is_match || s->borrows[i].is_lexical) {
            if (w != i) {
                s->borrows[w] = s->borrows[i];
            }
            w++;
        }
    }
    s->nborrows = w;
}

/* End the temporary borrows created since `mark` (a `next_borrow_id` value).
 * Older ones belong to an enclosing expression that is still being built. */
static void clear_temp_borrows_since(Sema *s, uint32_t mark) {
    size_t i;
    size_t w = 0;
    for (i = 0; i < s->nborrows; i++) {
        const BorrowRec *br = &s->borrows[i];
        if (br->is_match || br->is_lexical || br->id < mark) {
            if (w != i) {
                s->borrows[w] = *br;
            }
            w++;
        }
    }
    s->nborrows = w;
}

/* The arms of a match read a temporary scrutinee, so what it borrows stays
 * borrowed until the match ends. */
static void hold_scrutinee_borrows(Sema *s, uint32_t mark, uint32_t slot) {
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (!br->is_match && !br->is_lexical && br->id >= mark) {
            br->is_match = true;
            br->has_owner = true;
            br->owner_slot = slot;
            br->scope_depth = (uint32_t)s->scope_count;
        }
    }
}

/* Lift the borrows with ids in [from, to) while an arm that binds no reference
 * runs: nothing in it can reach the scrutinee any more. Returns the lifted
 * targets in record order for resume_borrows. */
static uint32_t *suspend_borrows(Sema *s, uint32_t from, uint32_t to) {
    uint32_t *targets = NULL;
    size_t n = 0;
    size_t i;
    for (i = 0; i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (br->id < from || br->id >= to || br->is_lexical) {
            continue;
        }
        if (targets == NULL) {
            targets = (uint32_t *)xmalloc_or_fatal(
                (s->nborrows - i) * sizeof(uint32_t));
        }
        targets[n++] = br->target_slot;
        br->target_slot = BORROW_SUSPENDED;
    }
    return targets;
}

static void resume_borrows(Sema *s, uint32_t *targets, uint32_t from,
                           uint32_t to) {
    size_t n = 0;
    size_t i;
    for (i = 0; targets != NULL && i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (br->id >= from && br->id < to &&
            br->target_slot == BORROW_SUSPENDED) {
            br->target_slot = targets[n++];
        }
    }
    free(targets);
}

static void release_scrutinee_borrows(Sema *s, uint32_t slot) {
    size_t i;
    size_t w = 0;
    for (i = 0; i < s->nborrows; i++) {
        const BorrowRec *br = &s->borrows[i];
        if (br->is_match && br->has_owner && br->owner_slot == slot) {
            continue;
        }
        if (w != i) {
            s->borrows[w] = *br;
        }
        w++;
    }
    s->nborrows = w;
}

static uint32_t global_borrow_slot(uint32_t index) {
    return UINT32_C(0x80000000) | index;
}

typedef struct RefOrigin {
    bool has_ref;
    bool local;
    uint32_t local_scope;
} RefOrigin;

static RefOrigin ref_origin_none(void) {
    RefOrigin o;
    memset(&o, 0, sizeof(o));
    return o;
}

static void ref_origin_merge(RefOrigin *acc, RefOrigin add) {
    if (!add.has_ref) {
        return;
    }
    acc->has_ref = true;
    if (add.local) {
        acc->local = true;
        if (add.local_scope > acc->local_scope) {
            acc->local_scope = add.local_scope;
        }
    }
}

static RefOrigin ref_origin_local(const Sema *s, uint32_t scope) {
    RefOrigin o;
    memset(&o, 0, sizeof(o));
    o.has_ref = true;
    o.local = true;
    o.local_scope = scope == 0 ? (uint32_t)s->scope_count : scope;
    return o;
}

/* The innermost reference-typed base of the field path `e`, or NULL when the
 * path stays inside one local variable. */
static const Expr *borrow_path_ref_base(const Sema *s, const Expr *e) {
    while (e != NULL) {
        if (e->kind == EX_GROUP) {
            e = e->u.group.inner;
        } else if (e->kind == EX_FIELD) {
            e = e->u.field.base;
            if (e != NULL && type_is_ref_id(s, e->resolved_type)) {
                return e;
            }
        } else {
            return NULL;
        }
    }
    return NULL;
}

static bool expr_is_slot_ref(const Sema *s, const Expr *e) {
    return e->kind == EX_CALL && e->call_is_builtin &&
           e->call_target == (uint32_t)BI_SLOT_LOAD &&
           type_is_ref_id(s, e->resolved_type);
}

static RefOrigin expr_ref_origin(Sema *s, const Expr *e) {
    RefOrigin out;
    out = ref_origin_none();
    if (e == NULL || e->resolved_type == TID_INVALID) {
        return out;
    }
    switch (e->kind) {
    case EX_GROUP:
        return expr_ref_origin(s, e->u.group.inner);
    case EX_VAR:
        if (!type_contains_ref(s, e->resolved_type)) {
            return out;
        }
        if (e->is_global) {
            out.has_ref = true;
            return out;
        }
        if (e->local_slot == UINT32_MAX) {
            return ref_origin_local(s, (uint32_t)s->scope_count);
        }
        out.has_ref = true;
        if (!ref_slot_external(s, e->local_slot)) {
            out.local = true;
            out.local_scope = slot_ref_scope_get(s, e->local_slot);
            if (out.local_scope == 0) {
                out.local_scope = (uint32_t)s->scope_count;
            }
        }
        return out;
    case EX_BORROW: {
        /* A field reached through a reference lives where that reference
         * points, not in this function. */
        const Expr *via = borrow_path_ref_base(s, e->u.borrow.operand);
        if (via != NULL) {
            out = expr_ref_origin(s, via);
        }
        if (!out.has_ref) {
            out = ref_origin_local(s, (uint32_t)s->scope_count);
        }
        return out;
    }
    case EX_FIELD:
        if (!type_contains_ref(s, e->resolved_type)) {
            return out;
        }
        out = expr_ref_origin(s, e->u.field.base);
        if (!out.has_ref) {
            out = ref_origin_local(s, (uint32_t)s->scope_count);
        }
        return out;
    case EX_INDEX:
        if (!type_contains_ref(s, e->resolved_type)) {
            return out;
        }
        out = expr_ref_origin(s, e->u.index.base);
        if (!out.has_ref) {
            out = ref_origin_local(s, (uint32_t)s->scope_count);
        }
        return out;
    case EX_UNARY:
        if (e->u.unary.op != UNARY_DEREF ||
            !type_contains_ref(s, e->resolved_type)) {
            return out;
        }
        out = expr_ref_origin(s, e->u.unary.operand);
        if (!out.has_ref) {
            out = ref_origin_local(s, (uint32_t)s->scope_count);
        }
        return out;
    case EX_STRUCT_LIT:
        {
            size_t i;
            for (i = 0; i < e->u.struct_lit.nfields; i++) {
                ref_origin_merge(&out,
                    expr_ref_origin(s, e->u.struct_lit.fields[i].value));
            }
            if (type_contains_ref(s, e->resolved_type) && !out.has_ref) {
                out = ref_origin_local(s, (uint32_t)s->scope_count);
            }
        }
        return out;
    case EX_VARIANT:
        {
            size_t i;
            for (i = 0; i < e->u.variant.nargs; i++) {
                ref_origin_merge(&out,
                    expr_ref_origin(s, e->u.variant.args[i]));
            }
        }
        return out;
    case EX_ARRAY_LIT:
        {
            size_t i;
            for (i = 0; i < e->u.array_lit.count; i++) {
                ref_origin_merge(&out,
                    expr_ref_origin(s, e->u.array_lit.items[i]));
            }
            if (type_contains_ref(s, e->resolved_type) && !out.has_ref) {
                out = ref_origin_local(s, (uint32_t)s->scope_count);
            }
        }
        return out;
    case EX_CALL:
        if (!type_contains_ref(s, e->resolved_type)) {
            return out;
        }
        if (expr_is_slot_ref(s, e)) {
            /* The enclosing `unchecked` block vouches for the buffer. */
            out.has_ref = true;
            return out;
        }
        {
            size_t i;
            for (i = 0; i < e->u.call.nargs; i++) {
                ref_origin_merge(&out,
                    expr_ref_origin(s, e->u.call.args[i]));
            }
            if (!out.has_ref) {
                out = ref_origin_local(s, (uint32_t)s->scope_count);
            }
        }
        return out;
    case EX_METHOD_CALL:
        if (!type_contains_ref(s, e->resolved_type)) {
            return out;
        }
        {
            size_t i;
            ref_origin_merge(&out,
                             expr_ref_origin(s, e->u.method_call.receiver));
            for (i = 0; i < e->u.method_call.nargs; i++) {
                ref_origin_merge(&out,
                    expr_ref_origin(s, e->u.method_call.args[i]));
            }
            if (!out.has_ref) {
                out = ref_origin_local(s, (uint32_t)s->scope_count);
            }
        }
        return out;
    case EX_MATCH:
        {
            size_t i;
            for (i = 0; i < e->u.match_e.narms; i++) {
                ref_origin_merge(&out, expr_ref_origin(
                    s, e->u.match_e.arms[i].value));
            }
        }
        return out;
    case EX_TRY:
        if (!type_contains_ref(s, e->resolved_type)) {
            return out;
        }
        out = expr_ref_origin(s, e->u.try_expr.operand);
        if (!out.has_ref) {
            out = ref_origin_local(s, (uint32_t)s->scope_count);
        }
        return out;
    default:
        return out;
    }
}

static bool expr_ref_holder_slot(Sema *s, const Expr *e, uint32_t *out) {
    for (;;) {
        if (e == NULL) {
            return false;
        }
        if (e->kind == EX_GROUP) {
            e = e->u.group.inner;
        } else if (e->kind == EX_VAR) {
            ScopeEntry *ent = lookup_scope_value(s, e->u.var.name);
            if (ent == NULL || ent->cd != NULL) {
                return false;
            }
            *out = ent->slot;
            return true;
        } else if (e->kind == EX_FIELD) {
            e = e->u.field.base;
        } else if (e->kind == EX_INDEX) {
            e = e->u.index.base;
        } else if (e->kind == EX_UNARY &&
                   e->u.unary.op == UNARY_DEREF) {
            e = e->u.unary.operand;
        } else {
            return false;
        }
    }
}

static bool expr_place_has_call(const Expr *e) {
    while (e != NULL && e->kind == EX_GROUP) {
        e = e->u.group.inner;
    }
    if (e == NULL) {
        return false;
    }
    if (e->kind == EX_CALL || e->kind == EX_METHOD_CALL) {
        return true;
    }
    if (e->kind == EX_FIELD) {
        return expr_place_has_call(e->u.field.base);
    }
    if (e->kind == EX_INDEX) {
        return expr_place_has_call(e->u.index.base);
    }
    if (e->kind == EX_UNARY && e->u.unary.op == UNARY_DEREF) {
        return expr_place_has_call(e->u.unary.operand);
    }
    return false;
}

static bool consume_mut_ref_value(Sema *s, Expr *e, size_t off) {
    Expr *root = unwrap_group_expr(e);
    uint32_t holder;
    if (root == NULL || !type_is_ref_mut_id(s, e->resolved_type)) {
        return true;
    }
    if (root->kind == EX_BORROW || root->kind == EX_CALL ||
        root->kind == EX_METHOD_CALL) {
        return true; /* a new reference; its borrows are tracked by origin */
    }
    if (expr_ref_holder_slot(s, root, &holder)) {
        uint32_t hscope;
        if (has_borrow_any(s, holder)) {
            diag_set(s->diag, E0402, off, NULL);
            return false;
        }
        hscope = slot_scope_get(s, holder);
        add_lexical_borrow_at(s, holder, true, hscope);
        return true;
    }
    diag_set(s->diag, E0402, off,
             "cannot copy a mutable reference; borrow directly or pass it as a reborrow");
    return false;
}

static bool expr_ref_holder_slot(Sema *s, const Expr *e, uint32_t *out);

/* Scope a stored borrow of the reference variable `holder` must cover. A
 * stored reborrow can leave the current block through an assignment, so it
 * lasts as long as the holder unless a new local owns it; pinning extends the
 * local case when that local is copied out. */
static uint32_t stored_reborrow_scope(const Sema *s, uint32_t holder) {
    return s->nll_collecting_local ? (uint32_t)s->scope_count
                                   : slot_scope_get(s, holder);
}

static void promote_stored_refs(Sema *s, const Expr *e);

/* Record that the value of `e` keeps the root of a borrowed place borrowed. */
static void promote_borrow_place(Sema *s, const Expr *e) {
    const Expr *op = e->u.borrow.operand;
    uint32_t root;
    if (op == NULL) {
        return;
    }
    if (op->kind == EX_VAR) {
        add_lexical_borrow(s, op->local_slot, e->u.borrow.is_mut);
    } else if (op->kind == EX_SLICE && op->slice_from_array) {
        add_lexical_borrow(s, op->local_slot, e->u.borrow.is_mut);
    } else if (expr_ref_holder_slot(s, op, &root)) {
        if (borrow_path_ref_base(s, op) != NULL) {
            add_lexical_borrow_at(s, root, e->u.borrow.is_mut,
                                  stored_reborrow_scope(s, root));
        } else {
            add_lexical_borrow(s, root, e->u.borrow.is_mut);
        }
    } else {
        promote_stored_refs(s, borrow_path_ref_base(s, op));
    }
}

static void promote_call_arg(Sema *s, const Expr *arg);

static void promote_stored_refs(Sema *s, const Expr *e) {
    if (e == NULL || e->resolved_type == TID_INVALID) {
        return;
    }
    switch (e->kind) {
    case EX_GROUP:
        promote_stored_refs(s, e->u.group.inner);
        break;
    case EX_BORROW:
        promote_borrow_place(s, e);
        break;
    case EX_STRUCT_LIT: {
        size_t i;
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            const Expr *v = e->u.struct_lit.fields[i].value;
            if (v != NULL &&
                type_contains_ref(s, v->resolved_type)) {
                promote_stored_refs(s, v);
            }
        }
        break;
    }
    case EX_VARIANT: {
        size_t i;
        for (i = 0; i < e->u.variant.nargs; i++) {
            const Expr *a = e->u.variant.args[i];
            if (a != NULL && type_contains_ref(s, a->resolved_type)) {
                promote_stored_refs(s, a);
            }
        }
        break;
    }
    case EX_ARRAY_LIT: {
        size_t i;
        for (i = 0; i < e->u.array_lit.count; i++) {
            const Expr *a = e->u.array_lit.items[i];
            if (a != NULL && type_contains_ref(s, a->resolved_type)) {
                promote_stored_refs(s, a);
            }
        }
        break;
    }
    case EX_FIELD:
        if (type_contains_ref(s, e->resolved_type)) {
            promote_stored_refs(s, e->u.field.base);
        }
        break;
    case EX_INDEX:
        if (type_contains_ref(s, e->resolved_type)) {
            promote_stored_refs(s, e->u.index.base);
        }
        break;
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF &&
            type_contains_ref(s, e->resolved_type)) {
            promote_stored_refs(s, e->u.unary.operand);
        }
        break;
    case EX_CALL:
        if (!type_contains_ref(s, e->resolved_type)) {
            break;
        }
        {
            size_t i;
            for (i = 0; i < e->u.call.nargs; i++) {
                promote_call_arg(s, e->u.call.args[i]);
            }
        }
        break;
    case EX_METHOD_CALL:
        if (type_contains_ref(s, e->resolved_type)) {
            size_t i;
            promote_call_arg(s, e->u.method_call.receiver);
            for (i = 0; i < e->u.method_call.nargs; i++) {
                promote_call_arg(s, e->u.method_call.args[i]);
            }
        }
        break;
    case EX_MATCH: {
        size_t i;
        if (type_contains_ref(s, e->u.match_e.scrutinee->resolved_type)) {
            promote_stored_refs(s, e->u.match_e.scrutinee);
        }
        for (i = 0; i < e->u.match_e.narms; i++) {
            const Expr *v = e->u.match_e.arms[i].value;
            if (v != NULL && type_contains_ref(s, v->resolved_type)) {
                promote_stored_refs(s, v);
            }
        }
        break;
    }
    case EX_TRY:
        if (type_contains_ref(s, e->resolved_type) ||
            type_contains_ref(s, e->u.try_expr.operand->resolved_type)) {
            promote_stored_refs(s, e->u.try_expr.operand);
        }
        break;
    default:
        break;
    }
}

static void promote_call_arg(Sema *s, const Expr *arg) {
    const Expr *root;
    uint32_t holder;
    if (arg == NULL || !type_contains_ref(s, arg->resolved_type)) {
        return;
    }
    root = arg;
    while (root->kind == EX_GROUP) {
        root = root->u.group.inner;
    }
    /* A `&mut` view passed as shared stays borrowed as shared. */
    if (root->kind != EX_BORROW &&
        (arg->shared_view != 0 ||
         type_is_ref_mut_id(s, root->resolved_type)) &&
        expr_ref_holder_slot(s, root, &holder)) {
        add_lexical_borrow_at(s, holder, arg->shared_view == 0,
                              stored_reborrow_scope(s, holder));
    }
    promote_stored_refs(s, arg);
}

/* The value held by `owner_slot` is copied into a longer-lived place, so its
 * borrows no longer end with the last use of that variable. */
static void nll_pin_rhs_borrow_owners(Sema *s, const Expr *e);

static void nll_pin_borrow_owner(Sema *s, uint32_t owner_slot) {
    const ActiveMatch *am;
    size_t i;
    while ((size_t)owner_slot < s->slot_ref_src.len &&
           s->slot_ref_src.items[owner_slot] != 0) {
        owner_slot = (uint32_t)s->slot_ref_src.items[owner_slot] - 1u;
    }
    for (am = s->active_matches; am != NULL; am = am->outer) {
        if (am->slot == owner_slot) {
            nll_pin_rhs_borrow_owners(s, am->scrutinee);
            break;
        }
    }
    for (i = 0; i < s->nborrows; i++) {
        BorrowRec *br = &s->borrows[i];
        if (!br->has_owner || br->owner_slot != owner_slot) {
            continue;
        }
        if (br->is_match) {
            /* Borrow of a temporary scrutinee: outlives the match now. */
            br->is_match = false;
            br->is_lexical = true;
            br->has_owner = false;
        }
        br->release_after_stmt = UINT32_MAX;
        if ((size_t)br->target_slot < s->local_types.len &&
            type_is_ref_like_id(s, s->local_types.items[br->target_slot])) {
            uint32_t depth = slot_scope_get(s, br->target_slot);
            if (depth < br->scope_depth) {
                br->scope_depth = depth;
            }
        }
    }
}

static void nll_pin_rhs_borrow_owners(Sema *s, const Expr *e) {
    size_t i;
    if (e == NULL || e->resolved_type == TID_INVALID) {
        return;
    }
    switch (e->kind) {
    case EX_GROUP:
        nll_pin_rhs_borrow_owners(s, e->u.group.inner);
        break;
    case EX_VAR:
        if (!e->is_global && e->local_slot != UINT32_MAX &&
            type_contains_ref(s, e->resolved_type)) {
            nll_pin_borrow_owner(s, e->local_slot);
        }
        break;
    case EX_BORROW:
        nll_pin_rhs_borrow_owners(
            s, borrow_path_ref_base(s, e->u.borrow.operand));
        break;
    case EX_FIELD:
        if (type_contains_ref(s, e->resolved_type)) {
            nll_pin_rhs_borrow_owners(s, e->u.field.base);
        }
        break;
    case EX_INDEX:
        if (type_contains_ref(s, e->resolved_type)) {
            nll_pin_rhs_borrow_owners(s, e->u.index.base);
        }
        break;
    case EX_SLICE:
        if (type_contains_ref(s, e->resolved_type)) {
            nll_pin_rhs_borrow_owners(s, e->u.slice.base);
        }
        break;
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF &&
            type_contains_ref(s, e->resolved_type)) {
            nll_pin_rhs_borrow_owners(s, e->u.unary.operand);
        }
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            const Expr *v = e->u.struct_lit.fields[i].value;
            if (v != NULL && type_contains_ref(s, v->resolved_type)) {
                nll_pin_rhs_borrow_owners(s, v);
            }
        }
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++) {
            const Expr *a = e->u.variant.args[i];
            if (a != NULL && type_contains_ref(s, a->resolved_type)) {
                nll_pin_rhs_borrow_owners(s, a);
            }
        }
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++) {
            const Expr *a = e->u.array_lit.items[i];
            if (a != NULL && type_contains_ref(s, a->resolved_type)) {
                nll_pin_rhs_borrow_owners(s, a);
            }
        }
        break;
    case EX_CALL:
        if (type_contains_ref(s, e->resolved_type)) {
            for (i = 0; i < e->u.call.nargs; i++) {
                const Expr *a = e->u.call.args[i];
                if (a != NULL && type_contains_ref(s, a->resolved_type)) {
                    nll_pin_rhs_borrow_owners(s, a);
                }
            }
        }
        break;
    case EX_METHOD_CALL:
        if (type_contains_ref(s, e->resolved_type)) {
            nll_pin_rhs_borrow_owners(s, e->u.method_call.receiver);
            for (i = 0; i < e->u.method_call.nargs; i++) {
                nll_pin_rhs_borrow_owners(s, e->u.method_call.args[i]);
            }
        }
        break;
    case EX_MATCH:
        if (type_contains_ref(s, e->u.match_e.scrutinee->resolved_type)) {
            nll_pin_rhs_borrow_owners(s, e->u.match_e.scrutinee);
        }
        for (i = 0; i < e->u.match_e.narms; i++) {
            const Expr *v = e->u.match_e.arms[i].value;
            if (v != NULL && type_contains_ref(s, v->resolved_type)) {
                nll_pin_rhs_borrow_owners(s, v);
            }
        }
        break;
    case EX_TRY:
        if (type_contains_ref(s, e->resolved_type) ||
            type_contains_ref(s, e->u.try_expr.operand->resolved_type)) {
            nll_pin_rhs_borrow_owners(s, e->u.try_expr.operand);
        }
        break;
    default:
        break;
    }
}

static uint32_t *moved_snapshot(const Sema *s, size_t n) {
    uint32_t *snap;
    if (n > SIZE_MAX / sizeof(uint32_t)) {
        internal_error_fatal("moved snapshot size overflow");
    }
    snap = (uint32_t *)xmalloc_or_fatal(n == 0 ? sizeof(uint32_t)
                                               : n * sizeof(uint32_t));
    if (n > 0) {
        memcpy(snap, s->moved.items, n * sizeof(uint32_t));
    }
    return snap;
}

static void moved_restore(Sema *s, size_t n, const uint32_t *snap) {
    if (n > 0) {
        memcpy(s->moved.items, snap, n * sizeof(uint32_t));
    }
}

static bool report_mismatch(Sema *s, Expr *e, DiagCode mismatch,
                            size_t mismatch_pos) {
    size_t off = (mismatch_pos != SIZE_MAX) ? mismatch_pos : e->span.offset;
    diag_set(s->diag, mismatch, off, NULL);
    return false;
}

static bool resolve_base_type(Sema *s, TypeRef *tr, bool allow_ref,
                              TypeId *out) {
    if (tr->is_projection) {
        TypeId proj;
        (void)allow_ref;
        if (!resolve_projection(s, tr, &proj)) {
            return false;
        }
        *out = proj;
        return true;
    }
    if (!tr->is_named) {
        TypeId id = (TypeId)tr->builtin;
        if ((size_t)id > (size_t)TID_BUF) {
            internal_error_fatal("invalid builtin type kind");
        }
        if (tr->ntype_args > 0) {
            TypeKind hk = (TypeKind)tr->builtin;
            TypeId payload;
            if (hk != TY_CHAN && hk != TY_MUTEX && hk != TY_ATOMIC) {
                diag_set(s->diag, E0342, tr->base_span.offset,
                         "builtin type takes no type arguments");
                return false;
            }
            if (tr->ntype_args != 1) {
                diag_set(s->diag, E0342, tr->base_span.offset,
                         "wrong number of type arguments");
                return false;
            }
            if (!resolve_type(s, &tr->type_args[0], false)) {
                return false;
            }
            payload = tr->type_args[0].resolved;
            if (!validate_handle_payload(s, hk, payload,
                                         tr->type_args[0].span.offset)) {
                return false;
            }
            *out = intern_handle_type(s, hk, payload);
            return true;
        }
        *out = id;
        return true;
    }
    {
        TypeId found = TID_INVALID;
        TypeKind kind = TY_VOID;
        if (!resolve_named_ref(s, allow_ref, tr->name, tr->type_args,
                               tr->ntype_args, tr->base_span.offset, &found,
                               &kind)) {
            if (s->diag->code == DIAG_NONE) {
                diag_set(s->diag, E0303, tr->base_span.offset, NULL);
            }
            return false;
        }
        *out = found;
        return true;
    }
}

static TypeId intern_array(Sema *s, TypeId elem, uint32_t len) {
    TypeId found = type_map_find_base(s, TY_ARRAY, elem, len);
    if (found != TID_INVALID) {
        return found;
    }
    return sema_add_type(s, TY_ARRAY, elem, len, NULL, NULL);
}

static TypeId intern_fn_type(Sema *s, TypeId ret, const TypeId *params,
                             size_t nparams) {
    TypeDef want;
    TypeId id;
    TypeId *copy = NULL;
    if (nparams > 0) {
        copy = (TypeId *)arena_alloc(s->arena, nparams * sizeof(TypeId));
        memcpy(copy, params, nparams * sizeof(TypeId));
    }
    memset(&want, 0, sizeof(want));
    want.kind = TY_FN;
    want.fn_ret = ret;
    want.nfn_params = (uint32_t)nparams;
    want.fn_params = copy;
    id = type_map_find(s, &want);
    if (id != TID_INVALID) {
        return id;
    }
    id = sema_add_type(s, TY_FN, ret, 0, NULL, NULL);
    s->prog->types[id].fn_ret = ret;
    s->prog->types[id].nfn_params = (uint32_t)nparams;
    s->prog->types[id].fn_params = copy;
    return id;
}

static bool resolve_type(Sema *s, TypeRef *tr, bool allow_ref) {
    TypeId base = TID_INVALID;
    TypeId elem;
    if (tr->is_slice) {
        TypeKind ek;
        if (!allow_ref) {
            diag_set(s->diag, E0327, tr->span.offset, NULL);
            return false;
        }
        if (!resolve_base_type(s, tr, allow_ref, &base)) {
            return false;
        }
        ek = type_kind(s, base);
        if (ek == TY_VOID) {
            diag_set(s->diag, E0319, tr->base_span.offset, NULL);
            return false;
        }
        if (!typekind_is_copy_scalar(ek)) {
            diag_set(s->diag, E0343, tr->base_span.offset,
                     "slice element type must be a Copy scalar or str");
            return false;
        }
        tr->resolved = intern_slice(s, base, tr->ref_mut);
        return true;
    }
    if (tr->is_ptr) {
        TypeKind ek;
        if (!resolve_base_type(s, tr, allow_ref, &base)) {
            return false;
        }
        ek = type_kind(s, base);
        if (ek == TY_VOID) {
            /* Opaque C `void *`/`const void *` pointer. */
            tr->resolved = intern_ptr(s, base, tr->ptr_mut);
            return true;
        }
        if (typekind_is_copy_scalar(ek)) {
            tr->resolved = intern_ptr(s, base, tr->ptr_mut);
            return true;
        }
        if ((s->ffi_ctx > 0u || s->unchecked_depth > 0u) && ek == TY_STRUCT) {
            tr->resolved = intern_ptr(s, base, tr->ptr_mut);
            return true;
        }
        diag_set(s->diag, E0343, tr->base_span.offset,
                 "pointer target type must be a Copy scalar, str, void, "
                 "or FFI struct");
        return false;
    }
    if (tr->is_fn) {
        if (tr->is_ref || tr->is_slice || tr->is_ptr || tr->is_array) {
            diag_set(s->diag, E0370, tr->span.offset,
                     "function type cannot be wrapped by a reference, "
                     "pointer, slice, or array");
            return false;
        }
        if (tr->fn_ret == NULL) {
            diag_set(s->diag, E0370, tr->base_span.offset,
                     "invalid function type");
            return false;
        }
        if (s->ffi_ctx > 0u || s->unchecked_depth > 0u) {
            TypeId fn_ret;
            TypeId fn_params[256];
            size_t nfn = 0;
            size_t fi;
            if (tr->nfn_params > 255u) {
                diag_set(s->diag, E0205, tr->base_span.offset,
                         "too many function type parameters");
                return false;
            }
            for (fi = 0; fi < tr->nfn_params; fi++) {
                TypeRef *pt = &tr->fn_params[fi];
                TypeId pty;
                if (!resolve_type(s, pt, true)) {
                    return false;
                }
                pty = pt->resolved;
                if (pty == TID_INVALID ||
                    (!pt->is_ref && type_kind(s, pty) == TY_VOID)) {
                    diag_set(s->diag, E0330, pt->span.offset,
                             "function pointer parameter cannot be void");
                    return false;
                }
                fn_params[nfn++] = pty;
            }
            if (!resolve_type(s, tr->fn_ret, true)) {
                return false;
            }
            fn_ret = tr->fn_ret->resolved;
            if (fn_ret == TID_INVALID) {
                return false;
            }
            tr->resolved = intern_fn_ptr(s, fn_ret, fn_params, nfn);
            return true;
        }
        {
            TypeId ptypes[AEGIR_MAX_PARAMS];
            size_t i;
            if (tr->nfn_params > AEGIR_MAX_PARAMS) {
                diag_set(s->diag, E0205, tr->base_span.offset,
                         "too many function parameters (max 255)");
                return false;
            }
            for (i = 0; i < tr->nfn_params; i++) {
                if (!resolve_type(s, &tr->fn_params[i], true)) {
                    return false;
                }
                if (!type_is_fn_param_ok(s, tr->fn_params[i].resolved)) {
                    diag_set(s->diag, E0370, tr->fn_params[i].span.offset,
                             "invalid function type parameter");
                    return false;
                }
                ptypes[i] = tr->fn_params[i].resolved;
            }
            if (!resolve_type(s, tr->fn_ret, true)) {
                return false;
            }
            if (type_kind(s, tr->fn_ret->resolved) != TY_VOID &&
                !type_is_fn_param_ok(s, tr->fn_ret->resolved)) {
                diag_set(s->diag, E0370, tr->fn_ret->span.offset,
                         "invalid function return type");
                return false;
            }
            tr->resolved = intern_fn_type(s, tr->fn_ret->resolved, ptypes,
                                          tr->nfn_params);
        }
        return true;
    }
    if (tr->is_ref) {
        if (!allow_ref) {
            diag_set(s->diag, E0327, tr->span.offset, NULL);
            return false;
        }
        if (!resolve_base_type(s, tr, true, &base)) {
            return false;
        }
        if (type_kind(s, base) == TY_VOID) {
            diag_set(s->diag, E0319, tr->base_span.offset, NULL);
            return false;
        }
        elem = intern_ref(s, base, tr->ref_mut);
        if (!tr->is_array) {
            tr->resolved = elem;
            return true;
        }
        /* `&T[N]`/`&mut T[N]` is a fixed array of N reference views. */
        if (tr->array_len == 0 || tr->array_len > AEGIR_MAX_ARRAY_LEN) {
            diag_set(s->diag, E0343, tr->span.offset,
                     "array length must be 1..65536");
            return false;
        }
        tr->resolved = intern_array(s, elem, tr->array_len);
        return true;
    }
    if (!resolve_base_type(s, tr, allow_ref, &base)) {
        return false;
    }
    if (tr->is_array) {
        TypeKind ek = type_kind(s, base);
        if (ek == TY_VOID) {
            diag_set(s->diag, E0319, tr->base_span.offset, NULL);
            return false;
        }
        if (!typekind_is_copy_scalar(ek) && ek != TY_REF_SHARED &&
            ek != TY_REF_MUT) {
            diag_set(s->diag, E0343, tr->base_span.offset,
                     "array element type must be Copy scalar, str, or a reference");
            return false;
        }
        if (tr->array_len == 0 || tr->array_len > AEGIR_MAX_ARRAY_LEN) {
            diag_set(s->diag, E0343, tr->span.offset,
                     "array length must be 1..65536");
            return false;
        }
        tr->resolved = intern_array(s, base, tr->array_len);
        return true;
    }
    tr->resolved = base;
    return true;
}

static bool synth(Sema *s, Expr *e, SType *out);

/* True when `e` is the place, or part of the path to the place, that the
   current argument views as shared. */
static bool in_shared_view(const Sema *s, const Expr *e) {
    const Expr *place = s->shared_view_field;
    while (place != NULL && place != e) {
        if (place->kind == EX_GROUP) {
            place = place->u.group.inner;
        } else if (place->kind == EX_FIELD) {
            place = place->u.field.base;
        } else {
            return false;
        }
    }
    return place != NULL;
}

/* Read a place passed as a reference argument. A `&mut` field seen only
   through `&T` may be read through a shared holder, and while its holder has
   other shared borrows. */
static bool synth_view_arg(Sema *s, Expr *arg, const Expr *root, TypeId want,
                           SType *out) {
    const Expr *saved = s->shared_view_field;
    bool ok;
    s->shared_view_field = type_is_ref_mut_id(s, want) ? NULL : root;
    ok = synth(s, arg, out);
    s->shared_view_field = saved;
    return ok;
}
static FunctionDecl *trait_method_lookup(const TraitDecl *td, Ident name);
static bool synth_method_call(Sema *s, Expr *e, SType *out);
static bool check_expr(Sema *s, Expr *e, TypeId want, DiagCode mismatch,
                       size_t mismatch_pos);
static bool check_match_expr(Sema *s, Expr *e, TypeId want, SType *out);
static bool check_block_items(Sema *s, Stmt *block);
static bool sema_has_goto_or_label(const Stmt *st);
static bool sema_prepare_gotos(Sema *s, FunctionDecl *fn);
static bool guarantees_return(const Stmt *st);

static bool consume_value(Sema *s, Expr *e) {
    switch (e->kind) {
    case EX_GROUP:
        return consume_value(s, e->u.group.inner);
    case EX_VAR: {
        TypeId t = e->resolved_type;
        uint32_t slot = e->local_slot;
        if (type_is_copy_id(s, t)) {
            return true;
        }
        if (e->is_global) {
            diag_set(s->diag, E0401, e->span.offset,
                     "cannot move out of a global variable");
            return false;
        }
        if (s->cur_fn != NULL && s->cur_fn->is_drop && slot == 0) {
            diag_set(s->diag, E0349, e->span.offset,
                     "cannot move self in a drop body");
            return false;
        }
        if ((size_t)slot >= s->moved.len) {
            internal_error_fatal("bad local slot in move check");
        }
        if (s->moved.items[slot] != 0) {
            diag_set(s->diag, E0401, e->span.offset, NULL);
            return false;
        }
        if (s->loop_top > 0 &&
            (size_t)slot < s->loop_limits[s->loop_top - 1]) {
            diag_set(s->diag, E0401, e->span.offset,
                     "cannot move outer value inside loop");
            return false;
        }
        if (s->goto_top > 0 &&
            (size_t)slot < s->goto_limits[s->goto_top - 1]) {
            diag_set(s->diag, E0401, e->span.offset,
                     "cannot move outer value across a backward goto");
            return false;
        }
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0402, e->span.offset, NULL);
            return false;
        }
        s->moved.items[slot] = SEMA_MOVED_WHOLE;
        e->moved_out = true;
        return true;
    }
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF) {
            if (!type_is_copy_id(s, e->resolved_type)) {
                diag_set(s->diag, E0407, e->u.unary.op_offset, NULL);
                return false;
            }
        }
        return true;
    case EX_FIELD: {
        Expr *base = e->u.field.base;
        TypeId fty = e->resolved_type;
        TypeId rty;
        uint32_t slot;
        uint32_t fidx;
        uint32_t fbit;
        if (type_is_copy_id(s, fty)) {
            return true;
        }
        while (base != NULL && base->kind == EX_GROUP) {
            base = base->u.group.inner;
        }
        if (base == NULL || base->kind != EX_VAR) {
            diag_set(s->diag, E0407, e->u.field.dot_offset, NULL);
            return false;
        }
        if (!lookup_local(s, base->u.var.name, &rty, &slot)) {
            diag_set(s->diag, E0407, e->u.field.dot_offset, NULL);
            return false;
        }
        if (type_is_ref_id(s, rty)) {
            diag_set(s->diag, E0407, e->u.field.dot_offset, NULL);
            return false;
        }
        if (type_needs_drop(s, rty)) {
            diag_set(s->diag, E0349, e->u.field.field.offset,
                     "cannot move a field out of a type with a destructor");
            return false;
        }
        if ((size_t)slot >= s->moved.len) {
            internal_error_fatal("bad local slot in field move check");
        }
        fidx = e->field_index;
        fbit = (fidx < 16u) ? (1u << fidx) : SEMA_MOVED_WHOLE;
        if ((s->moved.items[slot] & (SEMA_MOVED_WHOLE | fbit)) != 0) {
            diag_set(s->diag, E0401, e->span.offset, NULL);
            return false;
        }
        if (s->loop_top > 0 &&
            (size_t)slot < s->loop_limits[s->loop_top - 1]) {
            diag_set(s->diag, E0401, e->span.offset,
                     "cannot move outer value inside loop");
            return false;
        }
        if (s->goto_top > 0 &&
            (size_t)slot < s->goto_limits[s->goto_top - 1]) {
            diag_set(s->diag, E0401, e->span.offset,
                     "cannot move outer value across a backward goto");
            return false;
        }
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0402, e->span.offset, NULL);
            return false;
        }
        base->local_slot = slot;
        s->moved.items[slot] |= fbit;
        if (type_needs_flag(s, fty)) {
            e->moved_box = true;
        }
        return true;
    }
    default:
        return true;
    }
}

static int try_callback_ref(Sema *s, Expr *e, TypeId want, DiagCode mismatch,
                            size_t mismatch_pos) {
    const TypeDef *ftd;
    FunctionDecl *target;
    TypeKind wk = type_kind(s, want);
    if (wk != TY_FN_PTR) {
        return -1;
    }
    if (e->kind == EX_GROUP) {
        int r = try_callback_ref(s, e->u.group.inner, want, mismatch,
                                 mismatch_pos);
        if (r == 1) {
            set_real(e, want);
            return 1;
        }
        return r;
    }
    if (e->kind != EX_VAR) {
        return -1;
    }
    if (lookup_scope_value(s, e->u.var.name) != NULL ||
        global_lookup(s, e->u.var.name) != NULL ||
        const_lookup(s, e->u.var.name) != NULL) {
        return -1;
    }
    target = function_lookup(s, e->u.var.name);
    if (target == NULL) {
        return -1;
    }
    ftd = type_def(s, want);
    if (target->is_template || target->is_drop || target->is_prototype ||
        target->origin != NULL) {
        diag_set(s->diag, mismatch, e->span.offset,
                 "callback target must be a non-generic function");
        return 0;
    }
    {
        size_t i;
        bool ok = target->nparams == (size_t)ftd->nfn_params &&
                  target->ret_type_id == ftd->base;
        if (ok) {
            for (i = 0; i < target->nparams; i++) {
                if (target->params[i].is_fn_param ||
                    target->params[i].type.resolved != ftd->fn_params[i]) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) {
            diag_set(s->diag, mismatch, e->span.offset,
                     "callback function does not match function pointer type");
            return 0;
        }
    }
    if (s->unchecked_depth == 0u) {
        diag_set(s->diag, E0368, e->span.offset,
                 "taking a function pointer requires an unchecked block");
        return 0;
    }
    e->is_cb_ref = true;
    e->cb_ref_target = target->index;
    e->resolved_type = want;
    (void)mismatch_pos;
    return 1;
}

static bool check_untyped(Sema *s, Expr *e, TypeId want, DiagCode mismatch,
                          size_t mismatch_pos) {
    switch (e->kind) {
    case EX_GROUP:
        if (!check_expr(s, e->u.group.inner, want, mismatch, mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    case EX_CHAIN: {
        size_t i;
        if (!check_expr(s, e->u.chain.first, want, mismatch, mismatch_pos)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!check_expr(s, e->u.chain.rest[i], want, mismatch,
                            mismatch_pos)) {
                return false;
            }
        }
        set_real(e, want);
        return true;
    }
    case EX_UNARY:
        if (e->u.unary.op == UNARY_NEG) {
            if (want != TID_I32 && want != TID_I64) {
                diag_set(s->diag, E0314, e->u.unary.op_offset, NULL);
                return false;
            }
        } else if (e->u.unary.op != UNARY_BITNOT) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        } else if (!type_is_integer_id(s, want)) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        if (!check_expr(s, e->u.unary.operand, want, mismatch, mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    case EX_INT:
        if (!type_is_integer_id(s, want)) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        if (!range_ok(want, false, e->u.int_lit.value)) {
            diag_set(s->diag, E0317, e->span.offset, NULL);
            return false;
        }
        set_const_lit(e, want, false, e->u.int_lit.value);
        return true;
    default:
        return report_mismatch(s, e, mismatch, mismatch_pos);
    }
}

static bool check_untyped_float(Sema *s, Expr *e, TypeId want,
                                DiagCode mismatch, size_t mismatch_pos) {
    switch (e->kind) {
    case EX_GROUP:
        if (!check_expr(s, e->u.group.inner, want, mismatch, mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    case EX_CHAIN: {
        size_t i;
        if (!check_expr(s, e->u.chain.first, want, mismatch, mismatch_pos)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!check_expr(s, e->u.chain.rest[i], want, mismatch,
                            mismatch_pos)) {
                return false;
            }
        }
        set_real(e, want);
        return true;
    }
    case EX_UNARY:
        if (e->u.unary.op != UNARY_NEG) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        if (!check_expr(s, e->u.unary.operand, want, mismatch, mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    default:
        return report_mismatch(s, e, mismatch, mismatch_pos);
    }
}

static bool check_array_literal(Sema *s, Expr *e, TypeId want,
                                DiagCode mismatch, size_t mismatch_pos) {
    const TypeDef *td;
    TypeId elem;
    size_t i;
    TypeKind wk = type_kind(s, want);
    if (wk != TY_ARRAY && wk != TY_SLICE_SHARED && wk != TY_SLICE_MUT) {
        return report_mismatch(s, e, mismatch, mismatch_pos);
    }
    td = type_def(s, want);
    elem = td->base;
    if (wk == TY_ARRAY) {
        if (e->u.array_lit.count != td->array_len) {
            diag_set(s->diag, E0344, e->u.array_lit.lbracket_offset,
                     "array literal length does not match array type");
            return false;
        }
    } else if (e->u.array_lit.count > AEGIR_MAX_ARRAY_LEN) {
        diag_set(s->diag, E0344, e->u.array_lit.lbracket_offset,
                 "slice literal exceeds 65536 elements");
        return false;
    }
    for (i = 0; i < e->u.array_lit.count; i++) {
        if (!check_expr(s, e->u.array_lit.items[i], elem, mismatch,
                        SIZE_MAX)) {
            return false;
        }
        if (type_is_ref_mut_id(s, elem) &&
            !consume_mut_ref_value(s, e->u.array_lit.items[i],
                                   e->u.array_lit.items[i]->span.offset)) {
            return false;
        }
    }
    e->array_type = (uint32_t)want;
    set_real(e, want);
    return true;
}

static bool check_expr(Sema *s, Expr *e, TypeId want, DiagCode mismatch,
                       size_t mismatch_pos) {
    SType st;
    if (e->kind == EX_ARRAY_LIT) {
        return check_array_literal(s, e, want, mismatch, mismatch_pos);
    }
    if (e->kind == EX_GROUP && e->u.group.inner->kind == EX_ARRAY_LIT) {
        if (!check_array_literal(s, e->u.group.inner, want, mismatch,
                                 mismatch_pos)) {
            return false;
        }
        set_real(e, want);
        return true;
    }
    if (e->kind == EX_MATCH) {
        return check_match_expr(s, e, want, &st);
    }
    if (e->kind == EX_GROUP) {
        Expr *inner = unwrap_group_expr(e);
        if (inner != NULL && inner->kind == EX_MATCH) {
            Expr *g = e;
            if (!check_match_expr(s, inner, want, &st)) {
                return false;
            }
            while (g != NULL && g->kind == EX_GROUP) {
                set_real(g, want);
                g = g->u.group.inner;
            }
            return true;
        }
    }
    if (type_kind(s, want) == TY_FN_PTR) {
        int cb = try_callback_ref(s, e, want, mismatch, mismatch_pos);
        if (cb == 0) {
            return false;
        }
        if (cb == 1) {
            return true;
        }
    }
    if (!synth(s, e, &st)) {
        return false;
    }
    if (st.kind == SK_INTLIT) {
        if (type_is_integer_id(s, want)) {
            if (!range_ok(want, st.lit_neg, st.lit_mag)) {
                diag_set(s->diag, E0317, st.lit_pos, NULL);
                return false;
            }
            set_const_lit(e, want, st.lit_neg, st.lit_mag);
            return true;
        }
        return report_mismatch(s, e, mismatch, mismatch_pos);
    }
    if (st.kind == SK_UNTYPED) {
        if (!type_is_integer_id(s, want)) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        return check_untyped(s, e, want, mismatch, mismatch_pos);
    }
    if (st.kind == SK_FLOATLIT) {
        if (type_is_float_id(s, want)) {
            uint64_t bits = 0;
            if (!parse_float_for_type(want, st.flit_text, st.flit_len,
                                      st.flit_neg, &bits)) {
                diag_set(s->diag, E0353, st.lit_pos, NULL);
                return false;
            }
            set_float_const(e, want, bits);
            return true;
        }
        return report_mismatch(s, e, mismatch, mismatch_pos);
    }
    if (st.kind == SK_UNTYPED_FLOAT) {
        if (!type_is_float_id(s, want)) {
            return report_mismatch(s, e, mismatch, mismatch_pos);
        }
        return check_untyped_float(s, e, want, mismatch, mismatch_pos);
    }
    if (st.type == want) {
        set_real(e, st.type);
        return consume_value(s, e);
    }
    if (type_is_fn_id(s, want) || type_is_fn_id(s, st.type)) {
        diag_set(s->diag, E0370,
                 (mismatch_pos != SIZE_MAX) ? mismatch_pos : e->span.offset,
                 "function value type mismatch");
        return false;
    }
    return report_mismatch(s, e, mismatch, mismatch_pos);
}

static bool stype_is_real_int(const Sema *s, const SType *x) {
    return x->kind == SK_REAL && type_is_integer_id(s, x->type);
}

static bool stype_is_intlike(const Sema *s, const SType *x) {
    return stype_is_real_int(s, x) || x->kind == SK_INTLIT ||
           x->kind == SK_UNTYPED;
}

static bool stype_is_real_float(const Sema *s, const SType *x) {
    return x->kind == SK_REAL && type_is_float_id(s, x->type);
}

static bool stype_is_floatlike(const Sema *s, const SType *x) {
    return stype_is_real_float(s, x) || x->kind == SK_FLOATLIT ||
           x->kind == SK_UNTYPED_FLOAT;
}

static bool unify_int_pair(Sema *s, Expr *lexpr, const SType *a, Expr *rexpr,
                           const SType *b, size_t op_off, TypeId *out_ty,
                           bool *out_untyped) {
    if ((a->kind == SK_REAL && !type_is_integer_id(s, a->type)) ||
        (b->kind == SK_REAL && !type_is_integer_id(s, b->type))) {
        diag_set(s->diag, E0314, op_off, NULL);
        return false;
    }
    if (stype_is_real_int(s, a) && stype_is_real_int(s, b)) {
        if (a->type != b->type) {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_int(s, a)) {
        if (!check_expr(s, rexpr, a->type, E0314, op_off)) {
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_int(s, b)) {
        if (!check_expr(s, lexpr, b->type, E0314, op_off)) {
            return false;
        }
        *out_ty = b->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_intlike(s, a) && stype_is_intlike(s, b)) {
        *out_ty = TID_INVALID;
        *out_untyped = true;
        return true;
    }
    diag_set(s->diag, E0314, op_off, NULL);
    return false;
}

static bool unify_float_pair(Sema *s, Expr *lexpr, const SType *a,
                             Expr *rexpr, const SType *b, size_t op_off,
                             TypeId *out_ty, bool *out_untyped) {
    if ((a->kind == SK_REAL && !type_is_float_id(s, a->type)) ||
        (b->kind == SK_REAL && !type_is_float_id(s, b->type))) {
        diag_set(s->diag, E0314, op_off, NULL);
        return false;
    }
    if (stype_is_real_float(s, a) && stype_is_real_float(s, b)) {
        if (a->type != b->type) {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_float(s, a)) {
        if (!check_expr(s, rexpr, a->type, E0314, op_off)) {
            return false;
        }
        *out_ty = a->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_real_float(s, b)) {
        if (!check_expr(s, lexpr, b->type, E0314, op_off)) {
            return false;
        }
        *out_ty = b->type;
        *out_untyped = false;
        return true;
    }
    if (stype_is_floatlike(s, a) && stype_is_floatlike(s, b)) {
        *out_ty = TID_INVALID;
        *out_untyped = true;
        return true;
    }
    diag_set(s->diag, E0314, op_off, NULL);
    return false;
}

static bool synth_arithmetic_chain(Sema *s, Expr *e, SType *out) {
    Expr *first = e->u.chain.first;
    SType a;
    size_t i;
    if (!synth(s, first, &a)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        Expr *rhs = e->u.chain.rest[i];
        size_t op_off = e->u.chain.ops[i].offset;
        BinOp op = e->u.chain.ops[i].op;
        SType b;
        if (!synth(s, rhs, &b)) {
            return false;
        }
        if (a.kind == SK_REAL && type_is_ptr_id(s, a.type)) {
            if (op != BIN_ADD && op != BIN_SUB) {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
            if (!s->unchecked_depth) {
                diag_set(s->diag, E0368, op_off,
                         "pointer arithmetic requires an unchecked block");
                return false;
            }
            if (b.kind == SK_REAL) {
                if (b.type != TID_I64) {
                    diag_set(s->diag, E0314, op_off, NULL);
                    return false;
                }
            } else if (b.kind == SK_INTLIT || b.kind == SK_UNTYPED) {
                if (!check_expr(s, rhs, TID_I64, E0314, op_off)) {
                    return false;
                }
            } else {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
            continue;
        }
        if ((a.kind == SK_REAL && !type_is_numeric_id(s, a.type)) ||
            (b.kind == SK_REAL && !type_is_numeric_id(s, b.type))) {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
        if (stype_is_floatlike(s, &a) || stype_is_floatlike(s, &b)) {
            if (!(stype_is_floatlike(s, &a) && stype_is_floatlike(s, &b))) {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
            if (op != BIN_ADD && op != BIN_SUB && op != BIN_MUL &&
                op != BIN_DIV) {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
            if (stype_is_real_float(s, &a) && stype_is_real_float(s, &b)) {
                if (a.type != b.type) {
                    diag_set(s->diag, E0314, op_off, NULL);
                    return false;
                }
            } else if (stype_is_real_float(s, &a)) {
                if (!check_expr(s, rhs, a.type, E0314, op_off)) {
                    return false;
                }
            } else if (stype_is_real_float(s, &b)) {
                TypeId want = b.type;
                size_t j;
                if (!check_expr(s, first, want, E0314, op_off)) {
                    return false;
                }
                for (j = 0; j < i; j++) {
                    if (!check_expr(s, e->u.chain.rest[j], want, E0314,
                                    op_off)) {
                        return false;
                    }
                }
                a = make_real(want);
            } else {
                a = make_untyped_float();
            }
            continue;
        }
        if (stype_is_real_int(s, &a) && stype_is_real_int(s, &b)) {
            if (a.type != b.type) {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        } else if (stype_is_real_int(s, &a)) {
            if (!check_expr(s, rhs, a.type, E0314, op_off)) {
                return false;
            }
        } else if (stype_is_real_int(s, &b)) {
            TypeId want = b.type;
            if (a.kind == SK_INTLIT) {
                if (!check_expr(s, first, want, E0314, op_off)) {
                    return false;
                }
            } else {
                size_t j;
                if (!check_expr(s, first, want, E0314, op_off)) {
                    return false;
                }
                for (j = 0; j < i; j++) {
                    if (!check_expr(s, e->u.chain.rest[j], want, E0314,
                                    op_off)) {
                        return false;
                    }
                }
            }
            a = make_real(want);
        } else if (stype_is_intlike(s, &a) && stype_is_intlike(s, &b)) {
            a = make_untyped();
        } else {
            diag_set(s->diag, E0314, op_off, NULL);
            return false;
        }
    }
    if (a.kind == SK_REAL) {
        set_real(e, a.type);
        *out = a;
        return true;
    }
    if (a.kind == SK_UNTYPED_FLOAT) {
        *out = make_untyped_float();
        return true;
    }
    *out = make_untyped();
    return true;
}

static bool synth_rel_eq_chain(Sema *s, Expr *e, bool is_equality,
                               SType *out) {
    Expr *first = e->u.chain.first;
    SType left;
    Expr *left_expr = first;
    size_t i;
    if (!synth(s, first, &left)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        Expr *rhs = e->u.chain.rest[i];
        size_t op_off = e->u.chain.ops[i].offset;
        SType b;
        if (!synth(s, rhs, &b)) {
            return false;
        }
        if (is_equality) {
            if (left.kind == SK_REAL && left.type == TID_BOOL &&
                b.kind == SK_REAL && b.type == TID_BOOL) {
                /* bool == bool */
            } else if (left.kind == SK_REAL && left.type == TID_STR &&
                       b.kind == SK_REAL && b.type == TID_STR) {
                /* str == str */
            } else if (stype_is_intlike(s, &left) &&
                       stype_is_intlike(s, &b)) {
                TypeId ty = TID_INVALID;
                bool untyped = false;
                if (!unify_int_pair(s, left_expr, &left, rhs, &b, op_off,
                                    &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected left operand");
                    }
                    if (!check_expr(s, left_expr, TID_I32, E0314, op_off) ||
                        !check_expr(s, rhs, TID_I32, E0314, op_off)) {
                        return false;
                    }
                }
            } else if (stype_is_floatlike(s, &left) &&
                       stype_is_floatlike(s, &b)) {
                TypeId ty = TID_INVALID;
                bool untyped = false;
                if (!unify_float_pair(s, left_expr, &left, rhs, &b, op_off,
                                      &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected left operand");
                    }
                    if (!check_expr(s, left_expr, TID_F64, E0314, op_off) ||
                        !check_expr(s, rhs, TID_F64, E0314, op_off)) {
                        return false;
                    }
                }
            } else {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        } else {
            if (left.kind == SK_REAL && left.type == TID_STR &&
                b.kind == SK_REAL && b.type == TID_STR) {
                /* str < <= > >= str: bytewise lexicographic ordering */
            } else if (stype_is_intlike(s, &left) && stype_is_intlike(s, &b)) {
                TypeId ty = TID_INVALID;
                bool untyped = false;
                if (!unify_int_pair(s, left_expr, &left, rhs, &b, op_off,
                                    &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected left operand");
                    }
                    if (!check_expr(s, left_expr, TID_I32, E0314, op_off) ||
                        !check_expr(s, rhs, TID_I32, E0314, op_off)) {
                        return false;
                    }
                }
            } else if (stype_is_floatlike(s, &left) &&
                       stype_is_floatlike(s, &b)) {
                TypeId ty = TID_INVALID;
                bool untyped = false;
                if (!unify_float_pair(s, left_expr, &left, rhs, &b, op_off,
                                      &ty, &untyped)) {
                    return false;
                }
                if (untyped) {
                    if (left_expr == NULL) {
                        internal_error_fatal("unexpected left operand");
                    }
                    if (!check_expr(s, left_expr, TID_F64, E0314, op_off) ||
                        !check_expr(s, rhs, TID_F64, E0314, op_off)) {
                        return false;
                    }
                }
            } else {
                diag_set(s->diag, E0314, op_off, NULL);
                return false;
            }
        }
        left = make_real(TID_BOOL);
        left_expr = NULL;
    }
    set_real(e, TID_BOOL);
    *out = make_real(TID_BOOL);
    return true;
}

static bool synth_logical_chain(Sema *s, Expr *e, SType *out) {
    Expr *first = e->u.chain.first;
    size_t i;
    size_t first_off = e->u.chain.ops[0].offset;
    if (!check_expr(s, first, TID_BOOL, E0314, first_off)) {
        return false;
    }
    for (i = 0; i < e->u.chain.count; i++) {
        if (!check_expr(s, e->u.chain.rest[i], TID_BOOL, E0314,
                        e->u.chain.ops[i].offset)) {
            return false;
        }
    }
    set_real(e, TID_BOOL);
    *out = make_real(TID_BOOL);
    return true;
}

static bool synth_handle_arg(Sema *s, Expr *arg, TypeKind want,
                             TypeId *out_h, TypeId *out_t) {
    SType st;
    if (!synth(s, arg, &st)) {
        return false;
    }
    if (st.kind != SK_REAL || type_kind(s, st.type) != want ||
        !type_is_handle_kind(type_kind(s, st.type))) {
        diag_set(s->diag, E0306, arg->span.offset,
                 "argument must be a concurrency handle of the expected kind");
        return false;
    }
    *out_h = st.type;
    *out_t = handle_payload_type(s, st.type);
    return true;
}

static bool finish_generic_builtin(Sema *s, Expr *e, BuiltinId bid,
                                   TypeId h, TypeId aux, TypeId ret,
                                   SType *out) {
    (void)s;
    e->call_is_builtin = true;
    e->call_target = (uint32_t)bid;
    e->call_type_id = (uint32_t)h;
    e->call_aux_type_id = (uint32_t)aux;
    set_real(e, ret);
    *out = make_real(ret);
    return true;
}

static int atomic_ordering_code(Sema *s, Expr *arg, unsigned allowed) {
    Expr *root = unwrap_group_expr(arg);
    const uint8_t *d;
    size_t n;
    int code = -1;
    if (root == NULL || root->kind != EX_STR) {
        diag_set(s->diag, E0373, arg->span.offset,
                 "atomic ordering must be a string literal");
        return -1;
    }
    d = root->u.str_lit.data;
    n = root->u.str_lit.len;
    if (n == 7 && d != NULL) {
        if (memcmp(d, "relaxed", 7) == 0) code = 0;
        else if (memcmp(d, "acquire", 7) == 0) code = 1;
        else if (memcmp(d, "release", 7) == 0) code = 2;
        else if (memcmp(d, "acq_rel", 7) == 0) code = 3;
        else if (memcmp(d, "seq_cst", 7) == 0) code = 4;
    }
    if (code < 0) {
        diag_set(s->diag, E0373, arg->span.offset,
                 "unknown atomic memory ordering");
        return -1;
    }
    if ((allowed & (1u << (unsigned)code)) == 0u) {
        diag_set(s->diag, E0373, arg->span.offset,
                 "memory ordering is not allowed for this atomic operation");
        return -1;
    }
    if (!check_expr(s, arg, TID_STR, E0306, SIZE_MAX)) {
        return -1;
    }
    return code;
}

static int synth_handle_builtin(Sema *s, Expr *e, SType *out) {
    BuiltinId bid;
    TypeId h = TID_INVALID;
    TypeId t = TID_INVALID;
    TypeId ret = TID_VOID;
    TypeId aux = 0;
    if (!builtin_lookup(s, e->u.call.callee, &bid)) {
        return -1;
    }
    switch (bid) {
    case BI_RAW_ALLOC:
    case BI_RAW_FREE:
    case BI_PTR_ADDR:
    case BI_PTR_FROM_ADDR:
    case BI_PTR_ATOMIC_LOAD:
    case BI_PTR_ATOMIC_STORE:
    case BI_PTR_ATOMIC_CAS:
    case BI_PTR_ATOMIC_ADD: {
        TypeId ptr_ty = intern_ptr(s, TID_I64, true);
        size_t wantn = 0;
        if (e->u.call.ntype_args > 0) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "function is not generic");
            return 0;
        }
        if (s->unchecked_depth == 0) {
            diag_set(s->diag, E0368, e->u.call.callee.offset,
                     "raw memory operation requires an unchecked block");
            return 0;
        }
        switch (bid) {
        case BI_RAW_ALLOC: wantn = 1; ret = ptr_ty; break;
        case BI_RAW_FREE: wantn = 1; ret = TID_VOID; break;
        case BI_PTR_ADDR: wantn = 1; ret = TID_U64; break;
        case BI_PTR_FROM_ADDR: wantn = 1; ret = ptr_ty; break;
        case BI_PTR_ATOMIC_LOAD: wantn = 1; ret = TID_I64; break;
        case BI_PTR_ATOMIC_STORE: wantn = 2; ret = TID_VOID; break;
        case BI_PTR_ATOMIC_CAS: wantn = 3; ret = TID_I64; break;
        default: wantn = 2; ret = TID_I64; break;
        }
        if (e->u.call.nargs != wantn) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return 0;
        }
        if (bid == BI_RAW_ALLOC) {
            if (!check_expr(s, e->u.call.args[0], TID_I64, E0306, SIZE_MAX)) {
                return 0;
            }
        } else if (bid == BI_PTR_FROM_ADDR) {
            if (!check_expr(s, e->u.call.args[0], TID_U64, E0306, SIZE_MAX)) {
                return 0;
            }
        } else {
            SType at;
            if (!synth(s, e->u.call.args[0], &at)) {
                return 0;
            }
            if (at.kind != SK_REAL || at.type != ptr_ty) {
                diag_set(s->diag, E0306, e->u.call.args[0]->span.offset,
                         "argument must be a *mut i64 raw pointer");
                return 0;
            }
            set_real(e->u.call.args[0], at.type);
            if (wantn == 2 &&
                !check_expr(s, e->u.call.args[1], TID_I64, E0306, SIZE_MAX)) {
                return 0;
            }
            if (wantn == 3 &&
                (!check_expr(s, e->u.call.args[1], TID_I64, E0306, SIZE_MAX) ||
                 !check_expr(s, e->u.call.args[2], TID_I64, E0306, SIZE_MAX))) {
                return 0;
            }
        }
        if (!finish_generic_builtin(s, e, bid, ptr_ty, 0, ret, out)) {
            return 0;
        }
        return 1;
    }
    case BI_CHAN_CREATE:
    case BI_MUTEX_CREATE:
    case BI_ATOMIC_CREATE: {
        TypeKind hk = bid == BI_CHAN_CREATE ? TY_CHAN :
                      bid == BI_MUTEX_CREATE ? TY_MUTEX : TY_ATOMIC;
        if (e->u.call.ntype_args > 1) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "wrong number of type arguments");
            return 0;
        }
        if (e->u.call.ntype_args == 1) {
            if (!resolve_type(s, &e->u.call.type_args[0], false)) {
                return 0;
            }
            t = e->u.call.type_args[0].resolved;
            if (!validate_handle_payload(s, hk, t,
                                         e->u.call.type_args[0].span.offset)) {
                return 0;
            }
            h = intern_handle_type(s, hk, t);
        } else if (bid == BI_CHAN_CREATE) {
            t = TID_I64;
            h = TID_CHAN;
        } else if (bid == BI_ATOMIC_CREATE) {
            t = TID_I64;
            h = TID_ATOMIC;
        } else {
            h = TID_MUTEX;
        }
        {
            size_t wantn = (bid == BI_MUTEX_CREATE && h == TID_MUTEX) ? 0u : 1u;
            if (e->u.call.nargs != wantn) {
                diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
                return 0;
            }
            if (wantn == 1) {
                if (bid == BI_CHAN_CREATE) {
                    if (!check_expr(s, e->u.call.args[0], TID_I32, E0306,
                                    SIZE_MAX)) {
                        return 0;
                    }
                } else if (!check_expr(s, e->u.call.args[0], t, E0306,
                                       SIZE_MAX)) {
                    return 0;
                }
            }
        }
        ret = h;
        if (!finish_generic_builtin(s, e, bid, h, 0, ret, out)) {
            return 0;
        }
        return 1;
    }
    case BI_CHAN_SEND:
    case BI_CHAN_RECV:
    case BI_CHAN_CLOSE:
    case BI_CHAN_TRY_SEND:
    case BI_CHAN_TRY_RECV:
    case BI_CHAN_IS_CLOSED: {
        size_t wantn = (bid == BI_CHAN_CLOSE || bid == BI_CHAN_IS_CLOSED) ? 1u
                       : 2u;
        if (e->u.call.ntype_args > 0) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "function is not generic");
            return 0;
        }
        if (e->u.call.nargs != wantn) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return 0;
        }
        if (!synth_handle_arg(s, e->u.call.args[0], TY_CHAN, &h, &t)) {
            return 0;
        }
        if (bid == BI_CHAN_SEND || bid == BI_CHAN_TRY_SEND) {
            if (!check_expr(s, e->u.call.args[1], t, E0306, SIZE_MAX)) {
                return 0;
            }
        } else if (bid == BI_CHAN_RECV || bid == BI_CHAN_TRY_RECV) {
            TypeId ref_ty = intern_ref(s, t, true);
            if (!check_expr(s, e->u.call.args[1], ref_ty, E0306, SIZE_MAX)) {
                return 0;
            }
        }
        ret = (bid == BI_CHAN_CLOSE) ? TID_VOID : TID_BOOL;
        if (!finish_generic_builtin(s, e, bid, h, 0, ret, out)) {
            return 0;
        }
        return 1;
    }
    case BI_MUTEX_LOCK:
    case BI_MUTEX_UNLOCK: {
        if (e->u.call.ntype_args > 0) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "function is not generic");
            return 0;
        }
        if (e->u.call.nargs != 1) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return 0;
        }
        if (!synth_handle_arg(s, e->u.call.args[0], TY_MUTEX, &h, &t)) {
            return 0;
        }
        ret = TID_VOID;
        if (!finish_generic_builtin(s, e, bid, h, 0, ret, out)) {
            return 0;
        }
        return 1;
    }
    case BI_MUTEX_GET:
    case BI_MUTEX_SWAP: {
        if (e->u.call.ntype_args > 0) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "function is not generic");
            return 0;
        }
        if (e->u.call.nargs != 2) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return 0;
        }
        if (!synth_handle_arg(s, e->u.call.args[0], TY_MUTEX, &h, &t)) {
            return 0;
        }
        if (t == TID_INVALID) {
            diag_set(s->diag, E0306, e->u.call.args[0]->span.offset,
                     "operation requires a payload mutex[T] handle");
            return 0;
        }
        if (bid == BI_MUTEX_GET) {
            TypeId ref_ty;
            if (!type_is_copy_id(s, t)) {
                diag_set(s->diag, E0343, e->u.call.callee.offset,
                         "mutex_get requires a Copy payload type");
                return 0;
            }
            ref_ty = intern_ref(s, t, true);
            if (!check_expr(s, e->u.call.args[1], ref_ty, E0306, SIZE_MAX)) {
                return 0;
            }
            ret = TID_VOID;
        } else {
            if (!check_expr(s, e->u.call.args[1], t, E0306, SIZE_MAX)) {
                return 0;
            }
            ret = t;
        }
        if (!finish_generic_builtin(s, e, bid, h, 0, ret, out)) {
            return 0;
        }
        return 1;
    }
    case BI_ATOMIC_LOAD:
    case BI_ATOMIC_STORE:
    case BI_ATOMIC_ADD:
    case BI_ATOMIC_CAS:
    case BI_ATOMIC_LOAD_ORD:
    case BI_ATOMIC_STORE_ORD:
    case BI_ATOMIC_ADD_ORD:
    case BI_ATOMIC_CAS_ORD:
    case BI_ATOMIC_FENCE_ORD:
    case BI_ATOMIC_WAIT:
    case BI_ATOMIC_WAKE_ONE:
    case BI_ATOMIC_WAKE_ALL: {
        bool ordered = bid == BI_ATOMIC_LOAD_ORD ||
                       bid == BI_ATOMIC_STORE_ORD ||
                       bid == BI_ATOMIC_ADD_ORD ||
                       bid == BI_ATOMIC_CAS_ORD ||
                       bid == BI_ATOMIC_FENCE_ORD;
        size_t wantn;
        if (e->u.call.ntype_args > 0) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "function is not generic");
            return 0;
        }
        if (bid == BI_ATOMIC_FENCE_ORD) {
            if (e->u.call.nargs != 1) {
                diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
                return 0;
            }
            aux = (TypeId)atomic_ordering_code(
                s, e->u.call.args[0],
                (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4));
            if ((int)aux < 0) {
                return 0;
            }
            ret = TID_VOID;
            if (!finish_generic_builtin(s, e, bid, 0, aux, ret, out)) {
                return 0;
            }
            return 1;
        }
        if (bid == BI_ATOMIC_WAIT || bid == BI_ATOMIC_WAKE_ONE ||
            bid == BI_ATOMIC_WAKE_ALL) {
            if (s->unchecked_depth == 0) {
                diag_set(s->diag, E0350, e->u.call.callee.offset,
                         "atomic wait/wake is only allowed inside an unchecked boundary");
                return 0;
            }
        }
        if (bid == BI_ATOMIC_LOAD || bid == BI_ATOMIC_LOAD_ORD ||
            bid == BI_ATOMIC_WAKE_ONE || bid == BI_ATOMIC_WAKE_ALL) {
            wantn = (bid == BI_ATOMIC_LOAD_ORD) ? 2u : 1u;
        } else if (bid == BI_ATOMIC_STORE || bid == BI_ATOMIC_ADD ||
                   bid == BI_ATOMIC_STORE_ORD || bid == BI_ATOMIC_ADD_ORD) {
            wantn = ordered ? 3u : 2u;
        } else if (bid == BI_ATOMIC_WAIT) {
            wantn = 3u;
        } else {
            wantn = ordered ? 4u : 3u;
        }
        if (e->u.call.nargs != wantn) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return 0;
        }
        if (!synth_handle_arg(s, e->u.call.args[0], TY_ATOMIC, &h, &t)) {
            return 0;
        }
        if (bid == BI_ATOMIC_LOAD || bid == BI_ATOMIC_LOAD_ORD ||
            bid == BI_ATOMIC_WAKE_ONE || bid == BI_ATOMIC_WAKE_ALL) {
            ret = (bid == BI_ATOMIC_LOAD || bid == BI_ATOMIC_LOAD_ORD)
                      ? t : TID_VOID;
        } else if (bid == BI_ATOMIC_STORE ||
                   bid == BI_ATOMIC_STORE_ORD) {
            if (!check_expr(s, e->u.call.args[1], t, E0306, SIZE_MAX)) {
                return 0;
            }
            ret = TID_VOID;
        } else if (bid == BI_ATOMIC_ADD || bid == BI_ATOMIC_ADD_ORD) {
            if (t == TID_BOOL) {
                diag_set(s->diag, E0343, e->u.call.callee.offset,
                         "atomic_add requires an integer payload type");
                return 0;
            }
            if (!check_expr(s, e->u.call.args[1], t, E0306, SIZE_MAX)) {
                return 0;
            }
            ret = t;
        } else if (bid == BI_ATOMIC_CAS || bid == BI_ATOMIC_CAS_ORD) {
            if (!check_expr(s, e->u.call.args[1], t, E0306, SIZE_MAX) ||
                !check_expr(s, e->u.call.args[2], t, E0306, SIZE_MAX)) {
                return 0;
            }
            ret = t;
        } else {
            if (!check_expr(s, e->u.call.args[1], t, E0306, SIZE_MAX) ||
                !check_expr(s, e->u.call.args[2], TID_I64, E0306, SIZE_MAX)) {
                return 0;
            }
            ret = TID_BOOL;
        }
        if (ordered) {
            unsigned allowed = 0;
            size_t ord_arg;
            if (bid == BI_ATOMIC_LOAD_ORD ||
                bid == BI_ATOMIC_STORE_ORD) {
                ord_arg = e->u.call.nargs - 1u;
            } else {
                ord_arg = e->u.call.nargs - 1u;
            }
            if (bid == BI_ATOMIC_LOAD_ORD) {
                allowed = (1u << 0) | (1u << 1) | (1u << 4);
            } else if (bid == BI_ATOMIC_STORE_ORD) {
                allowed = (1u << 0) | (1u << 2) | (1u << 4);
            } else {
                allowed = (1u << 0) | (1u << 1) | (1u << 2) |
                          (1u << 3) | (1u << 4);
            }
            {
                int code = atomic_ordering_code(
                    s, e->u.call.args[ord_arg], allowed);
                if (code < 0) {
                    return 0;
                }
                aux = (TypeId)code;
            }
        }
        if (!finish_generic_builtin(s, e, bid, h, aux, ret, out)) {
            return 0;
        }
        return 1;
    }
    default:
        return -1;
    }
}

static bool synth_indirect_call(Sema *s, Expr *e, TypeId fn_ty,
                                bool is_global, uint32_t target_index,
                                SType *out) {
    const TypeDef *td = type_def(s, fn_ty);
    size_t i;
    if (e->u.call.ntype_args != 0) {
        diag_set(s->diag, E0342, e->u.call.callee.offset,
                 "function value is not generic");
        return false;
    }
    if (e->u.call.nargs != td->nfn_params) {
        diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
        return false;
    }
    for (i = 0; i < td->nfn_params; i++) {
        if (!check_expr(s, e->u.call.args[i], td->fn_params[i], E0306,
                        SIZE_MAX)) {
            return false;
        }
    }
    e->call_is_indirect = true;
    e->call_is_builtin = false;
    e->call_indirect_global = is_global;
    e->call_indirect_global_index = is_global ? target_index : 0u;
    e->call_indirect_slot = is_global ? 0u : target_index;
    e->call_type_id = (uint32_t)fn_ty;
    e->call_target = 0;
    set_real(e, td->fn_ret);
    *out = make_real(td->fn_ret);
    return true;
}

/* A slot outlives every borrow the checker can see and may be moved to another
 * thread with its buffer, so it cannot hold references, slices or threads. */
static bool type_is_storable(const Sema *s, TypeId id, MarkSet *seen) {
    const TypeDef *td;
    size_t i;
    if (id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    td = &s->prog->types[id];
    switch (td->kind) {
    case TY_VOID:
    case TY_REF_SHARED:
    case TY_REF_MUT:
    case TY_SLICE_SHARED:
    case TY_SLICE_MUT:
    case TY_THREAD:
        return false;
    case TY_ARRAY:
        return type_is_storable(s, td->base, seen);
    case TY_STRUCT:
        if (seen->marks[id] != 0u) {
            return true;
        }
        marks_set(seen, id, 1u);
        for (i = 0; td->st != NULL && i < td->st->nfields; i++) {
            if (!type_is_storable(s, td->st->fields[i].type.resolved,
                                  seen)) {
                return false;
            }
        }
        return td->st != NULL;
    case TY_ENUM:
        if (seen->marks[id] != 0u) {
            return true;
        }
        marks_set(seen, id, 1u);
        for (i = 0; td->en != NULL && i < td->en->nvariants; i++) {
            size_t pi;
            for (pi = 0; pi < td->en->variants[i].npayload; pi++) {
                if (!type_is_storable(
                        s, td->en->variants[i].payload[pi].resolved, seen)) {
                    return false;
                }
            }
        }
        return td->en != NULL;
    default:
        return true;
    }
}

/* Resolve the element type of a raw slot operation. A type argument spelled
 * `&T` or `&mut T` asks `slot_load` for a reference to the slot; it is
 * reported in `*slot_ref` when the caller allows it. */
static bool resolve_slot_type(Sema *s, Expr *e, bool need_copy,
                              TypeId *slot_ref, TypeId *out) {
    TypeRef *tr = &e->u.call.type_args[0];
    MarkSet *seen;
    TypeId t;
    bool ok;
    if (slot_ref != NULL && tr->is_ref) {
        TypeRef elem = *tr;
        elem.is_ref = false;
        elem.ref_mut = false;
        elem.span = tr->base_span;
        elem.resolved = TID_INVALID;
        if (!resolve_type(s, &elem, false)) {
            return false;
        }
        t = elem.resolved;
        *slot_ref = intern_ref(s, t, tr->ref_mut);
        tr->resolved = *slot_ref;
    } else {
        if (!resolve_type(s, tr, false)) {
            return false;
        }
        t = tr->resolved;
    }
    seen = marks_begin(s);
    ok = type_is_storable(s, t, seen);
    marks_end(s, seen);
    if (!ok) {
        diag_set(s->diag, E0343, e->u.call.callee.offset,
                 "slot type cannot contain a reference, slice, or Thread");
        return false;
    }
    if (need_copy && !type_is_copy_id(s, t)) {
        diag_set(s->diag, E0343, e->u.call.callee.offset,
                 "slot type must be Copy");
        return false;
    }
    *out = t;
    return true;
}

/* `buf_reserve[T](b, n)`, `buf_free[T](b, lo, hi)` and `buf_free[T](b)`. */
static bool synth_typed_buf_call(Sema *s, Expr *e, BuiltinId bid,
                                 SType *out) {
    size_t want = bid == BI_BUF_RESERVE ? 2u
                  : e->u.call.nargs == 1u ? 1u : 3u;
    size_t i;
    TypeId t;
    if (e->u.call.ntype_args != 1) {
        diag_set(s->diag, E0342, e->u.call.callee.offset,
                 "wrong number of type arguments");
        return false;
    }
    if (!resolve_slot_type(s, e, false, NULL, &t)) {
        return false;
    }
    if (e->u.call.nargs != want) {
        diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
        return false;
    }
    for (i = 0; i < want; i++) {
        if (!check_expr(s, e->u.call.args[i], i == 0 ? TID_BUF : TID_I64,
                        E0306, SIZE_MAX)) {
            return false;
        }
    }
    e->call_is_builtin = true;
    e->call_target = (uint32_t)bid;
    e->call_type_id = (uint32_t)t;
    e->call_cb_slot = UINT32_MAX;
    if (bid == BI_BUF_FREE && want == 3u && type_needs_cleanup(s, t)) {
        /* Buffer, low bound, and running index of the destroy loop. */
        e->call_cb_slot = alloc_slot(s, TID_BUF);
        (void)alloc_slot(s, TID_I64);
        (void)alloc_slot(s, TID_I64);
    }
    set_real(e, TID_VOID);
    *out = make_real(TID_VOID);
    return true;
}

static bool synth_call(Sema *s, Expr *e, SType *out) {
    BuiltinId bid = BI_COUNT;
    bool is_builtin;
    FunctionDecl *fn = NULL;
    TypeId ret;
    size_t nparams = 0;
    size_t i;
    if (s->contract_mode) {
        diag_set(s->diag, E0333, e->u.call.callee.offset,
                 "contract expressions are pure and cannot call functions");
        return false;
    }
    {
        ScopeEntry *cb_ent = lookup_scope_value(s, e->u.call.callee);
        if (cb_ent != NULL && cb_ent->cd == NULL &&
            type_is_fn_ptr_id(s, cb_ent->type)) {
            const TypeDef *ftd = type_def(s, cb_ent->type);
            TypeId fret;
            size_t ai;
            size_t borrow_mark;
            if (e->u.call.ntype_args != 0) {
                diag_set(s->diag, E0342, e->u.call.callee.offset,
                         "function pointer call takes no type arguments");
                return false;
            }
            if (e->u.call.nargs != (size_t)ftd->nfn_params) {
                diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
                return false;
            }
            if (s->unchecked_depth == 0u) {
                diag_set(s->diag, E0368, e->u.call.callee.offset,
                         "calling a function pointer requires an unchecked block");
                return false;
            }
            borrow_mark = s->nborrows;
            for (ai = 0; ai < e->u.call.nargs; ai++) {
                Expr *arg = e->u.call.args[ai];
                TypeId want = ftd->fn_params[ai];
                bool handled = false;
                arg->shared_view = 0;
                if (type_is_ref_like_id(s, want) && arg->kind == EX_VAR) {
                    ScopeEntry *ent = lookup_scope_value(s, arg->u.var.name);
                    if (ent != NULL && ent->cd == NULL &&
                        view_arg_matches(s, ent->type, want)) {
                        bool arg_mut = type_is_mutable_view_id(s, want);
                        if (arg_mut ? has_borrow_any(s, ent->slot)
                                    : has_mut_borrow(s, ent->slot)) {
                            diag_set(s->diag, E0402, arg->span.offset, NULL);
                            return false;
                        }
                        arg->local_slot = ent->slot;
                        set_view_arg(arg, ent->type, want);
                        (void)add_borrow(s, ent->slot, arg_mut, false);
                        handled = true;
                    }
                }
                if (!handled && type_is_ref_id(s, want)) {
                    Expr *root = unwrap_group_expr(arg);
                    if (root != NULL &&
                        (root->kind == EX_VAR || root->kind == EX_FIELD ||
                         root->kind == EX_INDEX ||
                         (root->kind == EX_UNARY &&
                          root->u.unary.op == UNARY_DEREF))) {
                        SType arg_st;
                        if (!synth_view_arg(s, arg, root, want, &arg_st)) {
                            return false;
                        }
                        if (arg_st.kind == SK_REAL &&
                            view_arg_matches(s, arg_st.type, want)) {
                            bool want_mut = type_is_ref_mut_id(s, want);
                            uint32_t holder;
                            if (expr_ref_holder_slot(s, root, &holder)) {
                                if (want_mut ? has_borrow_any(s, holder)
                                             : has_mut_borrow(s, holder)) {
                                    diag_set(s->diag, E0402,
                                             arg->span.offset, NULL);
                                    return false;
                                }
                                (void)add_borrow(s, holder, want_mut, false);
                            }
                            set_view_arg(arg, arg_st.type, want);
                            handled = true;
                        }
                    }
                }
                if (handled) {
                    continue;
                }
                if (!check_expr(s, arg, want, E0306, SIZE_MAX)) {
                    return false;
                }
            }
            fret = ftd->base;
            if (!type_is_ref_like_id(s, fret) && !type_contains_ref(s, fret) &&
                s->nborrows > borrow_mark) {
                s->nborrows = borrow_mark;
            }
            e->call_is_indirect = true;
            e->call_cb_type = cb_ent->type;
            e->call_cb_slot = cb_ent->slot;
            set_real(e, fret);
            *out = make_real(fret);
            return true;
        }
        {
            ScopeEntry *ent = lookup_scope_value(s, e->u.call.callee);
            if (ent != NULL && ent->cd == NULL &&
                type_is_fn_id(s, ent->type)) {
                return synth_indirect_call(s, e, ent->type, false, ent->slot,
                                           out);
            }
            if (ent == NULL) {
                GlobalDecl *gd = global_lookup(s, e->u.call.callee);
                if (gd != NULL && type_kind(s, gd->type_id) == TY_FN) {
                    if (!require_visible(s, gd->name_offset, gd->is_pub,
                                         e->u.call.callee.offset)) {
                        return false;
                    }
                    if (gd->ref_borrowed || gd->ref_borrowed_mut) {
                        diag_set(s->diag, E0402, e->u.call.callee.offset,
                                 "global is borrowed by a reference global");
                        return false;
                    }
                    return synth_indirect_call(s, e, gd->type_id, true,
                                               gd->index, out);
                }
        }
        }
    }
    if (ident_eq_cstr(e->u.call.callee, "slice_len", 9)) {
        SType ast;
        if (e->u.call.ntype_args != 0) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "slice_len takes no type arguments");
            return false;
        }
        if (e->u.call.nargs != 1) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return false;
        }
        if (!synth(s, e->u.call.args[0], &ast)) {
            return false;
        }
        if (ast.kind != SK_REAL || !type_is_slice_id(s, ast.type)) {
            diag_set(s->diag, E0306, e->u.call.args[0]->span.offset,
                     "slice_len requires a slice argument");
            return false;
        }
        e->call_is_builtin = true;
        e->call_target = (uint32_t)BI_SLICE_LEN;
        set_real(e, TID_I64);
        *out = make_real(TID_I64);
        return true;
    }
    {
        int gh = synth_handle_builtin(s, e, out);
        if (gh >= 0) {
            return gh != 0;
        }
        if (s->thread_scope_top > 0 &&
            ident_eq_cstr(e->u.call.callee, "detach", 6)) {
            diag_set(s->diag, E0331, e->u.call.callee.offset,
                     "cannot detach a thread inside a scope");
            return false;
        }
    }
    {
        BuiltinId raw;
        if (builtin_lookup(s, e->u.call.callee, &raw) &&
            (raw == BI_BUF_RESERVE || raw == BI_BUF_FREE ||
             raw == BI_SLOT_LOAD || raw == BI_SLOT_STORE ||
             raw == BI_SLOT_GET_OPT || raw == BI_SLOT_TRY_PUSH)) {
            if (s->unchecked_depth == 0u) {
                diag_set(s->diag, E0368, e->u.call.callee.offset,
                         "raw slot operations require an unchecked block");
                return false;
            }
            if ((raw == BI_BUF_RESERVE || raw == BI_BUF_FREE) &&
                e->u.call.ntype_args != 0) {
                return synth_typed_buf_call(s, e, raw, out);
            }
            e->call_type_id = (uint32_t)TID_VOID;
        }
    }
    if (
        (ident_eq_cstr(e->u.call.callee, "slot_load", 9) ||
         ident_eq_cstr(e->u.call.callee, "slot_store", 10))) {
        bool is_load = ident_eq_cstr(e->u.call.callee, "slot_load", 9);
        TypeId t;
        TypeId slot_ref = TID_INVALID;
        if (e->u.call.ntype_args != 1) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "slot_load/slot_store require exactly one type argument");
            return false;
        }
        if (!resolve_slot_type(s, e, false, is_load ? &slot_ref : NULL,
                               &t)) {
            return false;
        }
        nparams = is_load ? 2u : 3u;
        if (e->u.call.nargs != nparams) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return false;
        }
        if (!check_expr(s, e->u.call.args[0], TID_BUF, E0306, SIZE_MAX) ||
            !check_expr(s, e->u.call.args[1], TID_I64, E0306, SIZE_MAX)) {
            return false;
        }
        if (!is_load) {
            if (!check_expr(s, e->u.call.args[2], t, E0306, SIZE_MAX)) {
                return false;
            }
        }
        e->call_is_builtin = true;
        e->call_target = (uint32_t)(is_load ? BI_SLOT_LOAD : BI_SLOT_STORE);
        e->call_type_id = (uint32_t)t;
        ret = !is_load ? TID_VOID : slot_ref != TID_INVALID ? slot_ref : t;
        set_real(e, ret);
        *out = make_real(ret);
        return true;
    }
    if (
        ident_eq_cstr(e->u.call.callee, "slot_get_opt", 12)) {
        TypeId t;
        StructDecl *osd = NULL;
        EnumDecl *oed = NULL;
        bool os_struct = false;
        Ident opt_name;
        TypeId opt_arg;
        TypeId opt_tid = TID_INVALID;
        if (e->u.call.ntype_args != 1) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "slot_get_opt requires exactly one type argument");
            return false;
        }
        if (!resolve_slot_type(s, e, true, NULL, &t)) {
            return false;
        }
        if (e->u.call.nargs != 3u) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return false;
        }
        if (!check_expr(s, e->u.call.args[0], TID_BUF, E0306, SIZE_MAX) ||
            !check_expr(s, e->u.call.args[1], TID_I64, E0306, SIZE_MAX) ||
            !check_expr(s, e->u.call.args[2], TID_I64, E0306, SIZE_MAX)) {
            return false;
        }
        opt_name.data = "Option";
        opt_name.len = 6u;
        opt_name.offset = e->u.call.callee.offset;
        if (!type_decl_lookup(s, opt_name, &osd, &oed, &os_struct) ||
            os_struct || oed == NULL || oed->ntype_params != 1u) {
            diag_set(s->diag, E0343, e->u.call.callee.offset,
                     "slot_get_opt requires prelude Option[T]");
            return false;
        }
        opt_arg = t;
        if (!instantiate_enum(s, oed, &opt_arg, 1u,
                              e->u.call.callee.offset, &opt_tid)) {
            return false;
        }
        e->call_is_builtin = true;
        e->call_target = (uint32_t)BI_SLOT_GET_OPT;
        e->call_type_id = (uint32_t)t;
        e->call_aux_type_id = (uint32_t)opt_tid;
        ret = opt_tid;
        set_real(e, ret);
        *out = make_real(ret);
        return true;
    }
    if (
        ident_eq_cstr(e->u.call.callee, "slot_try_push", 13)) {
        TypeId t;
        if (e->u.call.ntype_args != 1) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "slot_try_push requires exactly one type argument");
            return false;
        }
        if (!resolve_slot_type(s, e, true, NULL, &t)) {
            return false;
        }
        if (e->u.call.nargs != 4u) {
            diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
            return false;
        }
        if (!check_expr(s, e->u.call.args[0], TID_BUF, E0306, SIZE_MAX) ||
            !check_expr(s, e->u.call.args[1], TID_I64, E0306, SIZE_MAX) ||
            !check_expr(s, e->u.call.args[2], TID_I64, E0306, SIZE_MAX) ||
            !check_expr(s, e->u.call.args[3], t, E0306, SIZE_MAX)) {
            return false;
        }
        e->call_is_builtin = true;
        e->call_target = (uint32_t)BI_SLOT_TRY_PUSH;
        e->call_type_id = (uint32_t)t;
        ret = TID_I64;
        set_real(e, ret);
        *out = make_real(ret);
        return true;
    }
    {
        FunctionDecl *tmpl = function_template_lookup(s, e->u.call.callee);
        if (tmpl != NULL) {
            TypeId args[AEGIR_MAX_GENERIC_PARAMS];
            if (!require_visible(s, tmpl->name_offset, tmpl->is_pub,
                                 e->u.call.callee.offset)) {
                return false;
            }
            if (e->u.call.ntype_args != tmpl->ntype_params) {
                diag_set(s->diag, E0342, e->u.call.callee.offset,
                         "wrong number of type arguments");
                return false;
            }
            for (i = 0; i < tmpl->ntype_params; i++) {
                if (!resolve_type_arg_for_param(s, &e->u.call.type_args[i],
                                                &tmpl->type_params[i], true,
                                                &args[i])) {
                    return false;
                }
            }
            if (!check_generic_bounds(s, tmpl->type_params,
                                      tmpl->ntype_params, args,
                                      e->u.call.type_args,
                                      tmpl->ntype_params,
                                      e->u.call.callee.offset)) {
                return false;
            }
            if (!instantiate_function(s, tmpl, args, tmpl->ntype_params,
                                      e->u.call.callee.offset, &fn)) {
                return false;
            }
            is_builtin = false;
        } else if (e->u.call.ntype_args > 0) {
            diag_set(s->diag, E0342, e->u.call.callee.offset,
                     "function is not generic");
            return false;
        } else {
            is_builtin = builtin_lookup(s, e->u.call.callee, &bid);
            if (!is_builtin) {
                fn = function_lookup(s, e->u.call.callee);
                if (fn == NULL) {
                    diag_set(s->diag, E0318, e->u.call.callee.offset, NULL);
                    return false;
                }
                if (!require_visible(s, fn->name_offset, fn->is_pub,
                                     e->u.call.callee.offset)) {
                    return false;
                }
            }
        }
    }
    if (is_builtin) {
        nparams = SEMA_BUILTINS[bid].nparams;
        ret = SEMA_BUILTINS[bid].return_type;
    } else {
        nparams = fn->nparams;
        ret = fn->ret_type_id;
    }
    if (e->u.call.nargs != nparams) {
        diag_set(s->diag, E0305, e->u.call.callee.offset, NULL);
        return false;
    }
    if (!is_builtin && fn != NULL && (fn->is_extern || fn->is_export)) {
        bool needs = ret != TID_VOID && type_needs_ffi_unchecked(s, ret);
        size_t ci;
        for (ci = 0; !needs && ci < fn->nparams; ci++) {
            needs = type_needs_ffi_unchecked(
                s, fn->params[ci].type.resolved);
        }
        if (needs && s->unchecked_depth == 0u) {
            diag_set(s->diag, E0368, e->u.call.callee.offset,
                     "FFI call with pointer, slice, string, or callback types "
                     "requires an unchecked block");
            return false;
        }
    }
    {
        size_t borrow_mark = s->nborrows;
        for (i = 0; i < nparams; i++) {
            Expr *arg = e->u.call.args[i];
            TypeId want;
            bool handled_ref = false;
            arg->shared_view = 0;
            if (is_builtin) {
                const BuiltinParam *bp = &SEMA_BUILTINS[bid].params[i];
                if (bp->is_ref) {
                    want = intern_ref(s, bp->type, bp->is_mut);
                } else {
                    want = bp->type;
                }
            } else {
                want = fn->params[i].type.resolved;
            }
            if (type_is_ref_like_id(s, want) && arg->kind == EX_VAR) {
                uint32_t slot;
                ScopeEntry *ent = lookup_scope_value(s, arg->u.var.name);
                if (ent != NULL && ent->cd == NULL &&
                    view_arg_matches(s, ent->type, want)) {
                    bool arg_mut;
                    slot = ent->slot;
                    arg_mut = type_is_mutable_view_id(s, want);
                    if (arg_mut ? has_borrow_any(s, slot)
                                : has_mut_borrow(s, slot)) {
                        diag_set(s->diag, E0402, arg->span.offset, NULL);
                        return false;
                    }
                    arg->local_slot = slot;
                    set_view_arg(arg, ent->type, want);
                    (void)add_borrow(s, slot, arg_mut, false);
                    handled_ref = true;
                }
            }
            if (!handled_ref && type_is_ref_id(s, want)) {
                Expr *root = unwrap_group_expr(arg);
                if (root != NULL &&
                    (root->kind == EX_VAR || root->kind == EX_FIELD ||
                     root->kind == EX_INDEX ||
                     (root->kind == EX_UNARY &&
                      root->u.unary.op == UNARY_DEREF))) {
                    SType arg_st;
                    if (!synth_view_arg(s, arg, root, want, &arg_st)) {
                        return false;
                    }
                    if (arg_st.kind == SK_REAL &&
                        view_arg_matches(s, arg_st.type, want)) {
                        bool want_mut = type_is_ref_mut_id(s, want);
                        uint32_t holder;
                        if (expr_ref_holder_slot(s, root, &holder)) {
                            if (want_mut ? has_borrow_any(s, holder)
                                         : has_mut_borrow(s, holder)) {
                                diag_set(s->diag, E0402,
                                         arg->span.offset, NULL);
                                return false;
                            }
                            (void)add_borrow(s, holder, want_mut, false);
                        }
                        set_view_arg(arg, arg_st.type, want);
                        handled_ref = true;
                    } else {
                        diag_set(s->diag, E0306, arg->span.offset, NULL);
                        return false;
                    }
                }
            }
            if (handled_ref) {
                continue;
            }
            if (!check_expr(s, arg, want, E0306, SIZE_MAX)) {
                return false;
            }
        }
        if (!type_is_ref_like_id(s, ret) && !type_contains_ref(s, ret) &&
            s->nborrows > borrow_mark) {
            s->nborrows = borrow_mark;
        }
    }
    e->call_is_builtin = is_builtin;
    e->call_target = is_builtin ? (uint32_t)bid : fn->index;
    set_real(e, ret);
    *out = make_real(ret);
    return true;
}

static FunctionDecl *impl_method_for_trait_method(ImplDecl *impl,
                                                   FunctionDecl *tm) {
    size_t i;
    for (i = 0; i < impl->nmethods; i++) {
        if (impl->methods[i]->trait_method == tm) {
            return impl->methods[i];
        }
    }
    return NULL;
}

/* True when a trait method takes its receiver as `&Self`. */
static bool method_takes_self_ref(const FunctionDecl *tm) {
    return tm->nparams > 0 && tm->params[0].type.is_ref &&
           tm->params[0].type.is_named &&
           ident_eq_cstr(tm->params[0].type.name, "Self", 4);
}

static FunctionDecl *impl_method_lookup_name(ImplDecl *impl, Ident name) {
    size_t i;
    for (i = 0; i < impl->nmethods; i++) {
        FunctionDecl *m = impl->methods[i];
        Ident nm = m->orig_name.data != NULL ? m->orig_name : m->name;
        if (ident_eq(nm, name)) {
            return m;
        }
    }
    return NULL;
}

static bool synth_method_call(Sema *s, Expr *e, SType *out) {
    ImplIter it;
    ImplDecl *impl;
    SType recv_st;
    TypeId recv_ty;
    ImplDecl *sel_impl = NULL;
    FunctionDecl *sel_tm = NULL;
    FunctionDecl *sel_im = NULL;
    TypeId sel_bind[AEGIR_MAX_GENERIC_PARAMS];
    size_t nmatch = 0;
    size_t nstructural = 0;
    size_t inherent_structural = 0;
    TypeId method_args[AEGIR_MAX_GENERIC_PARAMS];
    FunctionDecl *fn = NULL;
    size_t i;
    size_t nparams;
    size_t borrow_mark = s->nborrows;
    TypeId self_ty;
    if (s->contract_mode) {
        diag_set(s->diag, E0333, e->u.method_call.method_offset,
                 "contract expressions are pure and cannot call methods");
        return false;
    }
    if (!synth(s, e->u.method_call.receiver, &recv_st)) {
        return false;
    }
    if (recv_st.kind != SK_REAL) {
        diag_set(s->diag, E0365, e->u.method_call.method_offset,
                 "method receiver must have a concrete type");
        return false;
    }
    recv_ty = recv_st.type;
    self_ty = recv_ty;
    /* Inherent methods take precedence over trait methods. */
    impl_iter_method(s, &it, true, e->u.method_call.method, recv_ty);
    while ((impl = impl_iter_next(&it)) != NULL) {
        FunctionDecl *im;
        TypeId bindings[AEGIR_MAX_GENERIC_PARAMS];
        TraitSolve ts;
        if (!impl->is_inherent) {
            continue;
        }
        if (!decl_visible_from(s, impl->kw_offset, impl->is_pub)) {
            continue;
        }
        im = impl_method_lookup_name(impl, e->u.method_call.method);
        if (im == NULL) {
            continue;
        }
        if (!match_impl_target_concrete(s, impl, recv_ty, bindings)) {
            continue;
        }
        inherent_structural++;
        memset(&ts, 0, sizeof(ts));
        if (!impl_bounds_hold(s, impl, bindings,
                              e->u.method_call.method_offset, &ts, false)) {
            continue;
        }
        nmatch++;
        if (nmatch == 1) {
            size_t bi;
            sel_impl = impl;
            sel_tm = im;
            sel_im = im;
            for (bi = 0; bi < impl->ntype_params; bi++) {
                sel_bind[bi] = bindings[bi];
            }
        }
    }
    if (nmatch > 1) {
        diag_set(s->diag, E0423, e->u.method_call.method_offset,
                 "ambiguous inherent method dispatch");
        return false;
    }
    if (nmatch == 0) {
        impl_iter_method(s, &it, false, e->u.method_call.method, recv_ty);
        while ((impl = impl_iter_next(&it)) != NULL) {
            FunctionDecl *tm;
            FunctionDecl *im;
            TypeId bindings[AEGIR_MAX_GENERIC_PARAMS];
            TypeId target = recv_ty;
            TraitSolve ts;
            if (impl->is_inherent || impl->trait == NULL) {
                continue;
            }
            if (!decl_visible_from(s, impl->kw_offset, impl->is_pub)) {
                continue;
            }
            tm = trait_method_lookup(impl->trait, e->u.method_call.method);
            if (tm == NULL) {
                continue;
            }
            if (method_takes_self_ref(tm)) {
                if (type_kind(s, recv_ty) != TY_REF_SHARED) {
                    continue;
                }
                target = type_def(s, recv_ty)->base;
            }
            if (!match_impl_target_concrete(s, impl, target, bindings)) {
                continue;
            }
            nstructural++;
            memset(&ts, 0, sizeof(ts));
            if (!impl_bounds_hold(s, impl, bindings,
                                  e->u.method_call.method_offset, &ts,
                                  false)) {
                continue;
            }
            im = impl_method_for_trait_method(impl, tm);
            if (im == NULL) {
                internal_error_fatal("impl method missing after validation");
            }
            nmatch++;
            if (nmatch == 1) {
                size_t bi;
                sel_impl = impl;
                self_ty = target;
                sel_tm = tm;
                sel_im = im;
                for (bi = 0; bi < impl->ntype_params; bi++) {
                    sel_bind[bi] = bindings[bi];
                }
            }
        }
    }
    if (nmatch == 0) {
        if (nstructural > 0 || inherent_structural > 0) {
            diag_set(s->diag, E0363, e->u.method_call.method_offset,
                     "receiver does not satisfy trait bounds");
        } else {
            diag_set(s->diag, E0365, e->u.method_call.method_offset,
                     "no trait impl or inherent impl provides this method");
        }
        return false;
    }
    if (nmatch > 1) {
        diag_set(s->diag, E0364, e->u.method_call.method_offset,
                 "ambiguous trait method dispatch");
        return false;
    }
    if (e->u.method_call.ntype_args != sel_tm->ntype_params) {
        diag_set(s->diag, E0342, e->u.method_call.method_offset,
                 "wrong number of method type arguments");
        return false;
    }
    for (i = 0; i < e->u.method_call.ntype_args; i++) {
        if (!resolve_type(s, &e->u.method_call.type_args[i], false)) {
            return false;
        }
        method_args[i] = e->u.method_call.type_args[i].resolved;
    }
    {
        TraitDecl *sel_td = sel_impl->is_inherent ? NULL : sel_impl->trait;
        TypeId trait_ids[AEGIR_MAX_GENERIC_PARAMS];
        size_t ntrait_ids = 0;
        bool pushed_impl = false;
        bool pushed_trait = false;
        bool bounds_ok;
        if (sel_impl->ntype_params > 0) {
            sema_push_bind(s, sel_impl->type_params, sel_bind,
                           sel_impl->ntype_params);
            pushed_impl = true;
        }
        if (sel_td != NULL && sel_td->ntype_params > 0) {
            size_t ti;
            for (ti = 0; ti < sel_td->ntype_params; ti++) {
                if (!resolve_type_arg_for_param(
                        s, &sel_impl->trait_args[ti],
                        &sel_td->type_params[ti], false, &trait_ids[ti])) {
                    if (pushed_impl) {
                        sema_pop_bind(s);
                    }
                    return false;
                }
            }
            ntrait_ids = sel_td->ntype_params;
            sema_push_bind(s, sel_td->type_params, trait_ids, ntrait_ids);
            pushed_trait = true;
        }
        bounds_ok = check_generic_bounds(
            s, sel_tm->type_params, sel_tm->ntype_params, method_args,
            e->u.method_call.type_args, e->u.method_call.ntype_args,
            e->u.method_call.method_offset);
        if (pushed_trait) {
            sema_pop_bind(s);
        }
        if (pushed_impl) {
            sema_pop_bind(s);
        }
        if (!bounds_ok) {
            return false;
        }
    }
    if (!instantiate_impl_method(s, sel_impl, sel_im, self_ty, sel_bind,
                                 method_args, e->u.method_call.ntype_args,
                                 e->u.method_call.method_offset, &fn)) {
        return false;
    }
    if (fn->nparams == 0) {
        internal_error_fatal("impl method has no receiver parameter");
    }
    if (fn->params[0].type.resolved != recv_ty) {
        diag_set(s->diag, E0365, e->u.method_call.method_offset,
                 "method receiver type mismatch");
        return false;
    }
    nparams = fn->nparams;
    if (e->u.method_call.nargs + 1u != nparams) {
        diag_set(s->diag, E0305, e->u.method_call.method_offset, NULL);
        return false;
    }
    if (!consume_value(s, e->u.method_call.receiver)) {
        return false;
    }
    {
        for (i = 1; i < nparams; i++) {
            Expr *arg = e->u.method_call.args[i - 1u];
            TypeId want = fn->params[i].type.resolved;
            bool handled_ref = false;
            arg->shared_view = 0;
            if (type_is_ref_like_id(s, want) && arg->kind == EX_VAR) {
                uint32_t slot;
                ScopeEntry *ent = lookup_scope_value(s, arg->u.var.name);
                if (ent != NULL && ent->cd == NULL &&
                    view_arg_matches(s, ent->type, want)) {
                    bool arg_mut;
                    slot = ent->slot;
                    arg_mut = type_is_mutable_view_id(s, want);
                    if (arg_mut ? has_borrow_any(s, slot)
                                : has_mut_borrow(s, slot)) {
                        diag_set(s->diag, E0402, arg->span.offset, NULL);
                        return false;
                    }
                    arg->local_slot = slot;
                    set_view_arg(arg, ent->type, want);
                    (void)add_borrow(s, slot, arg_mut, false);
                    handled_ref = true;
                }
            }
            if (!handled_ref && type_is_ref_id(s, want)) {
                Expr *root = unwrap_group_expr(arg);
                if (root != NULL &&
                    (root->kind == EX_VAR || root->kind == EX_FIELD ||
                     root->kind == EX_INDEX ||
                     (root->kind == EX_UNARY &&
                      root->u.unary.op == UNARY_DEREF))) {
                    SType arg_st;
                    if (!synth_view_arg(s, arg, root, want, &arg_st)) {
                        return false;
                    }
                    if (arg_st.kind == SK_REAL &&
                        view_arg_matches(s, arg_st.type, want)) {
                        bool want_mut = type_is_ref_mut_id(s, want);
                        uint32_t holder;
                        if (expr_ref_holder_slot(s, root, &holder)) {
                            if (want_mut ? has_borrow_any(s, holder)
                                         : has_mut_borrow(s, holder)) {
                                diag_set(s->diag, E0402,
                                         arg->span.offset, NULL);
                                return false;
                            }
                            (void)add_borrow(s, holder, want_mut, false);
                        }
                        set_view_arg(arg, arg_st.type, want);
                        handled_ref = true;
                    } else {
                        diag_set(s->diag, E0306, arg->span.offset, NULL);
                        return false;
                    }
                }
            }
            if (handled_ref) {
                continue;
            }
            if (!check_expr(s, arg, want, E0306, SIZE_MAX)) {
                return false;
            }
        }
        if (!type_is_ref_like_id(s, fn->ret_type_id) &&
            !type_contains_ref(s, fn->ret_type_id) &&
            s->nborrows > borrow_mark) {
            s->nborrows = borrow_mark;
        }
    }
    e->call_is_builtin = false;
    e->call_target = fn->index;
    set_real(e, fn->ret_type_id);
    *out = make_real(fn->ret_type_id);
    return true;
}

static bool synth_field(Sema *s, Expr *e, SType *out) {
    SType base_st;
    TypeId bty;
    TypeId struct_id;
    const StructDecl *sd;
    Expr *base_var = unwrap_group_expr(e->u.field.base);
    bool handled_local_struct = false;
    uint32_t local_struct_slot = 0;
    size_t i;
    if (base_var != NULL && base_var->kind == EX_VAR) {
        ScopeEntry *ent = lookup_scope_value(s, base_var->u.var.name);
        if (ent != NULL && ent->cd == NULL &&
            !type_is_ref_id(s, ent->type) &&
            type_kind(s, ent->type) == TY_STRUCT) {
            Expr *g;
            if (s->const_mode) {
                diag_set(s->diag, const_error_code(s),
                         base_var->u.var.name.offset,
                         "local variable is not a compile-time constant");
                return false;
            }
            if (!sema_defer_check_ref(s, ent->slot, ent->type,
                                      base_var->u.var.name.offset)) {
                return false;
            }
            if ((size_t)ent->slot >= s->moved.len) {
                internal_error_fatal("bad local slot");
            }
            if ((s->moved.items[ent->slot] & SEMA_MOVED_WHOLE) != 0) {
                diag_set(s->diag, E0401, base_var->span.offset, NULL);
                return false;
            }
            if (has_mut_borrow(s, ent->slot)) {
                diag_set(s->diag, E0402, base_var->u.var.name.offset, NULL);
                return false;
            }
            base_var->local_slot = ent->slot;
            for (g = e->u.field.base; g != NULL && g->kind == EX_GROUP;
                 g = g->u.group.inner) {
                set_real(g, ent->type);
            }
            set_real(base_var, ent->type);
            bty = ent->type;
            struct_id = ent->type;
            local_struct_slot = ent->slot;
            handled_local_struct = true;
        }
    }
    if (!handled_local_struct) {
        if (!synth(s, e->u.field.base, &base_st)) {
            return false;
        }
        if (base_st.kind != SK_REAL) {
            return report_mismatch(s, e, E0322, e->u.field.field.offset);
        }
        bty = base_st.type;
        if (type_is_ref_id(s, bty)) {
            TypeId inner = type_def(s, bty)->base;
            if (type_kind(s, inner) != TY_STRUCT) {
                diag_set(s->diag, E0322, e->u.field.field.offset, NULL);
                return false;
            }
            struct_id = inner;
        } else if (type_kind(s, bty) == TY_STRUCT) {
            struct_id = bty;
        } else {
            diag_set(s->diag, E0322, e->u.field.field.offset, NULL);
            return false;
        }
    }
    sd = struct_of_type(s, struct_id);
    if (sd == NULL) {
        internal_error_fatal("missing struct declaration for field access");
    }
    for (i = 0; i < sd->nfields; i++) {
        if (ident_eq(sd->fields[i].name, e->u.field.field)) {
            TypeId fty = sd->fields[i].type.resolved;
            if (!require_field_access(s, sd, i, false,
                                      e->u.field.field.offset)) {
                return false;
            }
            if (handled_local_struct) {
                uint32_t fbit =
                    (i < 16u) ? (1u << (uint32_t)i) : SEMA_MOVED_WHOLE;
                if ((s->moved.items[local_struct_slot] & fbit) != 0) {
                    diag_set(s->diag, E0401, e->span.offset, NULL);
                    return false;
                }
            }
            if (type_is_ref_id(s, bty) &&
                !type_is_ref_mut_id(s, bty) &&
                type_contains_mut_ref(s, fty) &&
                !(in_shared_view(s, e) && type_is_ref_mut_id(s, fty))) {
                diag_set(s->diag, E0404,
                         e->u.field.field.offset, NULL);
                return false;
            }
            if (type_contains_mut_ref(s, fty)) {
                uint32_t holder;
                if (expr_ref_holder_slot(s, e->u.field.base, &holder) &&
                    (in_shared_view(s, e) ? has_mut_borrow(s, holder)
                                               : has_borrow_any(s, holder))) {
                    diag_set(s->diag, E0402,
                             e->u.field.field.offset, NULL);
                    return false;
                }
            }
            e->field_index = (uint32_t)i;
            set_real(e, fty);
            *out = make_real(fty);
            return true;
        }
    }
    diag_set(s->diag, E0320, e->u.field.field.offset, NULL);
    return false;
}

/* Resolve the field path `p` of `&p` / `&mut p` without moving anything out of
 * it. Reports the borrow-checked root variable in `*root`. */
static bool resolve_borrow_path(Sema *s, Expr *p, bool is_mut, size_t amp,
                                TypeId *out_ty, uint32_t *root) {
    const StructDecl *sd;
    TypeId bty;
    TypeId sty;
    size_t i;
    if (p->kind == EX_GROUP) {
        if (!resolve_borrow_path(s, p->u.group.inner, is_mut, amp, out_ty,
                                 root)) {
            return false;
        }
        set_real(p, *out_ty);
        return true;
    }
    if (p->kind == EX_VAR) {
        ScopeEntry *ent = lookup_scope_value(s, p->u.var.name);
        if (ent == NULL) {
            if (const_lookup(s, p->u.var.name) != NULL ||
                global_lookup(s, p->u.var.name) != NULL) {
                diag_set(s->diag, E0405, amp,
                         "cannot borrow a field of a global variable");
            } else if (function_name_any(s, p->u.var.name)) {
                diag_set(s->diag, E0316, p->u.var.name.offset, NULL);
            } else {
                diag_set(s->diag, E0301, p->u.var.name.offset, NULL);
            }
            return false;
        }
        if (ent->cd != NULL) {
            diag_set(s->diag, E0405, amp, "cannot borrow a constant");
            return false;
        }
        if (!sema_defer_check_ref(s, ent->slot, ent->type,
                                  p->u.var.name.offset)) {
            return false;
        }
        if ((s->moved.items[ent->slot] & SEMA_MOVED_WHOLE) != 0) {
            diag_set(s->diag, E0401, p->u.var.name.offset, NULL);
            return false;
        }
        p->local_slot = ent->slot;
        set_real(p, ent->type);
        *out_ty = ent->type;
        *root = ent->slot;
        return true;
    }
    if (p->kind == EX_CALL || p->kind == EX_METHOD_CALL) {
        /* A returned reference; the call has borrowed what it needs. */
        SType st;
        if (!synth(s, p, &st)) {
            return false;
        }
        if (st.kind == SK_REAL && type_is_ref_id(s, st.type)) {
            *out_ty = st.type;
            *root = UINT32_MAX;
            return true;
        }
    }
    if (p->kind != EX_FIELD) {
        diag_set(s->diag, E0405, amp,
                 "a borrow must name a variable or a field path of one");
        return false;
    }
    if (!resolve_borrow_path(s, p->u.field.base, is_mut, amp, &bty, root)) {
        return false;
    }
    sty = bty;
    if (type_is_ref_id(s, bty)) {
        if (is_mut && !type_is_ref_mut_id(s, bty)) {
            diag_set(s->diag, E0404, amp,
                     "cannot borrow mutably through a shared reference");
            return false;
        }
        sty = type_def(s, bty)->base;
    }
    /* Lowering narrows a reference to the enclosing struct step by step. */
    (void)intern_ref(s, sty, is_mut);
    if (type_kind(s, sty) != TY_STRUCT) {
        diag_set(s->diag, E0322, p->u.field.field.offset, NULL);
        return false;
    }
    sd = struct_of_type(s, sty);
    if (sd == NULL) {
        internal_error_fatal("missing struct declaration for field borrow");
    }
    for (i = 0; i < sd->nfields; i++) {
        if (ident_eq(sd->fields[i].name, p->u.field.field)) {
            const Expr *base = unwrap_group_expr(p->u.field.base);
            TypeId fty = sd->fields[i].type.resolved;
            if (!require_field_access(s, sd, i, is_mut,
                                      p->u.field.field.offset)) {
                return false;
            }
            if (base->kind == EX_VAR && !type_is_ref_id(s, bty)) {
                uint32_t fbit =
                    (i < 16u) ? (1u << (uint32_t)i) : SEMA_MOVED_WHOLE;
                if ((s->moved.items[base->local_slot] & fbit) != 0) {
                    diag_set(s->diag, E0401, p->span.offset, NULL);
                    return false;
                }
            }
            p->field_index = (uint32_t)i;
            set_real(p, fty);
            *out_ty = fty;
            return true;
        }
    }
    diag_set(s->diag, E0320, p->u.field.field.offset, NULL);
    return false;
}

static bool synth_field_borrow(Sema *s, Expr *e, SType *out) {
    Expr *op = e->u.borrow.operand;
    bool is_mut = e->u.borrow.is_mut;
    TypeId ty = TID_INVALID;
    TypeId result_ty;
    uint32_t root = UINT32_MAX;
    if (!resolve_borrow_path(s, op, is_mut, e->u.borrow.amp_offset, &ty,
                             &root)) {
        return false;
    }
    if (type_is_ref_like_id(s, ty) || type_kind(s, ty) == TY_ARRAY) {
        diag_set(s->diag, E0405, e->u.borrow.amp_offset,
                 "cannot borrow a reference, slice, or array field");
        return false;
    }
    if (root != UINT32_MAX) {
        if (is_mut ? has_borrow_any(s, root) : has_mut_borrow(s, root)) {
            diag_set(s->diag, E0402, e->u.borrow.amp_offset, NULL);
            return false;
        }
        (void)add_borrow(s, root, is_mut, false);
    }
    result_ty = intern_ref(s, ty, is_mut);
    set_real(e, result_ty);
    *out = make_real(result_ty);
    return true;
}

static bool synth_borrow(Sema *s, Expr *e, SType *out) {
    Expr *op = e->u.borrow.operand;
    Expr *base_var = op;
    bool ranged = false;
    TypeId ty;
    uint32_t slot;
    TypeId result_ty;
    if (op != NULL && op->kind == EX_SLICE) {
        ranged = true;
        base_var = op->u.slice.base;
    }
    if (op != NULL && op->kind == EX_FIELD) {
        return synth_field_borrow(s, e, out);
    }
    if (op == NULL || base_var == NULL || base_var->kind != EX_VAR) {
        diag_set(s->diag, E0405, e->u.borrow.amp_offset, NULL);
        return false;
    }
    {
        ScopeEntry *ent = lookup_scope_value(s, base_var->u.var.name);
        if (ent == NULL || ent->cd != NULL) {
            if ((ent != NULL && ent->cd != NULL) ||
                const_lookup(s, base_var->u.var.name) != NULL) {
                diag_set(s->diag, E0405, e->u.borrow.amp_offset,
                         "cannot borrow a constant");
                return false;
            }
            {
                GlobalDecl *gd = global_lookup(s, base_var->u.var.name);
                if (gd != NULL) {
                    TypeId gty = gd->type_id;
                    if (ranged) {
                        diag_set(s->diag, E0405, e->u.borrow.amp_offset,
                                 "slice range borrow requires a fixed array local");
                        return false;
                    }
                    if (s->in_global_init &&
                        s->allow_global_borrow_init != UINT32_MAX &&
                        gd->index == s->allow_global_borrow_init) {
                        if (type_is_ref_id(s, gty) ||
                            type_is_slice_id(s, gty)) {
                            diag_set(s->diag, E0405,
                                     e->u.borrow.amp_offset,
                                     "cannot borrow a reference global");
                            return false;
                        }
                        op->is_global = true;
                        op->global_index = gd->index;
                        op->local_slot = UINT32_MAX;
                        set_real(op, gty);
                        ty = gty;
                        result_ty = (type_kind(s, ty) == TY_ARRAY)
                                        ? intern_slice(s, type_def(s, ty)->base,
                                                       e->u.borrow.is_mut)
                                        : intern_ref(s, ty, e->u.borrow.is_mut);
                        set_real(e, result_ty);
                        *out = make_real(result_ty);
                        return true;
                    }
                    if (type_is_ref_id(s, gty) || type_is_slice_id(s, gty)) {
                        diag_set(s->diag, E0405, e->u.borrow.amp_offset,
                                 "cannot borrow a reference global");
                        return false;
                    }
                    if (s->has_spawn) {
                        diag_set(s->diag, E0405, e->u.borrow.amp_offset,
                                 "cannot borrow a global in a program that spawns threads");
                        return false;
                    }
                    if (gd->ref_borrowed || gd->ref_borrowed_mut) {
                        diag_set(s->diag, E0402, e->u.borrow.amp_offset,
                                 "global is borrowed by a reference global");
                        return false;
                    }
                    slot = global_borrow_slot(gd->index);
                    if (e->u.borrow.is_mut) {
                        if (has_borrow_any(s, slot)) {
                            diag_set(s->diag, E0402,
                                     e->u.borrow.amp_offset, NULL);
                            return false;
                        }
                    } else if (has_mut_borrow(s, slot)) {
                        diag_set(s->diag, E0402, e->u.borrow.amp_offset,
                                 NULL);
                        return false;
                    }
                    (void)add_borrow(s, slot, e->u.borrow.is_mut, false);
                    op->is_global = true;
                    op->global_index = gd->index;
                    op->local_slot = UINT32_MAX;
                    set_real(op, gty);
                    result_ty = (type_kind(s, gty) == TY_ARRAY)
                                    ? intern_slice(s, type_def(s, gty)->base,
                                                   e->u.borrow.is_mut)
                                    : intern_ref(s, gty, e->u.borrow.is_mut);
                    set_real(e, result_ty);
                    *out = make_real(result_ty);
                    return true;
                }
            }
            if (function_name_any(s, base_var->u.var.name)) {
                diag_set(s->diag, E0316, base_var->u.var.name.offset, NULL);
            } else {
                diag_set(s->diag, E0301, base_var->u.var.name.offset, NULL);
            }
            return false;
        }
        ty = ent->type;
        slot = ent->slot;
        if (!sema_defer_check_ref(s, slot, ty,
                                  base_var->u.var.name.offset)) {
            return false;
        }
    }
    base_var->local_slot = slot;
    set_real(base_var, ty);
    if (type_is_ref_like_id(s, ty)) {
        diag_set(s->diag, E0405, e->u.borrow.amp_offset, NULL);
        return false;
    }
    if (s->moved.items[slot]) {
        diag_set(s->diag, E0401, base_var->u.var.name.offset, NULL);
        return false;
    }
    if (e->u.borrow.is_mut) {
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0402, e->u.borrow.amp_offset, NULL);
            return false;
        }
    } else if (has_mut_borrow(s, slot)) {
        diag_set(s->diag, E0402, e->u.borrow.amp_offset, NULL);
        return false;
    }
    (void)add_borrow(s, slot, e->u.borrow.is_mut, false);
    if (type_kind(s, ty) == TY_ARRAY) {
        TypeId elem = type_def(s, ty)->base;
        if (!typekind_is_copy_scalar(type_kind(s, elem))) {
            diag_set(s->diag, E0343, base_var->span.offset,
                     "array element type must be a Copy scalar or str");
            return false;
        }
        result_ty = intern_slice(s, elem, e->u.borrow.is_mut);
        if (ranged) {
            if (!check_expr(s, op->u.slice.lo, TID_I64, E0344, SIZE_MAX) ||
                !check_expr(s, op->u.slice.hi, TID_I64, E0344, SIZE_MAX)) {
                return false;
            }
            op->slice_from_array = true;
            op->array_type = (uint32_t)ty;
            op->local_slot = slot;
            set_real(op, result_ty);
        }
    } else {
        if (ranged) {
            diag_set(s->diag, E0405, e->u.borrow.amp_offset,
                     "slice range borrow requires a fixed array local");
            return false;
        }
        result_ty = intern_ref(s, ty, e->u.borrow.is_mut);
    }
    set_real(e, result_ty);
    *out = make_real(result_ty);
    return true;
}

static bool synth_slice(Sema *s, Expr *e, SType *out) {
    Expr *base = e->u.slice.base;
    SType bst;
    TypeKind bk;
    if (!synth(s, base, &bst)) {
        return false;
    }
    if (bst.kind != SK_REAL) {
        diag_set(s->diag, E0344, e->u.slice.bracket_offset,
                 "slice range requires a slice value");
        return false;
    }
    bk = type_kind(s, bst.type);
    if (bk == TY_ARRAY) {
        diag_set(s->diag, E0344, e->u.slice.bracket_offset,
                 "fixed array slicing requires an explicit '&' or '&mut'");
        return false;
    }
    if (bk != TY_SLICE_SHARED && bk != TY_SLICE_MUT) {
        diag_set(s->diag, E0344, e->u.slice.bracket_offset,
                 "slice range requires a slice value");
        return false;
    }
    if (!check_expr(s, e->u.slice.lo, TID_I64, E0344, SIZE_MAX) ||
        !check_expr(s, e->u.slice.hi, TID_I64, E0344, SIZE_MAX)) {
        return false;
    }
    if (bk == TY_SLICE_MUT && base->kind == EX_VAR) {
        uint32_t slot = base->local_slot;
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0402, e->u.slice.bracket_offset, NULL);
            return false;
        }
        (void)add_borrow(s, slot, true, false);
    }
    e->index_is_slice = true;
    e->array_type = (uint32_t)bst.type;
    set_real(e, bst.type);
    *out = make_real(bst.type);
    return true;
}

static bool synth_variant(Sema *s, Expr *e, SType *out) {
    TypeId tid = TID_INVALID;
    TypeKind kind = TY_VOID;
    const EnumDecl *ed;
    size_t vi;
    const VariantDecl *vd = NULL;
    size_t j;
    if (!resolve_named_ref(s, true, e->u.variant.type_name,
                           e->u.variant.type_args,
                           e->u.variant.ntype_args,
                           e->u.variant.name_offset, &tid, &kind)) {
        if (s->diag->code == DIAG_NONE) {
            diag_set(s->diag, E0303, e->u.variant.name_offset, NULL);
        }
        return false;
    }
    if (kind != TY_ENUM) {
        diag_set(s->diag, E0323, e->u.variant.name_offset, NULL);
        return false;
    }
    ed = enum_of_type(s, tid);
    if (ed == NULL) {
        internal_error_fatal("missing enum declaration");
    }
    for (vi = 0; vi < ed->nvariants; vi++) {
        if (ident_eq(ed->variants[vi].name, e->u.variant.variant)) {
            vd = &ed->variants[vi];
            break;
        }
    }
    if (vd == NULL) {
        diag_set(s->diag, E0323, e->u.variant.variant_offset, NULL);
        return false;
    }
    if (e->u.variant.nargs != vd->npayload) {
        diag_set(s->diag, E0305, e->u.variant.variant_offset, NULL);
        return false;
    }
    for (j = 0; j < vd->npayload; j++) {
        TypeId pty = vd->payload[j].resolved;
        if (!check_expr(s, e->u.variant.args[j], pty, E0306, SIZE_MAX)) {
            return false;
        }
        if (type_is_ref_mut_id(s, pty) &&
            !consume_mut_ref_value(s, e->u.variant.args[j],
                                   e->u.variant.args[j]->span.offset)) {
            return false;
        }
    }
    e->variant_index = (uint32_t)vi;
    set_real(e, tid);
    *out = make_real(tid);
    return true;
}

static bool synth_struct_lit(Sema *s, Expr *e, SType *out) {
    TypeId tid = TID_INVALID;
    TypeKind kind = TY_VOID;
    const StructDecl *sd;
    bool seen[SEMA_MAX_AGG];
    size_t i;
    memset(seen, 0, sizeof(seen));
    if (!resolve_named_ref(s, true, e->u.struct_lit.type_name,
                           e->u.struct_lit.type_args,
                           e->u.struct_lit.ntype_args,
                           e->u.struct_lit.name_offset, &tid, &kind)) {
        if (s->diag->code == DIAG_NONE) {
            diag_set(s->diag, E0303, e->u.struct_lit.name_offset, NULL);
        }
        return false;
    }
    if (kind != TY_STRUCT) {
        diag_set(s->diag, E0322, e->u.struct_lit.name_offset, NULL);
        return false;
    }
    sd = struct_of_type(s, tid);
    if (sd == NULL) {
        internal_error_fatal("missing struct declaration");
    }
    if (struct_is_foreign_sealed(s, sd)) {
        diag_set(s->diag, E0371, e->u.struct_lit.name_offset,
                 "a sealed struct can only be built in its defining module");
        return false;
    }
    if (e->u.struct_lit.nfields > SEMA_MAX_AGG) {
        internal_error_fatal("too many struct literal fields");
    }
    for (i = 0; i < e->u.struct_lit.nfields; i++) {
        FieldInit *fi = &e->u.struct_lit.fields[i];
        size_t idx;
        bool found = false;
        TypeId fty;
        uint32_t slot;
        for (idx = 0; idx < sd->nfields; idx++) {
            if (ident_eq(sd->fields[idx].name, fi->name)) {
                found = true;
                break;
            }
        }
        if (!found || idx >= sd->nfields) {
            diag_set(s->diag, E0320, fi->name.offset, NULL);
            return false;
        }
        if (seen[idx]) {
            diag_set(s->diag, E0302, fi->name.offset, NULL);
            return false;
        }
        seen[idx] = true;
        fi->field_index = (uint32_t)idx;
        fty = sd->fields[idx].type.resolved;
        if (!check_expr(s, fi->value, fty, E0304, SIZE_MAX)) {
            return false;
        }
        if (type_is_ref_mut_id(s, fty) &&
            !consume_mut_ref_value(s, fi->value,
                                   fi->value->span.offset)) {
            return false;
        }
        slot = alloc_slot(s, fty);
        fi->temp_slot = slot;
    }
    for (i = 0; i < sd->nfields; i++) {
        if (!seen[i]) {
            diag_set(s->diag, E0321, e->u.struct_lit.name_offset, NULL);
            return false;
        }
    }
    e->u.struct_lit.struct_type = tid;
    set_real(e, tid);
    *out = make_real(tid);
    return true;
}

static bool synth_cast(Sema *s, Expr *e, SType *out) {
    SType st;
    TypeId src;
    TypeId dst;
    TypeKind sk;
    TypeKind dk;
    if (!synth(s, e->u.cast.operand, &st)) {
        return false;
    }
    if (!resolve_type(s, &e->u.cast.type, false)) {
        return false;
    }
    dst = e->u.cast.type.resolved;
    dk = type_kind(s, dst);
    if (dk == TY_PTR || dk == TY_PTR_MUT) {
        TypeId dst_base = type_def(s, dst)->base;
        if (!s->unchecked_depth) {
            diag_set(s->diag, E0368, e->u.cast.as_offset,
                     "raw pointer creation requires an unchecked block");
            return false;
        }
        if (st.kind == SK_INTLIT && !st.lit_neg && st.lit_mag == 0) {
            set_real(e->u.cast.operand, TID_I64);
            e->cast_is_null = true;
        } else if (st.kind == SK_REAL) {
            TypeKind sk2 = type_kind(s, st.type);
            bool src_mut;
            bool same_base;
            if (sk2 == TY_REF_SHARED || sk2 == TY_SLICE_SHARED ||
                sk2 == TY_PTR) {
                src_mut = false;
            } else if (sk2 == TY_REF_MUT || sk2 == TY_SLICE_MUT ||
                       sk2 == TY_PTR_MUT) {
                src_mut = true;
            } else {
                diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
                return false;
            }
            same_base = type_def(s, st.type)->base == dst_base;
            if ((!same_base && sk2 != TY_PTR && sk2 != TY_PTR_MUT) ||
                (dk == TY_PTR_MUT && !src_mut)) {
                diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
                return false;
            }
            set_real(e->u.cast.operand, st.type);
            src = st.type;
        } else {
            diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
            return false;
        }
        (void)src;
        e->cast_target = (uint32_t)dst;
        set_real(e, dst);
        *out = make_real(dst);
        return true;
    }
    if (!typekind_is_integer(dk) && !typekind_is_float(dk)) {
        diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
        return false;
    }
    if (st.kind == SK_INTLIT) {
        /* An untyped literal cast is parsed as the target type when its
         * value fits that type; otherwise preserve the M1 default (i32) so
         * range diagnostics and casts such as `-1 as u32` remain defined. */
        TypeId chosen = TID_I32;
        if (type_is_integer_id(s, dst) &&
            range_ok(dst, st.lit_neg, st.lit_mag)) {
            chosen = dst;
        }
        if (!check_expr(s, e->u.cast.operand, chosen, E0324,
                        e->u.cast.as_offset)) {
            return false;
        }
        src = chosen;
    } else if (st.kind == SK_UNTYPED) {
        if (!check_expr(s, e->u.cast.operand, TID_I32, E0324,
                        e->u.cast.as_offset)) {
            return false;
        }
        src = TID_I32;
    } else if (st.kind == SK_FLOATLIT) {
        TypeId chosen = type_is_float_id(s, dst) ? dst : TID_F64;
        if (!check_expr(s, e->u.cast.operand, chosen, E0324,
                        e->u.cast.as_offset)) {
            return false;
        }
        src = chosen;
    } else if (st.kind == SK_UNTYPED_FLOAT) {
        TypeId chosen = type_is_float_id(s, dst) ? dst : TID_F64;
        if (!check_expr(s, e->u.cast.operand, chosen, E0324,
                        e->u.cast.as_offset)) {
            return false;
        }
        src = chosen;
    } else if (st.kind == SK_REAL) {
        src = st.type;
        set_real(e->u.cast.operand, src);
        sk = type_kind(s, src);
        if (!typekind_is_integer(sk) && sk != TY_BOOL &&
            !typekind_is_float(sk)) {
            diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
            return false;
        }
    } else {
        diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
        return false;
    }
    sk = type_kind(s, src);
    if (!typekind_is_integer(sk) && sk != TY_BOOL &&
        !typekind_is_float(sk)) {
        diag_set(s->diag, E0324, e->u.cast.as_offset, NULL);
        return false;
    }
    e->cast_target = (uint32_t)dst;
    set_real(e, dst);
    *out = make_real(dst);
    return true;
}

static bool synth_unary(Sema *s, Expr *e, SType *out) {
    if (e->u.unary.op == UNARY_DEREF) {
        Expr *op = e->u.unary.operand;
        TypeId ty;
        TypeId inner;
        uint32_t slot = UINT32_MAX;
        bool is_ptr = false;
        bool is_ref = false;
        if (op == NULL) {
            diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
            return false;
        }
        if (op->kind == EX_VAR) {
            ScopeEntry *ent = lookup_scope_value(s, op->u.var.name);
            if (ent != NULL && ent->cd == NULL) {
                ty = ent->type;
                slot = ent->slot;
                op->local_slot = slot;
                set_real(op, ty);
                if (type_is_ref_id(s, ty)) {
                    is_ref = true;
                    if (has_mut_borrow(s, slot)) {
                        diag_set(s->diag, E0402, e->u.unary.op_offset, NULL);
                        return false;
                    }
                } else if (type_is_ptr_id(s, ty)) {
                    is_ptr = true;
                    if (!s->unchecked_depth) {
                        diag_set(s->diag, E0368, e->u.unary.op_offset,
                                 "raw pointer dereference requires an unchecked block");
                        return false;
                    }
                } else {
                    diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
                    return false;
                }
                inner = type_def(s, ty)->base;
            } else if (ent == NULL || ent->cd != NULL) {
                GlobalDecl *gd = global_lookup(s, op->u.var.name);
                if (gd != NULL && ent == NULL && !s->const_mode &&
                    (type_is_ref_id(s, gd->type_id) ||
                     type_is_ptr_id(s, gd->type_id))) {
                    ty = gd->type_id;
                    if (type_is_ref_id(s, ty)) {
                        is_ref = true;
                        if (gd->ref_borrowed || gd->ref_borrowed_mut) {
                            diag_set(s->diag, E0402, op->u.var.name.offset,
                                     "global is borrowed by a reference global");
                            return false;
                        }
                    } else {
                        is_ptr = true;
                        if (!s->unchecked_depth) {
                            diag_set(s->diag, E0368, e->u.unary.op_offset,
                                     "raw pointer dereference requires an unchecked block");
                            return false;
                        }
                    }
                    op->is_global = true;
                    op->global_index = gd->index;
                    op->local_slot = UINT32_MAX;
                    set_real(op, ty);
                    inner = type_def(s, ty)->base;
                } else {
                    if ((ent != NULL && ent->cd != NULL) ||
                        const_lookup(s, op->u.var.name) != NULL) {
                        diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
                    } else if (gd != NULL) {
                        diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
                    } else if (function_name_any(s, op->u.var.name)) {
                        diag_set(s->diag, E0316, op->u.var.name.offset, NULL);
                    } else {
                        diag_set(s->diag, E0301, op->u.var.name.offset, NULL);
                    }
                    return false;
                }
            } else {
                diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
                return false;
            }
        } else {
            SType opst;
            if (!synth(s, op, &opst)) {
                return false;
            }
            if (opst.kind != SK_REAL ||
                (!type_is_ref_id(s, opst.type) &&
                 !type_is_ptr_id(s, opst.type))) {
                diag_set(s->diag, E0329, e->u.unary.op_offset, NULL);
                return false;
            }
            if (type_is_ptr_id(s, opst.type)) {
                if (!s->unchecked_depth) {
                    diag_set(s->diag, E0368, e->u.unary.op_offset,
                             "raw pointer dereference requires an unchecked block");
                    return false;
                }
                is_ptr = true;
            } else {
                is_ref = true;
            }
            inner = type_def(s, opst.type)->base;
        }
        if (!type_is_copy_id(s, inner) && s->scrutinee != e) {
            diag_set(s->diag, E0407, e->u.unary.op_offset, NULL);
            return false;
        }
        (void)slot;
        (void)is_ptr;
        (void)is_ref;
        set_real(e, inner);
        *out = make_real(inner);
        return true;
    }
    if (e->u.unary.op == UNARY_NEG) {
        SType a;
        if (!synth(s, e->u.unary.operand, &a)) {
            return false;
        }
        if (a.kind == SK_INTLIT) {
            bool neg = (a.lit_mag == 0) ? false : !a.lit_neg;
            *out = make_intlit(neg, a.lit_mag, e->u.unary.op_offset);
            return true;
        }
        if (a.kind == SK_UNTYPED) {
            *out = make_untyped();
            return true;
        }
        if (a.kind == SK_FLOATLIT) {
            *out = make_floatlit(a.flit_text, a.flit_len, !a.flit_neg,
                                 e->u.unary.op_offset);
            return true;
        }
        if (a.kind == SK_UNTYPED_FLOAT) {
            *out = make_untyped_float();
            return true;
        }
        if (a.kind == SK_REAL &&
            (a.type == TID_I32 || a.type == TID_I64)) {
            set_real(e, a.type);
            *out = a;
            return true;
        }
        if (a.kind == SK_REAL && type_is_float_id(s, a.type)) {
            set_real(e, a.type);
            *out = a;
            return true;
        }
        diag_set(s->diag, E0314, e->u.unary.op_offset, NULL);
        return false;
    }
    if (e->u.unary.op == UNARY_BITNOT) {
        SType a;
        if (!synth(s, e->u.unary.operand, &a)) {
            return false;
        }
        if (a.kind == SK_INTLIT || a.kind == SK_UNTYPED) {
            *out = make_untyped();
            return true;
        }
        if (a.kind == SK_REAL && type_is_integer_id(s, a.type)) {
            set_real(e, a.type);
            *out = a;
            return true;
        }
        diag_set(s->diag, E0314, e->u.unary.op_offset, NULL);
        return false;
    }
    if (!check_expr(s, e->u.unary.operand, TID_BOOL, E0314,
                    e->u.unary.op_offset)) {
        return false;
    }
    set_real(e, TID_BOOL);
    *out = make_real(TID_BOOL);
    return true;
}

static bool synth_chain(Sema *s, Expr *e, SType *out) {
    BinOp first_op = e->u.chain.ops[0].op;
    switch (first_op) {
    case BIN_ADD:
    case BIN_SUB:
    case BIN_MUL:
    case BIN_DIV:
    case BIN_MOD:
    case BIN_BITAND:
    case BIN_BITOR:
    case BIN_BITXOR:
    case BIN_SHL:
    case BIN_SHR:
        return synth_arithmetic_chain(s, e, out);
    case BIN_LT:
    case BIN_LE:
    case BIN_GT:
    case BIN_GE:
        return synth_rel_eq_chain(s, e, false, out);
    case BIN_EQ:
    case BIN_NE:
        return synth_rel_eq_chain(s, e, true, out);
    case BIN_AND:
    case BIN_OR:
        return synth_logical_chain(s, e, out);
    }
    internal_error_fatal("unknown binary operator");
    return false;
}

static bool synth_spawn(Sema *s, Expr *e, SType *out) {
    BuiltinId bid;
    FunctionDecl *fn;
    size_t i;
    if (s->in_global_init) {
        diag_set(s->diag, E0358, e->u.spawn.kw_offset,
                 "global initializer cannot spawn threads");
        return false;
    }
    if (builtin_lookup(s, e->u.spawn.callee, &bid)) {
        (void)bid;
        diag_set(s->diag, E0331, e->u.spawn.callee.offset, NULL);
        return false;
    }
    fn = function_lookup(s, e->u.spawn.callee);
    if (fn == NULL) {
        diag_set(s->diag, E0318, e->u.spawn.callee.offset, NULL);
        return false;
    }
    if (!require_visible(s, fn->name_offset, fn->is_pub,
                         e->u.spawn.callee.offset)) {
        return false;
    }
    if (fn->is_extern || fn->body == NULL || fn->ret_type_id != TID_VOID) {
        diag_set(s->diag, E0331, e->u.spawn.callee.offset, NULL);
        return false;
    }
    if (e->u.spawn.nargs != fn->nparams) {
        diag_set(s->diag, E0305, e->u.spawn.callee.offset, NULL);
        return false;
    }
    e->u.spawn.is_scoped = false;
    if (!e->u.spawn.is_async && s->thread_scope_top > 0) {
        e->u.spawn.is_scoped = true;
    }
    for (i = 0; i < fn->nparams; i++) {
        TypeId want = fn->params[i].type.resolved;
        Expr *arg = e->u.spawn.args[i];
        if (e->u.spawn.is_scoped && type_is_ref_id(s, want)) {
            Expr *root = unwrap_group_expr(arg);
            ScopeEntry *ent;
            TypeId pointee;
            uint32_t depth;
            if (root == NULL || root->kind != EX_BORROW ||
                root->u.borrow.operand == NULL ||
                root->u.borrow.operand->kind != EX_VAR) {
                diag_set(s->diag, E0332, arg->span.offset,
                         "scoped spawn reference argument must borrow an enclosing local");
                return false;
            }
            ent = lookup_scope_value(s, root->u.borrow.operand->u.var.name);
            if (ent == NULL || ent->cd != NULL || s->thread_scope_top == 0 ||
                (size_t)ent->slot >=
                    s->scope_cutoff[s->thread_scope_top - 1]) {
                diag_set(s->diag, E0331, arg->span.offset,
                         "scoped spawn may only borrow locals declared outside the scope");
                return false;
            }
            pointee = type_def(s, want)->base;
            if (ent->type != pointee) {
                return report_mismatch(s, arg, E0306, SIZE_MAX);
            }
            if (!type_is_share_id(s, pointee)) {
                diag_set(s->diag, E0332, arg->span.offset,
                         "scoped borrow target is not Share");
                return false;
            }
            if (!check_expr(s, arg, want, E0306, SIZE_MAX)) {
                return false;
            }
            depth = s->scope_borrow_depth[s->thread_scope_top - 1];
            add_scoped_borrow(s, ent->slot,
                              type_is_ref_mut_id(s, want), depth);
            continue;
        }
        if (!type_is_send_id(s, want)) {
            diag_set(s->diag, E0332, arg->span.offset, NULL);
            return false;
        }
        if (!check_expr(s, arg, want, E0306, SIZE_MAX)) {
            return false;
        }
    }
    e->call_target = fn->index;
    set_real(e, TID_THREAD);
    *out = make_real(TID_THREAD);
    return true;
}

static bool find_from_conversion(Sema *s, TypeId from_ty, TypeId to_ty,
                                 size_t off, FunctionDecl **out_fn) {
    ImplIter it;
    ImplDecl *impl;
    static const char from_name_bytes[] = "From";
    static const char method_name_bytes[] = "from";
    Ident trait_name;
    Ident method_name;
    TraitDecl *td;
    FunctionDecl *tm;
    ImplDecl *found_impl = NULL;
    FunctionDecl *found_im = NULL;
    TypeId found_bind[AEGIR_MAX_GENERIC_PARAMS];
    memset(found_bind, 0, sizeof(found_bind));
    *out_fn = NULL;
    trait_name.data = from_name_bytes;
    trait_name.len = 4u;
    trait_name.offset = off;
    method_name.data = method_name_bytes;
    method_name.len = 4u;
    method_name.offset = off;
    td = trait_lookup_name(s, trait_name);
    if (td == NULL || td->ntype_params != 1 ||
        !decl_visible_from(s, td->name_offset, td->is_pub)) {
        diag_set(s->diag, E0409, off,
                 "prelude From[E] conversion trait is unavailable");
        return false;
    }
    tm = trait_method_lookup(td, method_name);
    if (tm == NULL || tm->nparams != 1 || tm->ntype_params != 0) {
        diag_set(s->diag, E0409, off,
                 "prelude From trait has an invalid method signature");
        return false;
    }
    impl_iter_trait(s, &it, td, to_ty, &from_ty, 1u);
    while ((impl = impl_iter_next(&it)) != NULL) {
        TypeId bindings[AEGIR_MAX_GENERIC_PARAMS];
        FunctionDecl *im;
        TraitSolve ts;
        size_t bi;
        bool ok;
        if (impl->trait != td ||
            !decl_visible_from(s, impl->kw_offset, impl->is_pub)) {
            continue;
        }
        if (impl->ntrait_args != 1) {
            continue;
        }
        for (bi = 0; bi < impl->ntype_params; bi++) {
            bindings[bi] = TID_INVALID;
        }
        if (!match_target_tr(s, impl, &impl->target, to_ty, bindings)) {
            continue;
        }
        if (!match_target_tr(s, impl, &impl->trait_args[0], from_ty,
                             bindings)) {
            continue;
        }
        ok = true;
        for (bi = 0; bi < impl->ntype_params; bi++) {
            if (bindings[bi] == TID_INVALID) {
                ok = false;
                break;
            }
        }
        if (!ok) {
            continue;
        }
        memset(&ts, 0, sizeof(ts));
        if (!impl_bounds_hold(s, impl, bindings, off, &ts, false)) {
            continue;
        }
        im = impl_method_for_trait_method(impl, tm);
        if (im == NULL) {
            continue;
        }
        if (found_impl != NULL) {
            diag_set(s->diag, E0409, off,
                     "ambiguous From error conversion");
            return false;
        }
        found_impl = impl;
        found_im = im;
        memcpy(found_bind, bindings, sizeof(found_bind));
    }
    if (found_impl == NULL) {
        diag_set(s->diag, E0409, off,
                 "no From conversion between the operand and return error types");
        return false;
    }
    {
        FunctionDecl *fn = NULL;
        if (!instantiate_impl_method(s, found_impl, found_im, to_ty,
                                     found_bind, NULL, 0, off, &fn)) {
            return false;
        }
        if (fn->nparams != 1 ||
            fn->params[0].type.resolved != from_ty ||
            fn->ret_type_id != to_ty) {
            diag_set(s->diag, E0409, off,
                     "From conversion method must convert the operand error type to the return error type");
            return false;
        }
        *out_fn = fn;
    }
    return true;
}

static bool synth_try(Sema *s, Expr *e, SType *out) {
    Expr *op = e->u.try_expr.operand;
    SType opst;
    TypeId ok_ty;
    TypeId err_ty;
    TypeId ret_ok;
    TypeId ret_err;
    bool is_option = false;
    bool ret_is_option = false;
    e->try_conv_fn = UINT32_MAX;
    if (s->contract_mode) {
        diag_set(s->diag, E0333, e->u.try_expr.q_offset,
                 "contract expressions are pure; '?' is not allowed");
        return false;
    }
    if (s->defer_top > 0) {
        diag_set(s->diag, E0357, e->u.try_expr.q_offset,
                 "'?' cannot transfer control out of a defer body");
        return false;
    }
    if (!synth(s, op, &opst)) {
        return false;
    }
    if (opst.kind != SK_REAL ||
        !type_is_result_like_enum(s, opst.type, &ok_ty, &err_ty,
                                  &is_option)) {
        diag_set(s->diag, E0348, e->u.try_expr.q_offset,
                 "operand must have type Result[T, E], Option[T], or a result-like enum");
        return false;
    }
    if (is_option) {
        if (!type_is_option_enum(s, s->cur_ret, &ret_ok)) {
            diag_set(s->diag, E0348, e->u.try_expr.q_offset,
                     "Option ? requires enclosing function returning Option[T]");
            return false;
        }
        if (ret_ok != ok_ty) {
            diag_set(s->diag, E0348, e->u.try_expr.q_offset,
                     "operand Option payload type must match enclosing return type");
            return false;
        }
        if (!consume_value(s, op)) {
            return false;
        }
        e->try_enum_type = opst.type;
        e->try_ret_type = s->cur_ret;
        e->try_temp_slot = alloc_slot(s, opst.type);
        e->try_ok_variant = 1;
        e->try_err_variant = 0;
        e->try_ret_err_has_payload = false;
        e->try_is_option = true;
        set_real(e, ok_ty);
        *out = make_real(ok_ty);
        return true;
    }
    if (!type_is_result_like_enum(s, s->cur_ret, &ret_ok, &ret_err,
                                  &ret_is_option) ||
        ret_is_option) {
        diag_set(s->diag, E0348, e->u.try_expr.q_offset,
                 "enclosing function must return a Result-like enum");
        return false;
    }
    if (ret_ok != ok_ty) {
        diag_set(s->diag, E0348, e->u.try_expr.q_offset,
                 "operand success type must match enclosing return type");
        return false;
    }
    if (!consume_value(s, op)) {
        return false;
    }
    if (err_ty != ret_err) {
        FunctionDecl *conv = NULL;
        if (!find_from_conversion(s, err_ty, ret_err,
                                  e->u.try_expr.q_offset, &conv)) {
            return false;
        }
        e->try_conv_fn = conv->index;
    }
    e->try_enum_type = opst.type;
    e->try_ret_type = s->cur_ret;
    e->try_temp_slot = alloc_slot(s, opst.type);
    e->try_ok_variant = 0;
    e->try_err_variant = 1;
    e->try_ret_err_has_payload = true;
    e->try_is_option = false;
    e->variant_index = 1;
    set_real(e, ok_ty);
    *out = make_real(ok_ty);
    return true;
}

static bool validate_interp_format(Sema *s, TypeId ty, FormatSpec *fmt) {
    FmtValueKind kind;
    size_t bad = 0;
    const char *detail = NULL;
    if (!fmt->present) {
        return true;
    }
    switch (type_kind(s, ty)) {
    case TY_STR: kind = FMT_VAL_STR; break;
    case TY_BOOL: kind = FMT_VAL_BOOL; break;
    case TY_I32: case TY_I64: kind = FMT_VAL_SIGNED; break;
    case TY_U32: case TY_U64: kind = FMT_VAL_UNSIGNED; break;
    case TY_F32: case TY_F64: kind = FMT_VAL_FLOAT; break;
    default:
        return true;
    }
    if (!fmt_spec_validate_kind(fmt, kind, &bad, &detail)) {
        diag_set(s->diag, E0360, bad, detail);
        return false;
    }
    return true;
}

typedef struct LambdaCapInfo {
    Ident name;
    TypeId type;
    uint32_t slot;
} LambdaCapInfo;

typedef struct LambdaWalk {
    Sema *s;
    Ident *locals;
    size_t nlocals;
    size_t locals_cap;
    size_t *marks;
    size_t nmarks;
    size_t marks_cap;
    LambdaCapInfo *caps;
    size_t ncaps;
    size_t caps_cap;
} LambdaWalk;

static bool lambda_walk_declared(const LambdaWalk *w, Ident name) {
    size_t i;
    for (i = w->nlocals; i > 0; i--) {
        if (ident_eq(w->locals[i - 1], name)) {
            return true;
        }
    }
    return false;
}

static bool lambda_walk_declare(LambdaWalk *w, Ident name) {
    if (w->nlocals == w->locals_cap) {
        size_t nc = w->locals_cap == 0 ? 16u : w->locals_cap * 2u;
        Ident *tmp = (Ident *)realloc(w->locals, nc * sizeof(Ident));
        if (tmp == NULL) {
            return false;
        }
        w->locals = tmp;
        w->locals_cap = nc;
    }
    w->locals[w->nlocals++] = name;
    return true;
}

static bool lambda_walk_push(LambdaWalk *w) {
    if (w->nmarks == w->marks_cap) {
        size_t nc = w->marks_cap == 0 ? 8u : w->marks_cap * 2u;
        size_t *tmp = (size_t *)realloc(w->marks, nc * sizeof(size_t));
        if (tmp == NULL) {
            return false;
        }
        w->marks = tmp;
        w->marks_cap = nc;
    }
    w->marks[w->nmarks++] = w->nlocals;
    return true;
}

static void lambda_walk_pop(LambdaWalk *w) {
    if (w->nmarks > 0) {
        w->nlocals = w->marks[--w->nmarks];
    }
}

static bool lambda_walk_capture(LambdaWalk *w, Ident name, size_t off) {
    ScopeEntry *ent;
    size_t i;
    if (lambda_walk_declared(w, name)) {
        return true;
    }
    ent = lookup_scope_value(w->s, name);
    if (ent == NULL) {
        return true;
    }
    if (ent->cd != NULL) {
        diag_set(w->s->diag, E0411, off,
                 "lambda cannot capture a block-scoped constant");
        return false;
    }
    if (!type_is_capture_ok(w->s, ent->type)) {
        diag_set(w->s->diag, E0411, off,
                 "lambda capture requires a Copy scalar, str, handle, or function value");
        return false;
    }
    for (i = 0; i < w->ncaps; i++) {
        if (ident_eq(w->caps[i].name, name)) {
            return true;
        }
    }
    if (w->ncaps == w->caps_cap) {
        size_t nc = w->caps_cap == 0 ? 8u : w->caps_cap * 2u;
        LambdaCapInfo *tmp = (LambdaCapInfo *)realloc(
            w->caps, nc * sizeof(LambdaCapInfo));
        if (tmp == NULL) {
            return false;
        }
        w->caps = tmp;
        w->caps_cap = nc;
    }
    w->caps[w->ncaps].name = name;
    w->caps[w->ncaps].type = ent->type;
    w->caps[w->ncaps].slot = ent->slot;
    w->ncaps++;
    return true;
}

static bool lambda_walk_expr(LambdaWalk *w, const Expr *e);
static bool lambda_walk_stmt(LambdaWalk *w, const Stmt *st);

static bool lambda_walk_arms(LambdaWalk *w, const MatchArm *arms,
                             size_t narms) {
    size_t i;
    for (i = 0; i < narms; i++) {
        const MatchArm *arm = &arms[i];
        size_t bi;
        if (!lambda_walk_push(w)) {
            return false;
        }
        for (bi = 0; bi < arm->nbinds; bi++) {
            if (!lambda_walk_declare(w, arm->binds[bi])) {
                lambda_walk_pop(w);
                return false;
            }
        }
        if ((arm->guard != NULL && !lambda_walk_expr(w, arm->guard)) ||
            (arm->body != NULL && !lambda_walk_stmt(w, arm->body)) ||
            (arm->value != NULL && !lambda_walk_expr(w, arm->value))) {
            lambda_walk_pop(w);
            return false;
        }
        lambda_walk_pop(w);
    }
    return true;
}

static bool lambda_walk_expr(LambdaWalk *w, const Expr *e) {
    size_t i;
    if (e == NULL) {
        return true;
    }
    switch (e->kind) {
    case EX_INT:
    case EX_FLOAT:
    case EX_BOOL:
    case EX_STR:
        return true;
    case EX_VAR:
        return lambda_walk_capture(w, e->u.var.name, e->u.var.name.offset);
    case EX_CALL:
        if (!lambda_walk_declared(w, e->u.call.callee)) {
            ScopeEntry *ent = lookup_scope_value(w->s,
                                                 e->u.call.callee);
            if (ent != NULL && ent->cd == NULL &&
                !lambda_walk_capture(w, e->u.call.callee,
                                     e->u.call.callee.offset)) {
                return false;
            }
        }
        for (i = 0; i < e->u.call.nargs; i++) {
            if (!lambda_walk_expr(w, e->u.call.args[i])) {
                return false;
            }
        }
        return true;
    case EX_UNARY:
        return lambda_walk_expr(w, e->u.unary.operand);
    case EX_CHAIN:
        if (!lambda_walk_expr(w, e->u.chain.first)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!lambda_walk_expr(w, e->u.chain.rest[i])) {
                return false;
            }
        }
        return true;
    case EX_GROUP:
        return lambda_walk_expr(w, e->u.group.inner);
    case EX_FIELD:
        return lambda_walk_expr(w, e->u.field.base);
    case EX_BORROW:
        return lambda_walk_expr(w, e->u.borrow.operand);
    case EX_CAST:
        return lambda_walk_expr(w, e->u.cast.operand);
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            if (!lambda_walk_expr(w,
                                  e->u.struct_lit.fields[i].value)) {
                return false;
            }
        }
        return true;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++) {
            if (!lambda_walk_expr(w, e->u.variant.args[i])) {
                return false;
            }
        }
        return true;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++) {
            if (!lambda_walk_expr(w, e->u.spawn.args[i])) {
                return false;
            }
        }
        return true;
    case EX_INDEX:
        return lambda_walk_expr(w, e->u.index.base) &&
               lambda_walk_expr(w, e->u.index.index);
    case EX_SLICE:
        return lambda_walk_expr(w, e->u.slice.base) &&
               lambda_walk_expr(w, e->u.slice.lo) &&
               lambda_walk_expr(w, e->u.slice.hi);
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++) {
            if (!lambda_walk_expr(w, e->u.array_lit.items[i])) {
                return false;
            }
        }
        return true;
    case EX_TRY:
        return lambda_walk_expr(w, e->u.try_expr.operand);
    case EX_MATCH:
        return lambda_walk_expr(w, e->u.match_e.scrutinee) &&
               lambda_walk_arms(w, e->u.match_e.arms,
                                e->u.match_e.narms);
    case EX_METHOD_CALL:
        if (!lambda_walk_expr(w, e->u.method_call.receiver)) {
            return false;
        }
        for (i = 0; i < e->u.method_call.nargs; i++) {
            if (!lambda_walk_expr(w, e->u.method_call.args[i])) {
                return false;
            }
        }
        return true;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr &&
                !lambda_walk_expr(w, e->u.interp.parts[i].expr)) {
                return false;
            }
        }
        return true;
    case EX_LAMBDA: {
        bool ok = true;
        if (!lambda_walk_push(w)) {
            return false;
        }
        for (i = 0; i < e->u.lambda.nparams; i++) {
            if (!lambda_walk_declare(w, e->u.lambda.params[i].name)) {
                ok = false;
                break;
            }
        }
        if (ok && !lambda_walk_stmt(w, e->u.lambda.body)) {
            ok = false;
        }
        lambda_walk_pop(w);
        return ok;
    }
    }
    return true;
}

static bool lambda_walk_stmt(LambdaWalk *w, const Stmt *st) {
    size_t i;
    if (st == NULL) {
        return true;
    }
    switch (st->kind) {
    case ST_BLOCK:
        if (!lambda_walk_push(w)) {
            return false;
        }
        for (i = 0; i < st->u.block.count; i++) {
            if (!lambda_walk_stmt(w, st->u.block.items[i])) {
                lambda_walk_pop(w);
                return false;
            }
        }
        lambda_walk_pop(w);
        return true;
    case ST_LOCAL:
        if (!lambda_walk_expr(w, st->u.local.init)) {
            return false;
        }
        return lambda_walk_declare(w, st->u.local.name);
    case ST_CONST:
        if (st->u.const_stmt.decl == NULL) {
            return true;
        }
        if (!lambda_walk_expr(w, st->u.const_stmt.decl->init)) {
            return false;
        }
        return lambda_walk_declare(w, st->u.const_stmt.decl->name);
    case ST_IF:
        return lambda_walk_expr(w, st->u.if_s.cond) &&
               lambda_walk_stmt(w, st->u.if_s.then_stmt) &&
               lambda_walk_stmt(w, st->u.if_s.else_stmt);
    case ST_WHILE:
        if (!lambda_walk_expr(w, st->u.while_s.cond)) {
            return false;
        }
        for (i = 0; i < st->u.while_s.nclauses; i++) {
            if (!lambda_walk_expr(w, st->u.while_s.clauses[i].expr)) {
                return false;
            }
        }
        return lambda_walk_stmt(w, st->u.while_s.body);
    case ST_FOR: {
        bool ok = true;
        if (!lambda_walk_push(w)) {
            return false;
        }
        if (!lambda_walk_stmt(w, st->u.for_s.init) ||
            !lambda_walk_expr(w, st->u.for_s.cond)) {
            ok = false;
        }
        for (i = 0; ok && i < st->u.for_s.nclauses; i++) {
            ok = lambda_walk_expr(w, st->u.for_s.clauses[i].expr);
        }
        if (ok) {
            ok = lambda_walk_stmt(w, st->u.for_s.step) &&
                 lambda_walk_stmt(w, st->u.for_s.body);
        }
        lambda_walk_pop(w);
        return ok;
    }
    case ST_LOOP:
        return lambda_walk_stmt(w, st->u.loop_s.body);
    case ST_DO_WHILE:
        return lambda_walk_stmt(w, st->u.do_s.body) &&
               lambda_walk_expr(w, st->u.do_s.cond);
    case ST_RETURN:
        return lambda_walk_expr(w, st->u.return_s.value);
    case ST_BREAK:
    case ST_CONTINUE:
    case ST_EMPTY:
    case ST_GOTO:
        return true;
    case ST_ASSIGN:
        return lambda_walk_expr(w, st->u.assign.target) &&
               lambda_walk_expr(w, st->u.assign.value);
    case ST_EXPR:
        return lambda_walk_expr(w, st->u.expr_s.expr);
    case ST_MATCH:
        return lambda_walk_expr(w, st->u.match_s.scrutinee) &&
               lambda_walk_arms(w, st->u.match_s.arms,
                                st->u.match_s.narms);
    case ST_UNCHECKED:
        return lambda_walk_stmt(w, st->u.unchecked_s.body);
    case ST_DEFER:
        return lambda_walk_stmt(w, st->u.defer_s.body);
    case ST_LABEL:
        return lambda_walk_stmt(w, st->u.label_s.body);
    case ST_THROW:
        return lambda_walk_expr(w, st->u.throw_s.value);
    case ST_TRY: {
        bool ok;
        if (!lambda_walk_stmt(w, st->u.try_s.body)) {
            return false;
        }
        if (!lambda_walk_push(w)) {
            return false;
        }
        ok = lambda_walk_declare(w, st->u.try_s.catch_name) &&
             lambda_walk_stmt(w, st->u.try_s.catch_body);
        lambda_walk_pop(w);
        return ok;
    }
    case ST_SCOPE:
        return lambda_walk_stmt(w, st->u.scope_s.body);
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            const SelectArm *arm = &st->u.select_s.arms[i];
            if (!lambda_walk_expr(w, arm->action) ||
                !lambda_walk_stmt(w, arm->body)) {
                return false;
            }
        }
        return true;
    }
    return true;
}

static Ident synth_ident(Sema *s, const char *prefix, size_t index);

static bool sema_check_lambda_body(Sema *s, FunctionDecl *lf) {
    FunctionDecl *saved_fn = s->cur_fn;
    TypeId saved_ret = s->cur_ret;
    size_t saved_scope_count = s->scope_count;
    TypeVec saved_locals = s->local_types;
    U32Vec saved_moved = s->moved;
    U8Vec saved_ref_ext = s->ref_ext;
    TypeVec saved_slot_scope = s->slot_scope;
    TypeVec saved_slot_ref_scope = s->slot_ref_scope;
    TypeVec saved_slot_ref_src = s->slot_ref_src;
    const ActiveMatch *saved_matches = s->active_matches;
    BorrowRec *saved_borrows = s->borrows;
    size_t saved_nborrows = s->nborrows;
    size_t saved_borrows_cap = s->borrows_cap;
    uint32_t saved_next_borrow = s->next_borrow_id;
    NllBlockCtx *saved_nll_ctx = s->nll_ctx;
    bool saved_has_goto = s->cur_fn_has_goto;
    bool saved_nll_collect = s->nll_collecting_local;
    const size_t flow_off = offsetof(Sema, loop_limits);
    const size_t flow_size = offsetof(Sema, thread_scope_top) - flow_off;
    void *saved_flow = xmalloc_or_fatal(flow_size);
    uint32_t saved_unchecked = s->unchecked_depth;
    bool saved_contract_mode = s->contract_mode;
    bool saved_contract_ensures = s->contract_ensures;
    uint32_t saved_contract_counts[4];
    bool saved_in_global_init = s->in_global_init;
    bool saved_const_mode = s->const_mode;
    bool ok = false;
    size_t pi;

    memcpy(saved_contract_counts, s->contract_counts,
           sizeof(saved_contract_counts));
    memcpy(saved_flow, (const char *)s + flow_off, flow_size);
    s->cur_fn = lf;
    s->cur_ret = lf->ret_type_id;
    s->loop_depth = 0;
    s->loop_top = 0;
    s->defer_top = 0;
    s->goto_top = 0;
    s->carry_top = 0;
    s->unchecked_depth = 0;
    s->contract_mode = false;
    s->contract_ensures = false;
    memset(s->contract_counts, 0, sizeof(s->contract_counts));
    memset(&s->local_types, 0, sizeof(s->local_types));
    memset(&s->moved, 0, sizeof(s->moved));
    memset(&s->ref_ext, 0, sizeof(s->ref_ext));
    memset(&s->slot_scope, 0, sizeof(s->slot_scope));
    memset(&s->slot_ref_scope, 0, sizeof(s->slot_ref_scope));
    memset(&s->slot_ref_src, 0, sizeof(s->slot_ref_src));
    s->active_matches = NULL;
    s->borrows = NULL;
    s->nborrows = 0;
    s->borrows_cap = 0;
    s->next_borrow_id = 1;
    s->nll_ctx = NULL;
    s->cur_fn_has_goto = sema_has_goto_or_label(lf->body);
    s->nll_collecting_local = false;
    s->in_global_init = false;
    s->const_mode = false;

    push_scope(s);
    for (pi = 0; pi < lf->nparams; pi++) {
        TypeId t = lf->params[pi].type.resolved;
        uint32_t slot = alloc_slot(s, t);
        slot_scope_set(s, slot, (uint32_t)s->scope_count);
        slot_ref_scope_set(s, slot, (uint32_t)s->scope_count);
        scope_add(s, &s->scopes[s->scope_count - 1], lf->params[pi].name,
                  t, slot);
    }
    lf->param_drop_flags = NULL;
    if (lf->nparams > 0) {
        lf->param_drop_flags = (uint32_t *)arena_alloc(
            s->arena, lf->nparams * sizeof(uint32_t));
        for (pi = 0; pi < lf->nparams; pi++) {
            lf->param_drop_flags[pi] = UINT32_MAX;
        }
        for (pi = 0; pi < lf->nparams; pi++) {
            TypeId pt = lf->params[pi].type.resolved;
            if (type_needs_flag(s, pt)) {
                lf->param_drop_flags[pi] = alloc_slot(s, TID_BOOL);
            }
        }
    }
    lf->result_slot = UINT32_MAX;
    lf->uses_result = false;
    lf->old_slots = NULL;
    if (sema_prepare_gotos(s, lf) &&
        check_block_items(s, lf->body)) {
        ok = true;
        if (lf->ret_type_id != TID_VOID &&
            !guarantees_return(lf->body)) {
            diag_set(s->diag, E0312, lf->body->u.block.rbrace_offset, NULL);
            ok = false;
        }
    }
    pop_scope(s);
    if (ok) {
        if (s->local_types.len > (size_t)UINT32_MAX) {
            internal_error_fatal("too many local variables");
        }
        lf->local_count = (uint32_t)s->local_types.len;
        lf->local_types = s->local_types.items;
        lf->emitted = true;
    }
    s->cur_fn = saved_fn;
    s->cur_ret = saved_ret;
    s->scope_count = saved_scope_count;
    s->local_types = saved_locals;
    s->moved = saved_moved;
    s->ref_ext = saved_ref_ext;
    s->slot_scope = saved_slot_scope;
    s->slot_ref_scope = saved_slot_ref_scope;
    s->slot_ref_src = saved_slot_ref_src;
    s->active_matches = saved_matches;
    s->borrows = saved_borrows;
    s->nborrows = saved_nborrows;
    s->borrows_cap = saved_borrows_cap;
    s->next_borrow_id = saved_next_borrow;
    s->nll_ctx = saved_nll_ctx;
    s->cur_fn_has_goto = saved_has_goto;
    s->nll_collecting_local = saved_nll_collect;
    memcpy((char *)s + flow_off, saved_flow, flow_size);
    free(saved_flow);
    s->unchecked_depth = saved_unchecked;
    s->contract_mode = saved_contract_mode;
    s->contract_ensures = saved_contract_ensures;
    memcpy(s->contract_counts, saved_contract_counts,
           sizeof(saved_contract_counts));
    s->in_global_init = saved_in_global_init;
    s->const_mode = saved_const_mode;
    return ok;
}

static bool synth_lambda(Sema *s, Expr *e, SType *out) {
    Param *params = e->u.lambda.params;
    size_t nparams = e->u.lambda.nparams;
    TypeId ptypes[AEGIR_MAX_PARAMS];
    TypeId ret_ty;
    TypeId fnty;
    size_t i;
    LambdaWalk walk;
    FunctionDecl *lf;
    size_t total;
    if (s->const_mode) {
        diag_set(s->diag, E0411, e->u.lambda.kw_offset,
                 "lambda expression is not a compile-time constant");
        return false;
    }
    memset(&walk, 0, sizeof(walk));
    walk.s = s;
    for (i = 0; i < nparams; i++) {
        size_t j;
        for (j = 0; j < i; j++) {
            if (ident_eq(params[j].name, params[i].name)) {
                diag_set(s->diag, E0313, params[i].name.offset, NULL);
                return false;
            }
        }
        if (!resolve_type(s, &params[i].type, true)) {
            return false;
        }
        if (!type_is_fn_param_ok(s, params[i].type.resolved)) {
            diag_set(s->diag, E0370, params[i].type.span.offset,
                     "invalid function type parameter");
            return false;
        }
        ptypes[i] = params[i].type.resolved;
    }
    if (!resolve_type(s, &e->u.lambda.ret_type, true)) {
        return false;
    }
    ret_ty = e->u.lambda.ret_type.resolved;
    if (type_kind(s, ret_ty) != TY_VOID &&
        !type_is_fn_param_ok(s, ret_ty)) {
        diag_set(s->diag, E0370, e->u.lambda.ret_type.span.offset,
                 "invalid function return type");
        return false;
    }
    fnty = intern_fn_type(s, ret_ty, ptypes, nparams);
    if (!lambda_walk_push(&walk)) {
        free(walk.locals);
        free(walk.marks);
        free(walk.caps);
        return false;
    }
    for (i = 0; i < nparams; i++) {
        if (!lambda_walk_declare(&walk, params[i].name)) {
            free(walk.locals);
            free(walk.marks);
            free(walk.caps);
            return false;
        }
    }
    {
        bool ok = lambda_walk_stmt(&walk, e->u.lambda.body);
        lambda_walk_pop(&walk);
        if (!ok) {
            free(walk.locals);
            free(walk.marks);
            free(walk.caps);
            return false;
        }
    }
    total = nparams + walk.ncaps;
    lf = (FunctionDecl *)arena_alloc(s->arena, sizeof(FunctionDecl));
    memset(lf, 0, sizeof(*lf));
    lf->name = synth_ident(s, "lambda", s->lambda_seq++);
    lf->name_offset = e->u.lambda.kw_offset;
    lf->ret_type = e->u.lambda.ret_type;
    lf->ret_type_id = ret_ty;
    lf->nparams = total;
    if (total > 0) {
        lf->params = (Param *)arena_alloc(s->arena, total * sizeof(Param));
        memset(lf->params, 0, total * sizeof(Param));
        for (i = 0; i < nparams; i++) {
            lf->params[i] = params[i];
            lf->params[i].is_fn_param = false;
            lf->params[i].fn_target = NULL;
        }
        for (i = 0; i < walk.ncaps; i++) {
            Param *pm = &lf->params[nparams + i];
            memset(pm, 0, sizeof(*pm));
            pm->name = walk.caps[i].name;
            pm->type.span.offset = walk.caps[i].name.offset;
            pm->type.base_span.offset = walk.caps[i].name.offset;
            pm->type.resolved = walk.caps[i].type;
        }
    }
    lf->body = e->u.lambda.body;
    lf->is_template = false;
    lf->is_extern = false;
    lf->emitted = false;
    lf->result_slot = UINT32_MAX;
    sema_push_function(s, lf);
    if (!sema_check_lambda_body(s, lf)) {
        free(walk.locals);
        free(walk.marks);
        free(walk.caps);
        return false;
    }
    e->u.lambda.lambda_fn_index = lf->index;
    e->u.lambda.fn_type_id = (uint32_t)fnty;
    e->u.lambda.ncap = walk.ncaps;
    if (walk.ncaps > 0) {
        e->u.lambda.cap_names = (Ident *)arena_alloc(
            s->arena, walk.ncaps * sizeof(Ident));
        e->u.lambda.cap_slots = (uint32_t *)arena_alloc(
            s->arena, walk.ncaps * sizeof(uint32_t));
        e->u.lambda.cap_types = (TypeId *)arena_alloc(
            s->arena, walk.ncaps * sizeof(TypeId));
        for (i = 0; i < walk.ncaps; i++) {
            e->u.lambda.cap_names[i] = walk.caps[i].name;
            e->u.lambda.cap_slots[i] = walk.caps[i].slot;
            e->u.lambda.cap_types[i] = walk.caps[i].type;
        }
    }
    free(walk.locals);
    free(walk.marks);
    free(walk.caps);
    set_real(e, fnty);
    *out = make_real(fnty);
    return true;
}

static bool synth(Sema *s, Expr *e, SType *out) {
    if (s->const_mode) {
        switch (e->kind) {
        case EX_CALL:
            diag_set(s->diag, const_error_code(s), e->u.call.callee.offset,
                     "function calls are not allowed in constant initializers");
            return false;
        case EX_FIELD:
        case EX_VARIANT:
        case EX_STRUCT_LIT:
        case EX_BORROW:
        case EX_SPAWN:
        case EX_INDEX:
        case EX_ARRAY_LIT:
        case EX_TRY:
        case EX_MATCH:
        case EX_METHOD_CALL:
        case EX_INTERP:
        case EX_LAMBDA:
            diag_set(s->diag, const_error_code(s), e->span.offset,
                     "expression is not a compile-time constant");
            return false;
        case EX_UNARY:
            if (e->u.unary.op == UNARY_DEREF) {
                diag_set(s->diag, const_error_code(s), e->u.unary.op_offset,
                         "dereference is not a compile-time constant");
                return false;
            }
            break;
        default:
            break;
        }
    }
    switch (e->kind) {
    case EX_INT:
        *out = make_intlit(false, e->u.int_lit.value, e->span.offset);
        return true;
    case EX_FLOAT:
        *out = make_floatlit(e->u.float_lit.text, e->u.float_lit.len, false,
                             e->span.offset);
        return true;
    case EX_BOOL:
        set_real(e, TID_BOOL);
        *out = make_real(TID_BOOL);
        return true;
    case EX_STR:
        set_real(e, TID_STR);
        *out = make_real(TID_STR);
        return true;
    case EX_VAR: {
        TypeId ty;
        uint32_t slot;
        ScopeEntry *ent = lookup_scope_value(s, e->u.var.name);
        if (ent != NULL && ent->cd == NULL) {
            if (s->const_mode) {
                diag_set(s->diag, const_error_code(s), e->u.var.name.offset,
                         "local variable is not a compile-time constant");
                return false;
            }
            ty = ent->type;
            slot = ent->slot;
            if (!sema_defer_check_ref(s, slot, ty,
                                      e->u.var.name.offset)) {
                return false;
            }
            e->local_slot = slot;
            if ((size_t)slot >= s->moved.len) {
                internal_error_fatal("bad local slot");
            }
            if (s->moved.items[slot]) {
                diag_set(s->diag, E0401, e->u.var.name.offset, NULL);
                return false;
            }
            if (has_mut_borrow(s, slot)) {
                diag_set(s->diag, E0402, e->u.var.name.offset, NULL);
                return false;
            }
            set_real(e, ty);
            *out = make_real(ty);
            return true;
        }
        if (ent != NULL && ent->cd != NULL) {
            if (!resolve_const_ref(s, e, ent->cd)) {
                return false;
            }
            *out = make_real(ent->cd->type_id);
            return true;
        }
        {
            ConstDecl *cd = const_lookup(s, e->u.var.name);
            if (cd != NULL) {
                if (!require_visible(s, cd->name_offset, cd->is_pub,
                                     e->u.var.name.offset)) {
                    return false;
                }
                if (!resolve_const_ref(s, e, cd)) {
                    return false;
                }
                *out = make_real(cd->type_id);
                return true;
            }
        }
        {
            GlobalDecl *gd = global_lookup(s, e->u.var.name);
            if (gd != NULL) {
                if (!require_visible(s, gd->name_offset, gd->is_pub,
                                     e->u.var.name.offset)) {
                    return false;
                }
                if (s->const_mode) {
                    diag_set(s->diag, const_error_code(s),
                             e->u.var.name.offset,
                             "global variable is not a compile-time constant");
                    return false;
                }
                if (gd->ref_borrowed || gd->ref_borrowed_mut) {
                    diag_set(s->diag, E0402, e->u.var.name.offset,
                             "global is borrowed by a reference global");
                    return false;
                }
                if (has_mut_borrow(s, global_borrow_slot(gd->index))) {
                    diag_set(s->diag, E0402, e->u.var.name.offset,
                             "global is mutably borrowed");
                    return false;
                }
                e->is_global = true;
                e->global_index = gd->index;
                set_real(e, gd->type_id);
                *out = make_real(gd->type_id);
                return true;
            }
        }
        {
            BuiltinId fbid = BI_COUNT;
            if (builtin_lookup(s, e->u.var.name, &fbid)) {
                diag_set(s->diag, E0316, e->u.var.name.offset, NULL);
                return false;
            }
        }
        {
            FunctionDecl *target = function_lookup(s, e->u.var.name);
            if (target != NULL) {
                TypeId ptypes[AEGIR_MAX_PARAMS];
                TypeId fnty;
                size_t pi;
                if (!require_visible(s, target->name_offset, target->is_pub,
                                     e->u.var.name.offset)) {
                    return false;
                }
                if (target->is_extern || target->is_export ||
                    target->is_drop || target->is_template ||
                    target->is_prototype || target->body == NULL ||
                    target->origin != NULL) {
                    diag_set(s->diag, E0410, e->u.var.name.offset,
                             "function cannot be used as a value");
                    return false;
                }
                if (target->nparams > AEGIR_MAX_PARAMS) {
                    diag_set(s->diag, E0410, e->u.var.name.offset,
                             "function cannot be used as a value");
                    return false;
                }
                for (pi = 0; pi < target->nparams; pi++) {
                    TypeId pt = target->params[pi].type.resolved;
                    if (!type_is_fn_param_ok(s, pt)) {
                        diag_set(s->diag, E0410, e->u.var.name.offset,
                                 "function parameter type is not allowed in a function value");
                        return false;
                    }
                    ptypes[pi] = pt;
                }
                if (type_kind(s, target->ret_type_id) != TY_VOID &&
                    !type_is_fn_param_ok(s, target->ret_type_id)) {
                    diag_set(s->diag, E0410, e->u.var.name.offset,
                             "function return type is not allowed in a function value");
                    return false;
                }
                fnty = intern_fn_type(s, target->ret_type_id, ptypes,
                                      target->nparams);
                e->is_fn_ref = true;
                e->fn_ref_target = target->index;
                set_real(e, fnty);
                *out = make_real(fnty);
                return true;
            }
        }
        if (function_name_any(s, e->u.var.name)) {
            diag_set(s->diag, E0410, e->u.var.name.offset,
                     "function cannot be used as a value");
            return false;
        }
        diag_set(s->diag, E0301, e->u.var.name.offset, NULL);
        return false;
    }
    case EX_CALL:
        return synth_call(s, e, out);
    case EX_FIELD:
        return synth_field(s, e, out);
    case EX_BORROW:
        return synth_borrow(s, e, out);
    case EX_VARIANT:
        return synth_variant(s, e, out);
    case EX_STRUCT_LIT:
        return synth_struct_lit(s, e, out);
    case EX_CAST:
        return synth_cast(s, e, out);
    case EX_UNARY:
        return synth_unary(s, e, out);
    case EX_CHAIN:
        return synth_chain(s, e, out);
    case EX_SPAWN:
        return synth_spawn(s, e, out);
    case EX_GROUP: {
        SType in;
        if (!synth(s, e->u.group.inner, &in)) {
            return false;
        }
        if (in.kind == SK_REAL) {
            set_real(e, in.type);
        }
        *out = in;
        return true;
    }
    case EX_INDEX: {
        SType base_st;
        TypeId elem;
        TypeKind bk;
        if (!synth(s, e->u.index.base, &base_st)) {
            return false;
        }
        if (base_st.kind != SK_REAL) {
            diag_set(s->diag, E0344, e->u.index.bracket_offset,
                     "indexing requires an array, slice, or str value");
            return false;
        }
        bk = type_kind(s, base_st.type);
        if (bk != TY_ARRAY && bk != TY_STR &&
            bk != TY_SLICE_SHARED && bk != TY_SLICE_MUT) {
            diag_set(s->diag, E0344, e->u.index.bracket_offset,
                     "indexing requires an array, slice, or str value");
            return false;
        }
        if (!check_expr(s, e->u.index.index, TID_I64, E0344, SIZE_MAX)) {
            return false;
        }
        if (bk == TY_STR) {
            e->index_is_str = true;
            set_real(e, TID_I32);
            *out = make_real(TID_I32);
            return true;
        }
        elem = type_def(s, base_st.type)->base;
        if (type_contains_mut_ref(s, elem)) {
            uint32_t holder;
            if (expr_ref_holder_slot(s, e->u.index.base, &holder) &&
                has_borrow_any(s, holder)) {
                diag_set(s->diag, E0402,
                         e->u.index.base->span.offset, NULL);
                return false;
            }
        }
        e->array_type = (uint32_t)base_st.type;
        if (bk == TY_SLICE_SHARED || bk == TY_SLICE_MUT) {
            e->index_is_slice = true;
        }
        set_real(e, elem);
        *out = make_real(elem);
        return true;
    }
    case EX_SLICE:
        return synth_slice(s, e, out);
    case EX_ARRAY_LIT:
        diag_set(s->diag, E0344, e->u.array_lit.lbracket_offset,
                 "array literal requires an array type context");
        return false;
    case EX_TRY:
        return synth_try(s, e, out);
    case EX_LAMBDA:
        return synth_lambda(s, e, out);
    case EX_METHOD_CALL:
        return synth_method_call(s, e, out);
    case EX_MATCH:
        return check_match_expr(s, e, TID_INVALID, out);
    case EX_INTERP: {
        size_t i;
        for (i = 0; i < e->u.interp.nparts; i++) {
            InterpPart *part = &e->u.interp.parts[i];
            Expr *pe;
            SType st;
            TypeId actual = TID_INVALID;
            if (!part->is_expr) {
                continue;
            }
            pe = part->expr;
            if (!synth(s, pe, &st)) {
                return false;
            }
            if (st.kind == SK_INTLIT || st.kind == SK_UNTYPED) {
                if (!check_expr(s, pe, TID_I32, E0306, SIZE_MAX)) {
                    return false;
                }
                actual = pe->resolved_type;
            } else if (st.kind == SK_FLOATLIT ||
                       st.kind == SK_UNTYPED_FLOAT) {
                if (!check_expr(s, pe, TID_F64, E0306, SIZE_MAX)) {
                    return false;
                }
                actual = pe->resolved_type;
            } else if (st.kind == SK_REAL) {
                TypeKind tk = type_kind(s, st.type);
                if (!(tk == TY_STR || tk == TY_BOOL ||
                      typekind_is_integer(tk) ||
                      typekind_is_float(tk))) {
                    diag_set(s->diag, E0306, pe->span.offset,
                             "interpolation requires a str, bool, integer, or float value");
                    return false;
                }
                actual = st.type;
            } else {
                diag_set(s->diag, E0306, pe->span.offset,
                         "interpolation requires a str, bool, integer, or float value");
                return false;
            }
            if (!validate_interp_format(s, actual, &part->fmt)) {
                return false;
            }
            if (st.kind == SK_REAL && !consume_value(s, pe)) {
                return false;
            }
        }
        set_real(e, TID_STR);
        *out = make_real(TID_STR);
        return true;
    }
    }
    internal_error_fatal("unknown expression kind");
    return false;
}

static uint64_t const_mask(TypeId t) {
    return (t == TID_I32 || t == TID_U32) ? UINT64_C(0xFFFFFFFF) : UINT64_MAX;
}

static bool const_signed(TypeId t) {
    return t == TID_I32 || t == TID_I64;
}

static uint64_t const_i64_bits(int64_t v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static int64_t const_bits_i64(uint64_t bits) {
    int64_t v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static int64_t const_signed_value(TypeId t, uint64_t bits) {
    if (t == TID_I32) {
        uint32_t u = (uint32_t)(bits & UINT64_C(0xFFFFFFFF));
        int32_t s;
        memcpy(&s, &u, sizeof(s));
        return (int64_t)s;
    }
    return const_bits_i64(bits);
}

static uint64_t const_unsigned_value(TypeId t, uint64_t bits) {
    return bits & const_mask(t);
}

static void const_set_int(ConstValue *out, TypeId t, uint64_t bits) {
    out->kind = CONST_INT;
    out->type = t;
    out->bits = bits & const_mask(t);
    out->b = false;
    out->str = NULL;
    out->str_len = 0;
}

static void const_set_bool(ConstValue *out, bool value) {
    out->kind = CONST_BOOL;
    out->type = TID_BOOL;
    out->bits = 0;
    out->b = value;
    out->str = NULL;
    out->str_len = 0;
}

static bool checked_add_i64(int64_t a, int64_t b, int64_t *out) {
    if (b > 0 && a > INT64_MAX - b) {
        return false;
    }
    if (b < 0 && a < INT64_MIN - b) {
        return false;
    }
    *out = a + b;
    return true;
}

static bool checked_sub_i64(int64_t a, int64_t b, int64_t *out) {
    if (b < 0 && a > INT64_MAX + b) {
        return false;
    }
    if (b > 0 && a < INT64_MIN + b) {
        return false;
    }
    *out = a - b;
    return true;
}

static bool checked_mul_i64(int64_t a, int64_t b, int64_t *out) {
    bool neg;
    uint64_t ua;
    uint64_t ub;
    uint64_t limit;
    uint64_t um;
    if (a == 0 || b == 0) {
        *out = 0;
        return true;
    }
    neg = (a < 0) != (b < 0);
    ua = a < 0 ? (uint64_t)(-(a + 1)) + 1u : (uint64_t)a;
    ub = b < 0 ? (uint64_t)(-(b + 1)) + 1u : (uint64_t)b;
    limit = neg ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
    if (ub > limit / ua) {
        return false;
    }
    um = ua * ub;
    if (neg) {
        if (um == (uint64_t)INT64_MAX + 1u) {
            *out = INT64_MIN;
        } else {
            *out = -(int64_t)um;
        }
    } else {
        *out = (int64_t)um;
    }
    return true;
}

static bool const_eval_binary(Sema *s, BinOp op, size_t off,
                              const ConstValue *a, const ConstValue *b,
                              ConstValue *out) {
    uint64_t mask;
    TypeId t;
    memset(out, 0, sizeof(*out));
    if (op == BIN_AND || op == BIN_OR) {
        if (a->kind != CONST_BOOL || b->kind != CONST_BOOL) {
            diag_set(s->diag, const_error_code(s), off,
                     "invalid constant logical operation");
            return false;
        }
        if (op == BIN_AND) {
            const_set_bool(out, a->b && b->b);
        } else {
            const_set_bool(out, a->b || b->b);
        }
        return true;
    }
    if (op == BIN_EQ || op == BIN_NE || op == BIN_LT || op == BIN_LE ||
        op == BIN_GT || op == BIN_GE) {
        if (a->kind == CONST_BOOL && b->kind == CONST_BOOL &&
            (op == BIN_EQ || op == BIN_NE)) {
            bool eq = a->b == b->b;
            const_set_bool(out, op == BIN_EQ ? eq : !eq);
            return true;
        }
        if (a->kind == CONST_STR && b->kind == CONST_STR) {
            size_t n = a->str_len < b->str_len ? a->str_len : b->str_len;
            size_t i;
            int cmp = 0;
            for (i = 0; i < n; i++) {
                uint8_t ac = a->str != NULL ? a->str[i] : 0;
                uint8_t bc = b->str != NULL ? b->str[i] : 0;
                if (ac != bc) {
                    cmp = ac < bc ? -1 : 1;
                    break;
                }
            }
            if (cmp == 0) {
                cmp = a->str_len < b->str_len ? -1
                      : a->str_len > b->str_len ? 1 : 0;
            }
            switch (op) {
            case BIN_EQ: const_set_bool(out, cmp == 0); break;
            case BIN_NE: const_set_bool(out, cmp != 0); break;
            case BIN_LT: const_set_bool(out, cmp < 0); break;
            case BIN_LE: const_set_bool(out, cmp <= 0); break;
            case BIN_GT: const_set_bool(out, cmp > 0); break;
            default: const_set_bool(out, cmp >= 0); break;
            }
            return true;
        }
        if (a->kind != CONST_INT || b->kind != CONST_INT) {
            diag_set(s->diag, const_error_code(s), off,
                     "invalid constant comparison");
            return false;
        }
        if (const_signed(a->type)) {
            int64_t x = const_signed_value(a->type, a->bits);
            int64_t y = const_signed_value(b->type, b->bits);
            switch (op) {
            case BIN_EQ: const_set_bool(out, x == y); break;
            case BIN_NE: const_set_bool(out, x != y); break;
            case BIN_LT: const_set_bool(out, x < y); break;
            case BIN_LE: const_set_bool(out, x <= y); break;
            case BIN_GT: const_set_bool(out, x > y); break;
            default: const_set_bool(out, x >= y); break;
            }
        } else {
            uint64_t x = const_unsigned_value(a->type, a->bits);
            uint64_t y = const_unsigned_value(b->type, b->bits);
            switch (op) {
            case BIN_EQ: const_set_bool(out, x == y); break;
            case BIN_NE: const_set_bool(out, x != y); break;
            case BIN_LT: const_set_bool(out, x < y); break;
            case BIN_LE: const_set_bool(out, x <= y); break;
            case BIN_GT: const_set_bool(out, x > y); break;
            default: const_set_bool(out, x >= y); break;
            }
        }
        return true;
    }
    if (a->kind != CONST_INT || b->kind != CONST_INT) {
        diag_set(s->diag, const_error_code(s), off,
                 "invalid constant arithmetic operation");
        return false;
    }
    t = a->type;
    mask = const_mask(t);
    if (op == BIN_BITAND || op == BIN_BITOR || op == BIN_BITXOR) {
        uint64_t x = a->bits & mask;
        uint64_t y = b->bits & mask;
        uint64_t r = 0;
        if (op == BIN_BITAND) {
            r = x & y;
        } else if (op == BIN_BITOR) {
            r = x | y;
        } else {
            r = x ^ y;
        }
        const_set_int(out, t, r);
        return true;
    }
    if (op == BIN_SHL || op == BIN_SHR) {
        unsigned width = (t == TID_I32 || t == TID_U32) ? 32u : 64u;
        uint64_t count;
        if (const_signed(t)) {
            int64_t k = const_signed_value(t, b->bits);
            if (k < 0 || k >= (int64_t)width) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant shift count out of range");
                return false;
            }
            count = (uint64_t)k;
        } else {
            count = b->bits & mask;
            if (count >= (uint64_t)width) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant shift count out of range");
                return false;
            }
        }
        if (op == BIN_SHL) {
            const_set_int(out, t, (a->bits << count) & mask);
            return true;
        }
        if (const_signed(t)) {
            int64_t x = const_signed_value(t, a->bits);
            uint64_t rbits;
            if (x >= 0) {
                rbits = ((uint64_t)x >> count) & mask;
            } else {
                uint64_t mag = (uint64_t)(-(x + 1)) + 1u;
                uint64_t shifted = mag >> count;
                if (count > 0 &&
                    (mag & ((UINT64_C(1) << count) - 1u)) != 0) {
                    shifted += 1u;
                }
                rbits = (UINT64_C(0) - shifted) & mask;
            }
            const_set_int(out, t, rbits);
            return true;
        }
        const_set_int(out, t, ((a->bits & mask) >> count) & mask);
        return true;
    }
    if (const_signed(t)) {
        int64_t x = const_signed_value(t, a->bits);
        int64_t y = const_signed_value(t, b->bits);
        int64_t lo = (t == TID_I32) ? (int64_t)INT32_MIN : INT64_MIN;
        int64_t hi = (t == TID_I32) ? (int64_t)INT32_MAX : INT64_MAX;
        int64_t r = 0;
        switch (op) {
        case BIN_ADD:
            if (t == TID_I32) {
                r = x + y;
                if (r < lo || r > hi) {
                    diag_set(s->diag, const_error_code(s), off,
                             "constant expression overflows");
                    return false;
                }
            } else if (!checked_add_i64(x, y, &r)) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant expression overflows");
                return false;
            }
            break;
        case BIN_SUB:
            if (t == TID_I32) {
                r = x - y;
                if (r < lo || r > hi) {
                    diag_set(s->diag, const_error_code(s), off,
                             "constant expression overflows");
                    return false;
                }
            } else if (!checked_sub_i64(x, y, &r)) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant expression overflows");
                return false;
            }
            break;
        case BIN_MUL:
            if (t == TID_I32) {
                r = x * y;
                if (r < lo || r > hi) {
                    diag_set(s->diag, const_error_code(s), off,
                             "constant expression overflows");
                    return false;
                }
            } else if (!checked_mul_i64(x, y, &r)) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant expression overflows");
                return false;
            }
            break;
        case BIN_DIV:
            if (y == 0) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant division by zero");
                return false;
            }
            if (x == lo && y == -1) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant expression overflows");
                return false;
            }
            r = x / y;
            break;
        case BIN_MOD:
            if (y == 0) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant modulo by zero");
                return false;
            }
            if (x == lo && y == -1) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant expression overflows");
                return false;
            }
            r = x % y;
            break;
        default:
            internal_error_fatal("invalid constant binary operator");
            return false;
        }
        const_set_int(out, t, const_i64_bits(r));
        return true;
    }
    {
        uint64_t x = a->bits & mask;
        uint64_t y = b->bits & mask;
        uint64_t r;
        switch (op) {
        case BIN_ADD: r = x + y; break;
        case BIN_SUB: r = x - y; break;
        case BIN_MUL: r = x * y; break;
        case BIN_DIV:
            if (y == 0) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant division by zero");
                return false;
            }
            r = x / y;
            break;
        case BIN_MOD:
            if (y == 0) {
                diag_set(s->diag, const_error_code(s), off,
                         "constant modulo by zero");
                return false;
            }
            r = x % y;
            break;
        default:
            internal_error_fatal("invalid constant binary operator");
            return false;
        }
        const_set_int(out, t, r);
        return true;
    }
}

static bool const_eval_expr(Sema *s, const Expr *e, ConstValue *out) {
    memset(out, 0, sizeof(*out));
    if (e->has_int_const) {
        TypeId t = e->resolved_type;
        uint64_t bits;
        if (const_signed(t)) {
            if (e->int_const_neg) {
                if (e->int_const_mag == (uint64_t)INT64_MAX + 1u) {
                    bits = (uint64_t)INT64_MAX + 1u;
                } else {
                    bits = const_i64_bits(-(int64_t)e->int_const_mag);
                }
            } else {
                bits = const_i64_bits((int64_t)e->int_const_mag);
            }
        } else {
            bits = e->int_const_mag;
        }
        const_set_int(out, t, bits);
        return true;
    }
    switch (e->kind) {
    case EX_INT:
        const_set_int(out, e->resolved_type, e->u.int_lit.value);
        return true;
    case EX_BOOL:
        const_set_bool(out, e->u.bool_lit.value);
        return true;
    case EX_STR:
        out->kind = CONST_STR;
        out->type = TID_STR;
        out->str = e->u.str_lit.data;
        out->str_len = e->u.str_lit.len;
        return true;
    case EX_VAR:
        if (!e->is_const) {
            diag_set(s->diag, const_error_code(s), e->u.var.name.offset,
                     "expression is not a compile-time constant");
            return false;
        }
        if (e->const_kind == CONST_BOOL) {
            const_set_bool(out, e->const_bool);
            return true;
        }
        if (e->const_kind == CONST_STR) {
            out->kind = CONST_STR;
            out->type = TID_STR;
            out->str = e->const_str_data;
            out->str_len = e->const_str_len;
            return true;
        }
        diag_set(s->diag, const_error_code(s), e->u.var.name.offset,
                 "expression is not a compile-time constant");
        return false;
    case EX_GROUP:
        return const_eval_expr(s, e->u.group.inner, out);
    case EX_UNARY: {
        ConstValue in;
        TypeId t = e->resolved_type;
        if (!const_eval_expr(s, e->u.unary.operand, &in)) {
            return false;
        }
        if (e->u.unary.op == UNARY_NEG) {
            int64_t x = const_signed_value(t, in.bits);
            int64_t lo = (t == TID_I32) ? (int64_t)INT32_MIN : INT64_MIN;
            if (x == lo) {
                diag_set(s->diag, const_error_code(s), e->u.unary.op_offset,
                         "constant expression overflows");
                return false;
            }
            const_set_int(out, t, const_i64_bits(-x));
            return true;
        }
        if (e->u.unary.op == UNARY_NOT) {
            const_set_bool(out, !in.b);
            return true;
        }
        if (e->u.unary.op == UNARY_BITNOT) {
            const_set_int(out, t, ~in.bits);
            return true;
        }
        diag_set(s->diag, const_error_code(s), e->u.unary.op_offset,
                 "expression is not a compile-time constant");
        return false;
    }
    case EX_CHAIN: {
        ConstValue cur;
        size_t i;
        bool logical;
        if (!const_eval_expr(s, e->u.chain.first, &cur)) {
            return false;
        }
        logical = e->u.chain.count > 0 &&
                  (e->u.chain.ops[0].op == BIN_AND ||
                   e->u.chain.ops[0].op == BIN_OR);
        for (i = 0; i < e->u.chain.count; i++) {
            BinOp op = e->u.chain.ops[i].op;
            size_t off = e->u.chain.ops[i].offset;
            ConstValue rhs;
            ConstValue next;
            if (logical) {
                if (op == BIN_AND && cur.kind == CONST_BOOL && !cur.b) {
                    *out = cur;
                    return true;
                }
                if (op == BIN_OR && cur.kind == CONST_BOOL && cur.b) {
                    *out = cur;
                    return true;
                }
            }
            if (!const_eval_expr(s, e->u.chain.rest[i], &rhs)) {
                return false;
            }
            if (!const_eval_binary(s, op, off, &cur, &rhs, &next)) {
                return false;
            }
            cur = next;
        }
        *out = cur;
        return true;
    }
    case EX_CAST: {
        ConstValue in;
        TypeId dst = e->u.cast.type.resolved;
        uint64_t raw;
        if (!const_eval_expr(s, e->u.cast.operand, &in)) {
            return false;
        }
        if (in.kind == CONST_BOOL) {
            raw = in.b ? 1u : 0u;
        } else if (in.kind == CONST_INT) {
            if (const_signed(in.type)) {
                raw = const_i64_bits(const_signed_value(in.type, in.bits));
            } else {
                raw = const_unsigned_value(in.type, in.bits);
            }
        } else {
            diag_set(s->diag, const_error_code(s), e->u.cast.as_offset,
                     "invalid constant cast");
            return false;
        }
        const_set_int(out, dst, raw);
        return true;
    }
    default:
        diag_set(s->diag, const_error_code(s), e->span.offset,
                 "expression is not a compile-time constant");
        return false;
    }
}

static void const_store_decl(ConstDecl *cd, const ConstValue *v) {
    cd->value_kind = v->kind;
    cd->type_id = v->type;
    if (v->kind == CONST_INT) {
        if (const_signed(v->type)) {
            int64_t x = const_signed_value(v->type, v->bits);
            if (x < 0) {
                cd->int_neg = true;
                cd->int_mag = (uint64_t)(-(x + 1)) + 1u;
            } else {
                cd->int_neg = false;
                cd->int_mag = (uint64_t)x;
            }
        } else {
            cd->int_neg = false;
            cd->int_mag = const_unsigned_value(v->type, v->bits);
        }
    } else if (v->kind == CONST_BOOL) {
        cd->bool_value = v->b;
    } else {
        cd->str_data = v->str;
        cd->str_len = v->str_len;
    }
}

static bool eval_const_decl(Sema *s, ConstDecl *cd) {
    ConstValue val;
    bool old_mode;
    if (cd->eval_state == 2) {
        return true;
    }
    if (cd->eval_state == 1) {
        diag_set(s->diag, E0352, cd->name_offset,
                 "cyclic constant declaration");
        return false;
    }
    if (s->const_depth >= 256u) {
        diag_set(s->diag, E0352, cd->name_offset,
                 "constant dependency depth exceeded");
        return false;
    }
    cd->eval_state = 1;
    old_mode = s->const_mode;
    {
        size_t saved_mod = s->cur_mod;
        sema_set_mod(s, cd->name_offset);
        s->const_mode = true;
        s->const_depth++;
        if (!check_expr(s, cd->init, cd->type_id, E0304, SIZE_MAX) ||
            !const_eval_expr(s, cd->init, &val)) {
            s->const_depth--;
            s->const_mode = old_mode;
            cd->eval_state = 0;
            s->cur_mod = saved_mod;
            return false;
        }
        s->const_depth--;
        s->const_mode = old_mode;
        s->cur_mod = saved_mod;
    }
    const_store_decl(cd, &val);
    cd->eval_state = 2;
    return true;
}

static bool resolve_const_ref(Sema *s, Expr *e, ConstDecl *cd) {
    if (cd->eval_state == 1) {
        diag_set(s->diag, E0352, e->u.var.name.offset,
                 "cyclic constant declaration");
        return false;
    }
    if (cd->eval_state == 0 && !eval_const_decl(s, cd)) {
        return false;
    }
    if (cd->eval_state != 2) {
        diag_set(s->diag, E0352, e->u.var.name.offset,
                 "constant is not available");
        return false;
    }
    e->is_const = true;
    e->const_ref = cd;
    e->const_kind = cd->value_kind;
    e->resolved_type = cd->type_id;
    if (cd->value_kind == CONST_INT) {
        e->has_int_const = true;
        e->int_const_neg = cd->int_neg;
        e->int_const_mag = cd->int_mag;
    } else if (cd->value_kind == CONST_BOOL) {
        e->const_bool = cd->bool_value;
    } else {
        e->const_str_data = cd->str_data;
        e->const_str_len = cd->str_len;
    }
    return true;
}

static bool const_pass(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nconsts; i++) {
        ConstDecl *cd = s->prog->consts[i];
        TypeKind k;
        sema_set_mod(s, cd->name_offset);
        if (!resolve_type(s, &cd->type, false)) {
            return false;
        }
        k = type_kind(s, cd->type.resolved);
        if (k == TY_VOID) {
            diag_set(s->diag, E0319, cd->type.span.offset, NULL);
            return false;
        }
        if (!(k == TY_BOOL || typekind_is_integer(k) || k == TY_STR)) {
            diag_set(s->diag, E0352, cd->type.span.offset,
                     "constant type must be bool, integer, or str");
            return false;
        }
        cd->type_id = cd->type.resolved;
        if (top_decl_conflict(s, cd->name, cd->name_offset, TD_CONST,
                              false)) {
            diag_set(s->diag, E0302, cd->name_offset, NULL);
            return false;
        }
    }
    for (i = 0; i < s->prog->nconsts; i++) {
        if (!eval_const_decl(s, s->prog->consts[i])) {
            return false;
        }
    }
    return true;
}

static bool guarantees_return(const Stmt *st) {
    size_t i;
    switch (st->kind) {
    case ST_RETURN:
        return true;
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            if (guarantees_return(st->u.block.items[i])) {
                return true;
            }
        }
        return false;
    case ST_IF:
        if (st->u.if_s.then_stmt == NULL ||
            st->u.if_s.else_stmt == NULL) {
            return false;
        }
        return guarantees_return(st->u.if_s.then_stmt) &&
               guarantees_return(st->u.if_s.else_stmt);
    case ST_MATCH:
        if (st->u.match_s.narms == 0) {
            return false;
        }
        for (i = 0; i < st->u.match_s.narms; i++) {
            if (!guarantees_return(st->u.match_s.arms[i].body)) {
                return false;
            }
        }
        return true;
    case ST_UNCHECKED:
        return guarantees_return(st->u.unchecked_s.body);
    case ST_LABEL:
        return guarantees_return(st->u.label_s.body);
    case ST_THROW:
        return true;
    case ST_TRY:
        return guarantees_return(st->u.try_s.body) &&
               guarantees_return(st->u.try_s.catch_body);
    case ST_SCOPE:
        return guarantees_return(st->u.scope_s.body);
    case ST_SELECT: {
        if (st->u.select_s.narms == 0) {
            return false;
        }
        for (i = 0; i < st->u.select_s.narms; i++) {
            if (!guarantees_return(st->u.select_s.arms[i].body)) {
                return false;
            }
        }
        return true;
    }
    default:
        return false;
    }
}

static bool check_stmt(Sema *s, Stmt *st);

static Ident synth_ident(Sema *s, const char *prefix, size_t index) {
    size_t plen = strlen(prefix);
    char buf[64];
    size_t n;
    Ident id;
    int w;
    w = snprintf(buf, sizeof(buf), "$%s%zu", prefix, index);
    if (w < 0 || (size_t)w >= sizeof(buf)) {
        internal_error_fatal("contract synthetic name overflow");
    }
    n = (size_t)w;
    {
        char *data = (char *)arena_alloc(s->arena, n + 1u);
        memcpy(data, buf, n + 1u);
        id.data = data;
        id.len = n;
        id.offset = 0;
    }
    (void)plen;
    return id;
}

static bool contract_type_ok(Sema *s, TypeId t) {
    return t == TID_BOOL || type_is_integer_id(s, t);
}

static bool contract_prewalk(Sema *s, FunctionDecl *fn, Expr *e,
                             bool function_clause, bool is_ensures) {
    size_t pi;
    switch (e->kind) {
    case EX_INT:
    case EX_BOOL:
        return true;
    case EX_GROUP:
        return contract_prewalk(s, fn, e->u.group.inner, function_clause,
                                is_ensures);
    case EX_VAR: {
        if (function_clause && ident_eq_cstr(e->u.var.name, "result", 6)) {
            if (!is_ensures) {
                diag_set(s->diag, E0333, e->span.offset,
                         "result is only available in ensures");
                return false;
            }
            if (fn->ret_type_id == TID_VOID ||
                !contract_type_ok(s, fn->ret_type_id)) {
                diag_set(s->diag, E0333, e->span.offset,
                         "result requires a bool or integer return type");
                return false;
            }
            if (fn->result_slot == UINT32_MAX) {
                fn->result_slot = alloc_slot(s, fn->ret_type_id);
                fn->uses_result = true;
            }
            {
                Ident rid = synth_ident(s, "result", 0);
                if (scope_find_current(s, rid) == NULL) {
                    scope_add(s, &s->scopes[s->scope_count - 1], rid,
                              fn->ret_type_id, fn->result_slot);
                }
                e->u.var.name = rid;
            }
            return true;
        }
        {
            ScopeEntry *ent = lookup_scope_value(s, e->u.var.name);
            if (ent != NULL && ent->cd == NULL) {
                if (!contract_type_ok(s, ent->type)) {
                    diag_set(s->diag, E0333, e->span.offset,
                             "contract expressions support only bool and integer values");
                    return false;
                }
                return true;
            }
            if (ent != NULL && ent->cd != NULL) {
                if (!contract_type_ok(s, ent->cd->type_id)) {
                    diag_set(s->diag, E0333, e->span.offset,
                             "contract expressions support only bool and integer values");
                    return false;
                }
                return true;
            }
        }
        {
            ConstDecl *cd = const_lookup(s, e->u.var.name);
            if (cd != NULL) {
                if (!require_visible(s, cd->name_offset, cd->is_pub,
                                     e->u.var.name.offset)) {
                    return false;
                }
                if (!contract_type_ok(s, cd->type_id)) {
                    diag_set(s->diag, E0333, e->span.offset,
                             "contract expressions support only bool and integer values");
                    return false;
                }
                return true;
            }
        }
        if (global_lookup(s, e->u.var.name) != NULL) {
            GlobalDecl *gd_vis = global_lookup(s, e->u.var.name);
            if (!require_visible(s, gd_vis->name_offset, gd_vis->is_pub,
                                 e->u.var.name.offset)) {
                return false;
            }
            diag_set(s->diag, E0333, e->span.offset,
                     "contract expressions cannot reference mutable globals");
            return false;
        }
        if (function_clause && fn != NULL) {
            for (pi = 0; pi < fn->nparams; pi++) {
                if (ident_eq(fn->params[pi].name, e->u.var.name)) {
                    diag_set(s->diag, E0333, e->span.offset,
                             "contract expression is outside contract scope");
                    return false;
                }
            }
        }
        diag_set(s->diag, E0333, e->span.offset,
                 "contract expression references an unknown name");
        return false;
    }
    case EX_CALL: {
        if (!function_clause || !is_ensures || fn == NULL ||
            !ident_eq_cstr(e->u.call.callee, "old", 3) ||
            e->u.call.nargs != 1 ||
            e->u.call.args[0]->kind != EX_VAR) {
            diag_set(s->diag, E0333, e->u.call.callee.offset,
                     "contract expressions support only old(param) in ensures");
            return false;
        }
        {
            Ident pname = e->u.call.args[0]->u.var.name;
            size_t idx;
            bool found = false;
            for (idx = 0; idx < fn->nparams; idx++) {
                if (ident_eq(fn->params[idx].name, pname)) {
                    TypeId pty = fn->params[idx].type.resolved;
                    uint32_t oslot;
                    Ident sid;
                    if (!contract_type_ok(s, pty)) {
                        diag_set(s->diag, E0333,
                                 e->u.call.args[0]->span.offset,
                                 "old() requires a bool or integer parameter");
                        return false;
                    }
                    if (fn->old_slots == NULL) {
                        diag_set(s->diag, E0333, e->span.offset,
                                 "old() is unavailable");
                        return false;
                    }
                    if (fn->old_slots[idx] == UINT32_MAX) {
                        oslot = alloc_slot(s, pty);
                        fn->old_slots[idx] = oslot;
                    }
                    sid = synth_ident(s, "old", idx);
                    if (scope_find_current(s, sid) == NULL) {
                        scope_add(s, &s->scopes[s->scope_count - 1], sid,
                                  pty, fn->old_slots[idx]);
                    }
                    e->kind = EX_VAR;
                    memset(&e->u.var, 0, sizeof(e->u.var));
                    e->u.var.name = sid;
                    found = true;
                    break;
                }
            }
            if (!found) {
                diag_set(s->diag, E0333,
                         e->u.call.args[0]->span.offset,
                         "old() requires a parameter name");
                return false;
            }
            return true;
        }
    }
    case EX_UNARY:
        if (e->u.unary.op == UNARY_DEREF) {
            diag_set(s->diag, E0333, e->u.unary.op_offset,
                     "dereference is not supported in contract expressions");
            return false;
        }
        return contract_prewalk(s, fn, e->u.unary.operand, function_clause,
                                is_ensures);
    case EX_CHAIN: {
        size_t i;
        if (!contract_prewalk(s, fn, e->u.chain.first, function_clause,
                              is_ensures)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!contract_prewalk(s, fn, e->u.chain.rest[i],
                                  function_clause, is_ensures)) {
                return false;
            }
        }
        return true;
    }
    default:
        diag_set(s->diag, E0333, e->span.offset,
                 "expression is not supported in contract clauses");
        return false;
    }
}

static bool contract_postwalk(Sema *s, const Expr *e) {
    switch (e->kind) {
    case EX_INT:
    case EX_BOOL:
    case EX_VAR:
    case EX_CALL:
        break;
    case EX_GROUP:
        if (!contract_postwalk(s, e->u.group.inner)) {
            return false;
        }
        break;
    case EX_UNARY:
        if (!contract_postwalk(s, e->u.unary.operand)) {
            return false;
        }
        break;
    case EX_CHAIN: {
        size_t i;
        if (!contract_postwalk(s, e->u.chain.first)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!contract_postwalk(s, e->u.chain.rest[i])) {
                return false;
            }
        }
        break;
    }
    default:
        return false;
    }
    if (e->resolved_type != TID_INVALID &&
        !contract_type_ok(s, e->resolved_type)) {
        diag_set(s->diag, E0333, e->span.offset,
                 "contract expressions support only bool and integer values");
        return false;
    }
    return true;
}

static bool check_contract_clause(Sema *s, ContractClause *cl,
                                  bool function_clause, bool is_ensures) {
    FunctionDecl *fn = function_clause ? s->cur_fn : NULL;
    bool ok;
    if (function_clause) {
        push_scope(s);
    }
    s->contract_mode = true;
    s->contract_ensures = is_ensures;
    ok = contract_prewalk(s, fn, cl->expr, function_clause, is_ensures);
    if (ok) {
        if (cl->kind == CONTRACT_DECREASES) {
            SType st;
            if (!synth(s, cl->expr, &st)) {
                ok = false;
            } else if (st.kind == SK_INTLIT || st.kind == SK_UNTYPED) {
                ok = check_expr(s, cl->expr, TID_I32, E0333, SIZE_MAX);
            } else if (st.kind == SK_REAL &&
                       type_is_integer_id(s, st.type)) {
                set_real(cl->expr, st.type);
                ok = true;
            } else {
                diag_set(s->diag, E0333, cl->expr->span.offset,
                         "decreases requires an integer expression");
                ok = false;
            }
        } else {
            ok = check_expr(s, cl->expr, TID_BOOL, E0333, SIZE_MAX);
        }
    }
    if (ok) {
        ok = contract_postwalk(s, cl->expr);
    }
    if (!ok && s->diag->code != DIAG_NONE && s->diag->code != E0333) {
        s->diag->code = E0333;
        snprintf(s->diag->detail, sizeof(s->diag->detail), "%s",
                 "invalid contract expression");
    }
    s->contract_mode = false;
    if (function_clause) {
        pop_scope(s);
    }
    return ok;
}

static bool sema_has_goto_or_label(const Stmt *st) {
    size_t i;
    if (st == NULL) {
        return false;
    }
    switch (st->kind) {
    case ST_GOTO:
    case ST_LABEL:
        return true;
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            if (sema_has_goto_or_label(st->u.block.items[i])) {
                return true;
            }
        }
        return false;
    case ST_IF:
        return sema_has_goto_or_label(st->u.if_s.then_stmt) ||
               sema_has_goto_or_label(st->u.if_s.else_stmt);
    case ST_WHILE:
        return sema_has_goto_or_label(st->u.while_s.body);
    case ST_FOR:
        return sema_has_goto_or_label(st->u.for_s.body);
    case ST_LOOP:
        return sema_has_goto_or_label(st->u.loop_s.body);
    case ST_DO_WHILE:
        return sema_has_goto_or_label(st->u.do_s.body);
    case ST_MATCH:
        for (i = 0; i < st->u.match_s.narms; i++) {
            if (sema_has_goto_or_label(st->u.match_s.arms[i].body)) {
                return true;
            }
        }
        return false;
    case ST_UNCHECKED:
        return sema_has_goto_or_label(st->u.unchecked_s.body);
    case ST_DEFER:
        return sema_has_goto_or_label(st->u.defer_s.body);
    case ST_TRY:
        return sema_has_goto_or_label(st->u.try_s.body) ||
               sema_has_goto_or_label(st->u.try_s.catch_body);
    case ST_SCOPE:
        return sema_has_goto_or_label(st->u.scope_s.body);
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            if (sema_has_goto_or_label(st->u.select_s.arms[i].body)) {
                return true;
            }
        }
        return false;
    default:
        return false;
    }
}

static bool typeref_may_hold_ref(const TypeRef *tr) {
    if (tr == NULL) {
        return false;
    }
    return tr->is_ref || tr->is_slice || tr->is_named || tr->is_projection;
}

static void nll_stmt_scan(const Stmt *st, Ident name, bool in_defer,
                          bool *used, bool *used_in_defer);

static void nll_expr_scan(const Expr *e, Ident name, bool in_defer,
                          bool *used, bool *used_in_defer) {
    size_t i;
    size_t bi;
    if (e == NULL || (*used && *used_in_defer)) {
        return;
    }
    switch (e->kind) {
    case EX_INT:
    case EX_FLOAT:
    case EX_BOOL:
    case EX_STR:
        break;
    case EX_VAR:
        if (ident_eq(e->u.var.name, name)) {
            *used = true;
            if (in_defer) {
                *used_in_defer = true;
            }
        }
        break;
    case EX_CALL:
        if (ident_eq(e->u.call.callee, name)) {
            *used = true;
            if (in_defer) {
                *used_in_defer = true;
            }
        }
        for (i = 0; i < e->u.call.nargs; i++) {
            nll_expr_scan(e->u.call.args[i], name, in_defer,
                          used, used_in_defer);
        }
        break;
    case EX_UNARY:
        nll_expr_scan(e->u.unary.operand, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_CHAIN:
        nll_expr_scan(e->u.chain.first, name, in_defer,
                      used, used_in_defer);
        for (i = 0; i < e->u.chain.count; i++) {
            nll_expr_scan(e->u.chain.rest[i], name, in_defer,
                          used, used_in_defer);
        }
        break;
    case EX_GROUP:
        nll_expr_scan(e->u.group.inner, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_FIELD:
        nll_expr_scan(e->u.field.base, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_BORROW:
        nll_expr_scan(e->u.borrow.operand, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_CAST:
        nll_expr_scan(e->u.cast.operand, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            nll_expr_scan(e->u.struct_lit.fields[i].value, name, in_defer,
                          used, used_in_defer);
        }
        break;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++) {
            nll_expr_scan(e->u.variant.args[i], name, in_defer,
                          used, used_in_defer);
        }
        break;
    case EX_SPAWN:
        for (i = 0; i < e->u.spawn.nargs; i++) {
            nll_expr_scan(e->u.spawn.args[i], name, in_defer,
                          used, used_in_defer);
        }
        break;
    case EX_INDEX:
        nll_expr_scan(e->u.index.base, name, in_defer,
                      used, used_in_defer);
        nll_expr_scan(e->u.index.index, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_SLICE:
        nll_expr_scan(e->u.slice.base, name, in_defer,
                      used, used_in_defer);
        nll_expr_scan(e->u.slice.lo, name, in_defer,
                      used, used_in_defer);
        nll_expr_scan(e->u.slice.hi, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++) {
            nll_expr_scan(e->u.array_lit.items[i], name, in_defer,
                          used, used_in_defer);
        }
        break;
    case EX_TRY:
        nll_expr_scan(e->u.try_expr.operand, name, in_defer,
                      used, used_in_defer);
        break;
    case EX_MATCH:
        nll_expr_scan(e->u.match_e.scrutinee, name, in_defer,
                      used, used_in_defer);
        for (i = 0; i < e->u.match_e.narms; i++) {
            const MatchArm *arm = &e->u.match_e.arms[i];
            bool shadowed = false;
            if (arm->pat_kind == PAT_ENUM) {
                for (bi = 0; bi < arm->nbinds; bi++) {
                    if (ident_eq(arm->binds[bi], name)) {
                        shadowed = true;
                        break;
                    }
                }
            }
            if (!shadowed) {
                nll_expr_scan(arm->guard, name, in_defer,
                              used, used_in_defer);
                nll_expr_scan(arm->value, name, in_defer,
                              used, used_in_defer);
            }
        }
        break;
    case EX_METHOD_CALL:
        nll_expr_scan(e->u.method_call.receiver, name, in_defer,
                      used, used_in_defer);
        for (i = 0; i < e->u.method_call.nargs; i++) {
            nll_expr_scan(e->u.method_call.args[i], name, in_defer,
                          used, used_in_defer);
        }
        break;
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr) {
                nll_expr_scan(e->u.interp.parts[i].expr, name, in_defer,
                              used, used_in_defer);
            }
        }
        break;
    case EX_LAMBDA: {
        bool shadowed = false;
        for (i = 0; i < e->u.lambda.nparams; i++) {
            if (ident_eq(e->u.lambda.params[i].name, name)) {
                shadowed = true;
                break;
            }
        }
        if (!shadowed) {
            nll_stmt_scan(e->u.lambda.body, name, in_defer,
                          used, used_in_defer);
        }
        break;
    }
    }
}

static void nll_stmt_scan(const Stmt *st, Ident name, bool in_defer,
                          bool *used, bool *used_in_defer) {
    size_t i;
    size_t bi;
    if (st == NULL || (*used && *used_in_defer)) {
        return;
    }
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            const Stmt *item = st->u.block.items[i];
            if (item == NULL) {
                continue;
            }
            if (item->kind == ST_LOCAL &&
                ident_eq(item->u.local.name, name)) {
                nll_expr_scan(item->u.local.init, name, in_defer,
                              used, used_in_defer);
                break;
            }
            if (item->kind == ST_CONST && item->u.const_stmt.decl != NULL &&
                ident_eq(item->u.const_stmt.decl->name, name)) {
                break;
            }
            nll_stmt_scan(item, name, in_defer, used, used_in_defer);
        }
        break;
    case ST_LOCAL:
        nll_expr_scan(st->u.local.init, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_CONST:
    case ST_BREAK:
    case ST_CONTINUE:
    case ST_EMPTY:
    case ST_GOTO:
        break;
    case ST_IF:
        nll_expr_scan(st->u.if_s.cond, name, in_defer,
                      used, used_in_defer);
        nll_stmt_scan(st->u.if_s.then_stmt, name, in_defer,
                      used, used_in_defer);
        nll_stmt_scan(st->u.if_s.else_stmt, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_WHILE:
        for (i = 0; i < st->u.while_s.nclauses; i++) {
            nll_expr_scan(st->u.while_s.clauses[i].expr, name, in_defer,
                          used, used_in_defer);
        }
        nll_expr_scan(st->u.while_s.cond, name, in_defer,
                      used, used_in_defer);
        nll_stmt_scan(st->u.while_s.body, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_FOR:
        if (st->u.for_s.init != NULL &&
            st->u.for_s.init->kind == ST_LOCAL &&
            ident_eq(st->u.for_s.init->u.local.name, name)) {
            nll_expr_scan(st->u.for_s.init->u.local.init, name, in_defer,
                          used, used_in_defer);
            break;
        }
        nll_stmt_scan(st->u.for_s.init, name, in_defer,
                      used, used_in_defer);
        for (i = 0; i < st->u.for_s.nclauses; i++) {
            nll_expr_scan(st->u.for_s.clauses[i].expr, name, in_defer,
                          used, used_in_defer);
        }
        nll_expr_scan(st->u.for_s.cond, name, in_defer,
                      used, used_in_defer);
        nll_stmt_scan(st->u.for_s.body, name, in_defer,
                      used, used_in_defer);
        nll_stmt_scan(st->u.for_s.step, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_LOOP:
        nll_stmt_scan(st->u.loop_s.body, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_DO_WHILE:
        nll_stmt_scan(st->u.do_s.body, name, in_defer,
                      used, used_in_defer);
        nll_expr_scan(st->u.do_s.cond, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_RETURN:
        nll_expr_scan(st->u.return_s.value, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_ASSIGN:
        nll_expr_scan(st->u.assign.target, name, in_defer,
                      used, used_in_defer);
        nll_expr_scan(st->u.assign.value, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_EXPR:
        nll_expr_scan(st->u.expr_s.expr, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_MATCH:
        nll_expr_scan(st->u.match_s.scrutinee, name, in_defer,
                      used, used_in_defer);
        for (i = 0; i < st->u.match_s.narms; i++) {
            const MatchArm *arm = &st->u.match_s.arms[i];
            bool shadowed = false;
            if (arm->pat_kind == PAT_ENUM) {
                for (bi = 0; bi < arm->nbinds; bi++) {
                    if (ident_eq(arm->binds[bi], name)) {
                        shadowed = true;
                        break;
                    }
                }
            }
            if (!shadowed) {
                nll_expr_scan(arm->guard, name, in_defer,
                              used, used_in_defer);
                nll_stmt_scan(arm->body, name, in_defer,
                              used, used_in_defer);
            }
        }
        break;
    case ST_UNCHECKED:
        nll_stmt_scan(st->u.unchecked_s.body, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_DEFER:
        nll_stmt_scan(st->u.defer_s.body, name, true,
                      used, used_in_defer);
        break;
    case ST_LABEL:
        nll_stmt_scan(st->u.label_s.body, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_THROW:
        nll_expr_scan(st->u.throw_s.value, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_TRY:
        nll_stmt_scan(st->u.try_s.body, name, in_defer,
                      used, used_in_defer);
        if (!ident_eq(st->u.try_s.catch_name, name)) {
            nll_stmt_scan(st->u.try_s.catch_body, name, in_defer,
                          used, used_in_defer);
        }
        break;
    case ST_SCOPE:
        nll_stmt_scan(st->u.scope_s.body, name, in_defer,
                      used, used_in_defer);
        break;
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            nll_expr_scan(st->u.select_s.arms[i].action, name, in_defer,
                          used, used_in_defer);
            nll_stmt_scan(st->u.select_s.arms[i].body, name, in_defer,
                          used, used_in_defer);
        }
        break;
    }
}

static void nll_scan_block_last_uses(const Stmt *block, bool has_goto,
                                     uint32_t *last_use, uint8_t *pinned) {
    size_t n = block->u.block.count;
    size_t d;
    size_t j;
    for (d = 0; d < n; d++) {
        const Stmt *st = block->u.block.items[d];
        uint32_t last = (uint32_t)d;
        bool in_defer = false;
        if (st == NULL || st->kind != ST_LOCAL ||
            !typeref_may_hold_ref(&st->u.local.type)) {
            last_use[d] = (uint32_t)d;
            pinned[d] = 1u;
            continue;
        }
        for (j = d + 1; j < n; j++) {
            bool used = false;
            bool defer_hit = false;
            nll_stmt_scan(block->u.block.items[j], st->u.local.name,
                          false, &used, &defer_hit);
            if (used) {
                last = (uint32_t)j;
            }
            if (defer_hit) {
                in_defer = true;
            }
        }
        last_use[d] = last;
        pinned[d] = (has_goto || in_defer || last == (uint32_t)d) ? 1u : 0u;
    }
    for (d = n; d > 0; d--) {
        size_t di = d - 1;
        const Stmt *st = block->u.block.items[di];
        if (st == NULL || st->kind != ST_LOCAL ||
            !typeref_may_hold_ref(&st->u.local.type)) {
            continue;
        }
        for (j = di + 1; j < n; j++) {
            const Stmt *st2 = block->u.block.items[j];
            bool used = false;
            bool defer_hit = false;
            if (st2 == NULL || st2->kind != ST_LOCAL ||
                !typeref_may_hold_ref(&st2->u.local.type)) {
                continue;
            }
            nll_expr_scan(st2->u.local.init, st->u.local.name,
                          false, &used, &defer_hit);
            if (used) {
                if (pinned[j]) {
                    pinned[di] = 1u;
                } else if (last_use[j] > last_use[di]) {
                    last_use[di] = last_use[j];
                }
            }
        }
    }
}

static bool check_block_items(Sema *s, Stmt *block) {
    size_t i;
    size_t n = block->u.block.count;
    size_t goto_mark = s->goto_top;
    size_t carry_mark = s->carry_top;
    uint32_t stack_last[64];
    uint8_t stack_pin[64];
    uint32_t *last_use = stack_last;
    uint8_t *pinned = stack_pin;
    bool heap_alloc = false;
    NllBlockCtx ctx;
    bool ok = true;

    if (n > 64u) {
        if (n > SIZE_MAX / sizeof(uint32_t)) {
            internal_error_fatal("NLL block table overflow");
        }
        last_use = (uint32_t *)xmalloc_or_fatal(n * sizeof(uint32_t));
        pinned = (uint8_t *)xmalloc_or_fatal(n * sizeof(uint8_t));
        heap_alloc = true;
    }
    if (n > 0) {
        nll_scan_block_last_uses(block, s->cur_fn_has_goto, last_use, pinned);
    }
    ctx.prev = s->nll_ctx;
    ctx.nstmts = n;
    ctx.last_use = last_use;
    ctx.pinned = pinned;
    ctx.cur_stmt = 0;
    s->nll_ctx = &ctx;

    for (i = 0; i < n; i++) {
        ctx.cur_stmt = (uint32_t)i;
        if (!check_stmt(s, block->u.block.items[i])) {
            ok = false;
            break;
        }
        nll_release_after_stmt(s, (uint32_t)i);
    }
    s->nll_ctx = ctx.prev;
    s->goto_top = goto_mark;
    s->carry_top = carry_mark;
    if (heap_alloc) {
        free(last_use);
        free(pinned);
    }
    return ok;
}

static bool check_local_decl(Sema *s, Stmt *st) {
    TypeRef *tr = &st->u.local.type;
    TypeId t;
    uint32_t slot;
    uint32_t local_ref_scope = (uint32_t)s->scope_count;
    uint32_t release_after;
    bool prev_collect;
    bool is_ref;
    bool is_slice;
    bool contains_ref;
    bool ext = false;
    s->local_fn_ctx++;
    if (!resolve_type(s, tr, true)) {
        s->local_fn_ctx--;
        return false;
    }
    s->local_fn_ctx--;
    t = tr->resolved;
    if (type_kind(s, t) == TY_VOID) {
        diag_set(s->diag, E0319, tr->span.offset, NULL);
        return false;
    }
    if (scope_find_current(s, st->u.local.name) != NULL) {
        diag_set(s->diag, E0302, st->u.local.name.offset, NULL);
        return false;
    }
    prev_collect = s->nll_collecting_local;
    s->nll_collecting_local = true;
    if (!check_expr(s, st->u.local.init, t, E0304, SIZE_MAX)) {
        nll_clear_pending_borrows(s);
        s->nll_collecting_local = prev_collect;
        return false;
    }
    is_ref = type_is_ref_id(s, t);
    is_slice = type_is_slice_id(s, t);
    contains_ref = type_contains_ref(s, t);
    if (is_ref) {
        Expr *root = unwrap_group_expr(st->u.local.init);
        if (root != NULL && root->kind == EX_BORROW) {
            Expr *op = root->u.borrow.operand;
            RefOrigin bo = expr_ref_origin(s, root);
            if (op == NULL ||
                (op->kind != EX_VAR && op->kind != EX_FIELD)) {
                diag_set(s->diag, E0408,
                         st->u.local.init->span.offset,
                         "reference initializer has no valid target");
                nll_clear_pending_borrows(s);
                s->nll_collecting_local = prev_collect;
                return false;
            }
            if (op->is_global) {
                diag_set(s->diag, E0408,
                         st->u.local.init->span.offset,
                         "reference local cannot borrow a global variable");
                nll_clear_pending_borrows(s);
                s->nll_collecting_local = prev_collect;
                return false;
            }
            promote_borrow_place(s, root);
            ext = !bo.local;
            if (bo.local) {
                local_ref_scope = bo.local_scope;
            }
        } else if (type_is_ref_mut_id(s, t)) {
            diag_set(s->diag, E0402,
                     st->u.local.init->span.offset,
                     "cannot copy a mutable reference; borrow directly or pass it as a reborrow");
            nll_clear_pending_borrows(s);
            s->nll_collecting_local = prev_collect;
            return false;
        } else if (root != NULL &&
                   (root->kind == EX_VAR || root->kind == EX_FIELD ||
                    root->kind == EX_INDEX ||
                    (root->kind == EX_UNARY &&
                     root->u.unary.op == UNARY_DEREF))) {
            RefOrigin o = expr_ref_origin(s, root);
            if (!o.has_ref) {
                diag_set(s->diag, E0408,
                         st->u.local.init->span.offset,
                         "reference local initializer must be a borrow expression or a reference variable");
                nll_clear_pending_borrows(s);
                s->nll_collecting_local = prev_collect;
                return false;
            }
            ext = !o.local;
            if (o.local) {
                local_ref_scope = o.local_scope;
            }
        } else {
            diag_set(s->diag, E0408,
                     st->u.local.init->span.offset,
                     "reference local initializer must be a borrow expression or a reference variable");
            nll_clear_pending_borrows(s);
            s->nll_collecting_local = prev_collect;
            return false;
        }
    } else if (is_slice) {
        Expr *root = unwrap_group_expr(st->u.local.init);
        if (root != NULL && root->kind == EX_BORROW) {
            Expr *op = root->u.borrow.operand;
            if (op != NULL && op->kind == EX_VAR &&
                type_kind(s, op->resolved_type) == TY_ARRAY) {
                add_lexical_borrow(s, op->local_slot,
                                   root->u.borrow.is_mut);
                ext = false;
            } else if (op != NULL && op->kind == EX_SLICE &&
                       op->slice_from_array) {
                add_lexical_borrow(s, op->local_slot,
                                   root->u.borrow.is_mut);
                ext = false;
            } else {
                diag_set(s->diag, E0408,
                         st->u.local.init->span.offset,
                         "slice local initializer must borrow a local fixed array or use a slice literal");
                nll_clear_pending_borrows(s);
                s->nll_collecting_local = prev_collect;
                return false;
            }
        } else if (root != NULL && root->kind == EX_ARRAY_LIT) {
            ext = true;
        } else if (root != NULL && root->kind == EX_SLICE) {
            Expr *base = root->u.slice.base;
            if (base == NULL || base->kind != EX_VAR ||
                !type_is_slice_id(s, base->resolved_type)) {
                diag_set(s->diag, E0408,
                         st->u.local.init->span.offset,
                         "slice local initializer must derive from a local slice variable");
                nll_clear_pending_borrows(s);
                s->nll_collecting_local = prev_collect;
                return false;
            }
            if (type_is_slice_mut_id(s, base->resolved_type)) {
                add_lexical_borrow(s, base->local_slot, true);
            }
            ext = ref_slot_external(s, base->local_slot);
        } else if (root != NULL && root->kind == EX_VAR) {
            if (type_is_slice_mut_id(s, t)) {
                diag_set(s->diag, E0402,
                         st->u.local.init->span.offset,
                         "cannot copy a mutable slice; borrow or slice directly");
                nll_clear_pending_borrows(s);
                s->nll_collecting_local = prev_collect;
                return false;
            }
            if (type_kind(s, root->resolved_type) != TY_SLICE_SHARED) {
                diag_set(s->diag, E0408,
                         st->u.local.init->span.offset,
                         "slice local initializer must be a slice variable");
                nll_clear_pending_borrows(s);
                s->nll_collecting_local = prev_collect;
                return false;
            }
            ext = ref_slot_external(s, root->local_slot);
        } else {
            diag_set(s->diag, E0408,
                     st->u.local.init->span.offset,
                     "slice local initializer must be a borrow, slice literal, or slice variable");
            nll_clear_pending_borrows(s);
            s->nll_collecting_local = prev_collect;
            return false;
        }
    } else if (contains_ref) {
        RefOrigin o = expr_ref_origin(s, st->u.local.init);
        promote_stored_refs(s, st->u.local.init);
        if (!o.has_ref) {
            ext = true;
        } else if (!o.local) {
            ext = true;
        } else {
            ext = false;
            local_ref_scope = o.local_scope;
        }
    }
    slot = alloc_slot(s, t);
    release_after = nll_current_release_after(s);
    nll_finalize_local_borrows(s, slot, release_after,
                               is_ref || is_slice || contains_ref);
    s->nll_collecting_local = prev_collect;
    slot_scope_set(s, slot, (uint32_t)s->scope_count);
    slot_ref_scope_set(s, slot, local_ref_scope);
    if (is_ref || is_slice || contains_ref) {
        set_ref_slot_external(s, slot, ext);
    }
    scope_add(s, &s->scopes[s->scope_count - 1], st->u.local.name, t, slot);
    st->u.local.slot = slot;
    st->u.local.drop_flag_slot = UINT32_MAX;
    if (type_needs_flag(s, t)) {
        st->u.local.drop_flag_slot = alloc_slot(s, TID_BOOL);
    }
    return true;
}

static bool check_const_stmt(Sema *s, Stmt *st) {
    ConstDecl *cd = st->u.const_stmt.decl;
    TypeKind k;
    if (cd == NULL) {
        internal_error_fatal("missing block constant declaration");
    }
    if (!resolve_type(s, &cd->type, false)) {
        return false;
    }
    k = type_kind(s, cd->type.resolved);
    if (k == TY_VOID) {
        diag_set(s->diag, E0319, cd->type.span.offset, NULL);
        return false;
    }
    if (!(k == TY_BOOL || typekind_is_integer(k) || k == TY_STR)) {
        diag_set(s->diag, E0352, cd->type.span.offset,
                 "constant type must be bool, integer, or str");
        return false;
    }
    cd->type_id = cd->type.resolved;
    if (scope_find_current(s, cd->name) != NULL) {
        diag_set(s->diag, E0302, cd->name_offset, NULL);
        return false;
    }
    scope_add_const(s, &s->scopes[s->scope_count - 1], cd->name,
                    cd->type_id, cd);
    cd->eval_state = 0;
    return eval_const_decl(s, cd);
}

static bool check_var_for_target(Sema *s, Expr *var, TypeId *out_type,
                                 uint32_t *out_slot) {
    TypeId ty;
    uint32_t slot;
    ScopeEntry *ent;
    if (var->kind != EX_VAR) {
        internal_error_fatal("bad lvalue base expression");
    }
    ent = lookup_scope_value(s, var->u.var.name);
    if (ent == NULL || ent->cd != NULL) {
        ConstDecl *cd_vis = const_lookup(s, var->u.var.name);
        if ((ent != NULL && ent->cd != NULL) || cd_vis != NULL) {
            if (cd_vis != NULL &&
                !require_visible(s, cd_vis->name_offset, cd_vis->is_pub,
                                 var->u.var.name.offset)) {
                return false;
            }
            diag_set(s->diag, E0352, var->u.var.name.offset,
                     "cannot assign to constant");
        } else if (global_lookup(s, var->u.var.name) != NULL) {
            GlobalDecl *gd = global_lookup(s, var->u.var.name);
            if (!require_visible(s, gd->name_offset, gd->is_pub,
                                 var->u.var.name.offset)) {
                return false;
            }
            if (gd->ref_borrowed || gd->ref_borrowed_mut) {
                diag_set(s->diag, E0402, var->u.var.name.offset,
                         "global is borrowed by a reference global");
                return false;
            }
            var->is_global = true;
            var->global_index = gd->index;
            set_real(var, gd->type_id);
            *out_type = gd->type_id;
            *out_slot = UINT32_MAX;
            return true;
        } else if (function_name_any(s, var->u.var.name)) {
            diag_set(s->diag, E0316, var->u.var.name.offset, NULL);
        } else {
            diag_set(s->diag, E0310, var->u.var.name.offset, NULL);
        }
        return false;
    }
    ty = ent->type;
    slot = ent->slot;
    if (!sema_defer_check_ref(s, slot, ty, var->u.var.name.offset)) {
        return false;
    }
    var->local_slot = slot;
    set_real(var, ty);
    *out_type = ty;
    *out_slot = slot;
    return true;
}

static bool check_lvalue(Sema *s, Expr *target, TypeId *out_type) {
    switch (target->kind) {
    case EX_VAR: {
        TypeId ty;
        uint32_t slot;
        if (!check_var_for_target(s, target, &ty, &slot)) {
            return false;
        }
        if (target->is_global) {
            TypeId gty = ty;
            if (type_is_ref_like_id(s, gty)) {
                diag_set(s->diag, E0406, target->span.offset,
                         type_is_slice_id(s, gty)
                             ? "cannot assign to a slice binding"
                             : NULL);
                return false;
            }
            if (has_borrow_any(s, global_borrow_slot(target->global_index))) {
                diag_set(s->diag, E0403, target->span.offset, NULL);
                return false;
            }
            *out_type = ty;
            return true;
        }
        if (type_is_ref_like_id(s, ty)) {
            diag_set(s->diag, E0406, target->span.offset,
                     type_is_slice_id(s, ty)
                         ? "cannot assign to a slice binding"
                         : NULL);
            return false;
        }
        if (has_borrow_any(s, slot)) {
            diag_set(s->diag, E0403, target->span.offset, NULL);
            return false;
        }
        *out_type = ty;
        return true;
    }
    case EX_FIELD: {
        Expr *base = target->u.field.base;
        TypeId bty;
        uint32_t root_slot;
        TypeId struct_id;
        const StructDecl *sd;
        size_t i;
        bool found = false;
        if (base->kind != EX_VAR) {
            SType tmp;
            if (expr_place_has_call(base)) {
                diag_set(s->diag, E0408, target->span.offset,
                         "cannot assign through a returned reference");
                return false;
            }
            if (!synth(s, base, &tmp)) {
                return false;
            }
            if (tmp.kind != SK_REAL || !type_is_ref_id(s, tmp.type)) {
                diag_set(s->diag, E0322,
                         target->u.field.field.offset, NULL);
                return false;
            }
            if (!type_is_ref_mut_id(s, tmp.type)) {
                diag_set(s->diag, E0404, target->span.offset, NULL);
                return false;
            }
            struct_id = type_def(s, tmp.type)->base;
            if (type_kind(s, struct_id) != TY_STRUCT) {
                diag_set(s->diag, E0322,
                         target->u.field.field.offset, NULL);
                return false;
            }
            base->resolved_type = tmp.type;
            bty = tmp.type;
            root_slot = UINT32_MAX;
        } else if (!check_var_for_target(s, base, &bty, &root_slot)) {
            return false;
        } else if (type_is_ref_id(s, bty)) {
            if (!type_is_ref_mut_id(s, bty)) {
                diag_set(s->diag, E0404, target->span.offset, NULL);
                return false;
            }
            if (!base->is_global && has_borrow_any(s, root_slot)) {
                diag_set(s->diag, E0402, base->span.offset, NULL);
                return false;
            }
            struct_id = type_def(s, bty)->base;
            if (type_kind(s, struct_id) != TY_STRUCT) {
                diag_set(s->diag, E0322,
                         target->u.field.field.offset, NULL);
                return false;
            }
        } else {
            if (base->is_global) {
                if (has_borrow_any(s, global_borrow_slot(base->global_index))) {
                    diag_set(s->diag, E0403, target->span.offset, NULL);
                    return false;
                }
            } else {
                if (root_slot != UINT32_MAX &&
                    (s->moved.items[root_slot] & SEMA_MOVED_WHOLE) != 0) {
                    diag_set(s->diag, E0401, base->u.var.name.offset, NULL);
                    return false;
                }
                if (root_slot != UINT32_MAX && has_borrow_any(s, root_slot)) {
                    diag_set(s->diag, E0403, target->span.offset, NULL);
                    return false;
                }
            }
            if (type_kind(s, bty) != TY_STRUCT) {
                diag_set(s->diag, E0322,
                         target->u.field.field.offset, NULL);
                return false;
            }
            struct_id = bty;
        }
        sd = struct_of_type(s, struct_id);
        if (sd == NULL) {
            internal_error_fatal("missing struct declaration");
        }
        for (i = 0; i < sd->nfields; i++) {
            if (ident_eq(sd->fields[i].name, target->u.field.field)) {
                if (!require_field_access(s, sd, i, true,
                                          target->u.field.field.offset)) {
                    return false;
                }
                found = true;
                target->field_index = (uint32_t)i;
                *out_type = sd->fields[i].type.resolved;
                set_real(target, *out_type);
                break;
            }
        }
        if (!found) {
            diag_set(s->diag, E0320, target->u.field.field.offset, NULL);
            return false;
        }
        return true;
    }
    case EX_INDEX: {
        Expr *base = target->u.index.base;
        TypeId bty;
        uint32_t bslot;
        TypeId elem;
        TypeKind bk;
        if (base->kind != EX_VAR) {
            diag_set(s->diag, E0344, target->u.index.bracket_offset,
                     "index assignment requires an array or slice variable");
            return false;
        }
        if (!check_var_for_target(s, base, &bty, &bslot)) {
            return false;
        }
        bk = type_kind(s, bty);
        if (bk != TY_ARRAY && bk != TY_SLICE_MUT && bk != TY_SLICE_SHARED) {
            diag_set(s->diag, E0344, target->u.index.bracket_offset,
                     "index assignment requires an array or slice variable");
            return false;
        }
        if (bk == TY_SLICE_SHARED) {
            diag_set(s->diag, E0404, target->span.offset,
                     "cannot write through a shared slice");
            return false;
        }
        if (base->is_global) {
            if (has_borrow_any(s, global_borrow_slot(base->global_index))) {
                diag_set(s->diag, E0403, target->span.offset, NULL);
                return false;
            }
        } else if (has_borrow_any(s, bslot)) {
            diag_set(s->diag, E0403, target->span.offset, NULL);
            return false;
        }
        if (!check_expr(s, target->u.index.index, TID_I64, E0344,
                        SIZE_MAX)) {
            return false;
        }
        elem = type_def(s, bty)->base;
        target->array_type = (uint32_t)bty;
        target->index_is_slice = (bk == TY_SLICE_MUT);
        set_real(target, elem);
        *out_type = elem;
        return true;
    }
    case EX_UNARY: {
        Expr *operand;
        TypeId oty;
        uint32_t oslot;
        if (target->u.unary.op != UNARY_DEREF ||
            target->u.unary.operand == NULL) {
            diag_set(s->diag, E0329, target->u.unary.op_offset, NULL);
            return false;
        }
        operand = target->u.unary.operand;
        if (operand->kind == EX_VAR) {
            if (!check_var_for_target(s, operand, &oty, &oslot)) {
                return false;
            }
            if (type_is_ref_id(s, oty)) {
                if (!type_is_ref_mut_id(s, oty)) {
                    diag_set(s->diag, E0404, target->span.offset, NULL);
                    return false;
                }
                if (!operand->is_global && has_borrow_any(s, oslot)) {
                    diag_set(s->diag, E0402, target->u.unary.op_offset, NULL);
                    return false;
                }
                if (!operand->is_global && s->moved.items[oslot]) {
                    diag_set(s->diag, E0401, operand->u.var.name.offset, NULL);
                    return false;
                }
                if (operand->is_global) {
                    GlobalDecl *ogd = global_lookup(s, operand->u.var.name);
                    if (ogd != NULL &&
                        (ogd->ref_borrowed || ogd->ref_borrowed_mut)) {
                        diag_set(s->diag, E0402, operand->u.var.name.offset,
                                 "global is borrowed by a reference global");
                        return false;
                    }
                }
                *out_type = type_def(s, oty)->base;
                set_real(target, *out_type);
                return true;
            }
            if (type_is_ptr_id(s, oty)) {
                if (!s->unchecked_depth) {
                    diag_set(s->diag, E0368,
                             target->u.unary.op_offset,
                             "raw pointer write requires an unchecked block");
                    return false;
                }
                if (!type_is_ptr_mut_id(s, oty)) {
                    diag_set(s->diag, E0404, target->span.offset,
                             "cannot write through *T; use *mut T");
                    return false;
                }
                if (!operand->is_global && s->moved.items[oslot]) {
                    diag_set(s->diag, E0401, operand->u.var.name.offset, NULL);
                    return false;
                }
                *out_type = type_def(s, oty)->base;
                set_real(target, *out_type);
                return true;
            }
            diag_set(s->diag, E0329, target->u.unary.op_offset, NULL);
            return false;
        }
        {
            SType ost;
            if (!synth(s, operand, &ost)) {
                return false;
            }
            if (ost.kind == SK_REAL && type_is_ref_id(s, ost.type)) {
                if (expr_place_has_call(operand)) {
                    diag_set(s->diag, E0408, target->u.unary.op_offset,
                             "cannot assign through a returned reference");
                    return false;
                }
                if (!type_is_ref_mut_id(s, ost.type)) {
                    diag_set(s->diag, E0404, target->span.offset, NULL);
                    return false;
                }
                *out_type = type_def(s, ost.type)->base;
                set_real(target, *out_type);
                return true;
            }
            if (ost.kind == SK_REAL && type_is_ptr_id(s, ost.type)) {
                if (!s->unchecked_depth) {
                    diag_set(s->diag, E0368,
                             target->u.unary.op_offset,
                             "raw pointer write requires an unchecked block");
                    return false;
                }
                if (!type_is_ptr_mut_id(s, ost.type)) {
                    diag_set(s->diag, E0404, target->span.offset,
                             "cannot write through *T; use *mut T");
                    return false;
                }
                *out_type = type_def(s, ost.type)->base;
                set_real(target, *out_type);
                return true;
            }
            diag_set(s->diag, E0329, target->u.unary.op_offset, NULL);
            return false;
        }
    }
    default:
        internal_error_fatal("invalid assignment target");
        return false;
    }
}

/* A variable that may hold a reference to local storage of scope `scope`. It
 * keeps the mark when it is assigned again, because the assignment may not run
 * on every path. */
static void ref_slot_takes_local(Sema *s, uint32_t slot, uint32_t scope) {
    set_ref_slot_external(s, slot, false);
    if (slot_ref_scope_get(s, slot) < scope) {
        slot_ref_scope_set(s, slot, scope);
    }
}

/* Next round of a loop starts with the values the last one left behind, but
 * the borrow checker reads the body once. A variable declared outside the loop
 * therefore cannot take a reference whose borrow began inside it. */
static bool carried_borrow_ok(Sema *s, const Stmt *st) {
    const CarryRegion *r;
    uint32_t slot;
    size_t i;
    if (s->carry_top == 0) {
        return true;
    }
    r = &s->carry[s->carry_top - 1u];
    if (!expr_ref_holder_slot(s, st->u.assign.target, &slot) ||
        (size_t)slot >= r->outer_slots) {
        return true;
    }
    for (i = 0; i < s->nborrows; i++) {
        const BorrowRec *br = &s->borrows[i];
        if (br->id >= r->first_borrow && br->is_lexical &&
            br->release_after_stmt == UINT32_MAX &&
            (size_t)br->target_slot < r->outer_slots) {
            diag_set(s->diag, E0408, st->u.assign.value->span.offset,
                     "a reference taken inside a loop cannot be kept for its next round");
            return false;
        }
    }
    return true;
}

static bool check_ref_assignment_storage(Sema *s, Stmt *st,
                                         TypeId target_type) {
    Expr *target = st->u.assign.target;
    Expr *rhs = st->u.assign.value;
    bool target_ref = type_is_ref_id(s, target_type);
    bool target_has_ref;
    RefOrigin o;
    if (rhs == NULL) {
        return true;
    }
    target_has_ref = target_ref || type_contains_ref(s, target_type);
    if (!target_has_ref) {
        return true;
    }
    nll_pin_rhs_borrow_owners(s, rhs);
    {
        bool prev_collect = s->nll_collecting_local;
        s->nll_collecting_local = false;
        promote_stored_refs(s, rhs);
        if (target_ref && type_is_ref_mut_id(s, target_type)) {
            if (!consume_mut_ref_value(s, rhs, rhs->span.offset)) {
                s->nll_collecting_local = prev_collect;
                return false;
            }
        }
        s->nll_collecting_local = prev_collect;
    }
    if (!carried_borrow_ok(s, st)) {
        return false;
    }
    o = expr_ref_origin(s, rhs);
    if (o.has_ref && o.local) {
        if (target->kind == EX_VAR) {
            uint32_t slot = target->local_slot;
            if (target->is_global || type_is_ref_id(s, target_type)) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "cannot store a reference to a local in this target");
                return false;
            }
            if (slot_scope_get(s, slot) < o.local_scope) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "reference may outlive its target");
                return false;
            }
            ref_slot_takes_local(s, slot, o.local_scope);
            return true;
        }
        if (target->kind == EX_FIELD) {
            Expr *base = unwrap_group_expr(target->u.field.base);
            uint32_t bslot;
            if (base == NULL || base->kind != EX_VAR ||
                type_is_ref_id(s, base->resolved_type)) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "cannot store a local reference through a reference or outer aggregate");
                return false;
            }
            bslot = base->local_slot;
            if (slot_scope_get(s, bslot) < o.local_scope) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "reference may outlive its target");
                return false;
            }
            ref_slot_takes_local(s, bslot, o.local_scope);
            return true;
        }
        if (target->kind == EX_INDEX) {
            Expr *base = unwrap_group_expr(target->u.index.base);
            uint32_t bslot;
            if (base == NULL || base->kind != EX_VAR ||
                type_is_ref_id(s, base->resolved_type)) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "cannot store a local reference through a reference or outer aggregate");
                return false;
            }
            bslot = base->local_slot;
            if (slot_scope_get(s, bslot) < o.local_scope) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "reference may outlive its target");
                return false;
            }
            ref_slot_takes_local(s, bslot, o.local_scope);
            return true;
        }
        diag_set(s->diag, E0408, rhs->span.offset,
                 "cannot store a reference to local storage through a reference");
        return false;
    }
    if (o.has_ref) {
        if (target->kind == EX_VAR) {
            return true;
        }
        if (target->kind == EX_FIELD) {
            Expr *base = unwrap_group_expr(target->u.field.base);
            if (base == NULL || base->kind != EX_VAR ||
                type_is_ref_id(s, base->resolved_type)) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "cannot store a reference value through a reference");
                return false;
            }
            return true;
        }
        if (target->kind == EX_INDEX) {
            Expr *base = unwrap_group_expr(target->u.index.base);
            if (base == NULL || base->kind != EX_VAR ||
                type_is_ref_id(s, base->resolved_type)) {
                diag_set(s->diag, E0408, rhs->span.offset,
                         "cannot store a reference value through a reference");
                return false;
            }
            return true;
        }
        diag_set(s->diag, E0408, rhs->span.offset,
                 "cannot store a reference value through a reference");
        return false;
    }
    return true;
}

static bool check_assign(Sema *s, Stmt *st) {
    TypeId target_type;
    st->u.assign.temp_slot = UINT32_MAX;
    st->u.assign.temp_slot2 = UINT32_MAX;
    st->u.assign.temp_slot3 = UINT32_MAX;
    st->u.assign.base_temp_slot = UINT32_MAX;
    if (!check_lvalue(s, st->u.assign.target, &target_type)) {
        return false;
    }
    if (st->u.assign.target->kind == EX_FIELD) {
        Expr *fb = st->u.assign.target->u.field.base;
        if (fb->kind == EX_VAR && fb->is_global &&
            !type_is_ref_id(s, fb->resolved_type)) {
            st->u.assign.base_temp_slot = alloc_slot(s, fb->resolved_type);
        }
    } else if (st->u.assign.target->kind == EX_INDEX) {
        Expr *ib = st->u.assign.target->u.index.base;
        if (ib->kind == EX_VAR && ib->is_global) {
            st->u.assign.base_temp_slot = alloc_slot(s, ib->resolved_type);
        }
    }
    if (st->u.assign.is_compound) {
        if (type_is_ptr_id(s, target_type)) {
            if (!s->unchecked_depth) {
                diag_set(s->diag, E0368, st->u.assign.op_offset,
                         "pointer arithmetic requires an unchecked block");
                return false;
            }
            if (st->u.assign.op != BIN_ADD && st->u.assign.op != BIN_SUB) {
                diag_set(s->diag, E0314, st->u.assign.op_offset, NULL);
                return false;
            }
            if (!check_expr(s, st->u.assign.value, TID_I64, E0314,
                            st->u.assign.op_offset)) {
                return false;
            }
            st->u.assign.temp_slot = alloc_slot(s, TID_I64);
        } else {
        TypeKind tk = type_kind(s, target_type);
        bool tgt_float = typekind_is_float(tk);
        if (!type_is_integer_id(s, target_type) && !tgt_float) {
            diag_set(s->diag, E0314, st->u.assign.op_offset, NULL);
            return false;
        }
        if (tgt_float && st->u.assign.op != BIN_ADD &&
            st->u.assign.op != BIN_SUB && st->u.assign.op != BIN_MUL &&
            st->u.assign.op != BIN_DIV) {
            diag_set(s->diag, E0314, st->u.assign.op_offset, NULL);
            return false;
        }
        if (!check_expr(s, st->u.assign.value, target_type, E0314,
                        st->u.assign.op_offset)) {
            return false;
        }
        st->u.assign.temp_slot = alloc_slot(s, target_type);
        if (st->u.assign.target->kind == EX_INDEX) {
            st->u.assign.temp_slot2 = alloc_slot(s, TID_I64);
            st->u.assign.temp_slot3 = alloc_slot(s, TID_I64);
        } else if (st->u.assign.target->kind == EX_FIELD) {
            Expr *base = st->u.assign.target->u.field.base;
            if (type_is_ref_id(s, base->resolved_type)) {
                st->u.assign.temp_slot2 =
                    alloc_slot(s, base->resolved_type);
            }
        } else if (st->u.assign.target->kind == EX_UNARY &&
                   st->u.assign.target->u.unary.op == UNARY_DEREF) {
            st->u.assign.temp_slot2 = alloc_slot(
                s, st->u.assign.target->u.unary.operand->resolved_type);
        }
        }
    } else {
        if (!check_expr(s, st->u.assign.value, target_type, E0311,
                        SIZE_MAX)) {
            return false;
        }
        if (st->u.assign.target->kind == EX_UNARY &&
            st->u.assign.target->u.unary.op == UNARY_DEREF &&
            type_needs_cleanup(s, target_type)) {
            st->u.assign.temp_slot = alloc_slot(s, target_type);
            st->u.assign.temp_slot2 = alloc_slot(
                s, st->u.assign.target->u.unary.operand->resolved_type);
        }
        if (st->u.assign.target->kind == EX_VAR &&
            st->u.assign.target->is_global &&
            type_needs_cleanup(s, target_type)) {
            st->u.assign.temp_slot = alloc_slot(s, target_type);
        }
        if (st->u.assign.target->kind == EX_VAR &&
            !st->u.assign.target->is_global && s->cur_fn != NULL &&
            s->cur_fn->is_drop &&
            st->u.assign.target->local_slot == 0 &&
            type_has_drop_fields(s, target_type)) {
            diag_set(s->diag, E0349, st->u.assign.target->span.offset,
                     "cannot replace self in a drop body while its fields own destructors");
            return false;
        }
        if (st->u.assign.target->kind == EX_FIELD &&
            type_needs_cleanup(s, target_type)) {
            const Expr *base = st->u.assign.target->u.field.base;
            st->u.assign.temp_slot = alloc_slot(s, target_type);
            if (type_is_ref_id(s, base->resolved_type)) {
                st->u.assign.temp_slot2 =
                    alloc_slot(s, base->resolved_type);
            }
        }
    }
    if (!check_ref_assignment_storage(s, st, target_type)) {
        return false;
    }
    if (st->u.assign.target->kind == EX_VAR &&
        !st->u.assign.target->is_global) {
        uint32_t slot = st->u.assign.target->local_slot;
        if ((size_t)slot < s->moved.len) {
            s->moved.items[slot] = 0;
        }
    } else if (st->u.assign.target->kind == EX_FIELD) {
        Expr *fb = unwrap_group_expr(st->u.assign.target->u.field.base);
        if (fb != NULL && fb->kind == EX_VAR && !fb->is_global &&
            !type_is_ref_id(s, fb->resolved_type) &&
            type_kind(s, fb->resolved_type) == TY_STRUCT) {
            uint32_t fidx = st->u.assign.target->field_index;
            uint32_t fbit = (fidx < 16u) ? (1u << fidx) : SEMA_MOVED_WHOLE;
            uint32_t slot = fb->local_slot;
            if ((size_t)slot < s->moved.len) {
                s->moved.items[slot] &= ~fbit;
            }
        }
    }
    return true;
}

typedef struct MatchCoverage {
    TypeKind kind;
    TypeId scrut_ty;
    const EnumDecl *ed;
    bool variant_cov[SEMA_MAX_VARIANTS];
    bool bool_cov[2];
    bool wildcard_cov;
    uint64_t *int_cov;
    size_t int_cov_n;
    size_t int_cov_cap;
} MatchCoverage;

typedef struct DeferredMatchArm {
    MatchArm *arm;
    bool is_float;
} DeferredMatchArm;

static bool match_scrutinee_type_ok(Sema *s, TypeId t) {
    TypeKind k = type_kind(s, t);
    return k == TY_ENUM || k == TY_BOOL || typekind_is_integer(k);
}

static void match_cov_init(MatchCoverage *cov, Sema *s, TypeId scrut_ty) {
    memset(cov, 0, sizeof(*cov));
    cov->scrut_ty = scrut_ty;
    cov->kind = type_kind(s, scrut_ty);
    if (cov->kind == TY_ENUM) {
        cov->ed = enum_of_type(s, scrut_ty);
        if (cov->ed == NULL || cov->ed->nvariants > SEMA_MAX_VARIANTS) {
            internal_error_fatal("invalid enum declaration");
        }
    }
}

static void match_cov_free(MatchCoverage *cov) {
    free(cov->int_cov);
    cov->int_cov = NULL;
    cov->int_cov_n = 0;
    cov->int_cov_cap = 0;
}

static bool match_cov_complete(const MatchCoverage *cov) {
    size_t i;
    if (cov->wildcard_cov) {
        return true;
    }
    if (cov->kind == TY_ENUM) {
        for (i = 0; i < cov->ed->nvariants; i++) {
            if (!cov->variant_cov[i]) {
                return false;
            }
        }
        return true;
    }
    if (cov->kind == TY_BOOL) {
        return cov->bool_cov[0] && cov->bool_cov[1];
    }
    return false;
}

static uint64_t match_int_bits(TypeId t, bool neg, uint64_t mag) {
    if (mag == 0) {
        neg = false;
    }
    if (t == TID_I32) {
        int64_t v = neg ? -(int64_t)mag : (int64_t)mag;
        return (uint64_t)(uint32_t)(int32_t)v;
    }
    if (t == TID_I64) {
        int64_t v;
        if (neg && mag == UINT64_C(9223372036854775808)) {
            v = INT64_MIN;
        } else {
            v = neg ? -(int64_t)mag : (int64_t)mag;
        }
        return (uint64_t)v;
    }
    if (t == TID_U32) {
        return mag & UINT64_C(0xFFFFFFFF);
    }
    return mag;
}

static bool match_cov_has_int(const MatchCoverage *cov, uint64_t bits) {
    size_t i;
    for (i = 0; i < cov->int_cov_n; i++) {
        if (cov->int_cov[i] == bits) {
            return true;
        }
    }
    return false;
}

static void match_cov_add_int(MatchCoverage *cov, uint64_t bits) {
    if (cov->int_cov_n == cov->int_cov_cap) {
        size_t new_cap = cov->int_cov_cap == 0 ? 8u : cov->int_cov_cap * 2u;
        uint64_t *tmp;
        if (new_cap < cov->int_cov_cap ||
            new_cap > SIZE_MAX / sizeof(uint64_t)) {
            internal_error_fatal("match pattern table overflow");
        }
        tmp = (uint64_t *)realloc(cov->int_cov, new_cap * sizeof(uint64_t));
        if (tmp == NULL) {
            internal_error_fatal("out of memory in match checking");
        }
        cov->int_cov = tmp;
        cov->int_cov_cap = new_cap;
    }
    cov->int_cov[cov->int_cov_n++] = bits;
}

static bool check_match_pattern(Sema *s, MatchArm *arm,
                                MatchCoverage *cov, bool owned) {
    bool guarded = arm->guard != NULL;
    switch (arm->pat_kind) {
    case PAT_WILDCARD:
        if (cov->wildcard_cov || match_cov_complete(cov)) {
            diag_set(s->diag, E0326, arm->pattern_span.offset, NULL);
            return false;
        }
        if (!guarded) {
            cov->wildcard_cov = true;
        }
        return true;
    case PAT_BOOL: {
        size_t idx;
        if (cov->scrut_ty != TID_BOOL) {
            diag_set(s->diag, E0326, arm->pattern_span.offset,
                     "bool pattern requires a bool scrutinee");
            return false;
        }
        idx = arm->bool_value ? 1u : 0u;
        if (cov->wildcard_cov || match_cov_complete(cov) ||
            cov->bool_cov[idx]) {
            diag_set(s->diag, E0326, arm->pattern_span.offset, NULL);
            return false;
        }
        if (!guarded) {
            cov->bool_cov[idx] = true;
        }
        return true;
    }
    case PAT_INT: {
        uint64_t bits;
        if (!type_is_integer_id(s, cov->scrut_ty)) {
            diag_set(s->diag, E0326, arm->pattern_span.offset,
                     "integer pattern requires an integer scrutinee");
            return false;
        }
        if (!range_ok(cov->scrut_ty, arm->int_neg, arm->int_mag)) {
            diag_set(s->diag, E0317, arm->pattern_span.offset, NULL);
            return false;
        }
        bits = match_int_bits(cov->scrut_ty, arm->int_neg, arm->int_mag);
        if (cov->wildcard_cov || match_cov_has_int(cov, bits)) {
            diag_set(s->diag, E0326, arm->pattern_span.offset, NULL);
            return false;
        }
        if (!guarded) {
            match_cov_add_int(cov, bits);
        }
        return true;
    }
    case PAT_ENUM: {
        size_t vi;
        const VariantDecl *vd = NULL;
        size_t bi;
        if (cov->kind != TY_ENUM || cov->ed == NULL) {
            diag_set(s->diag, E0326, arm->pattern_span.offset,
                     "enum pattern requires an enum scrutinee");
            return false;
        }
        if (!ident_eq(arm->enum_name, cov->ed->name)) {
            diag_set(s->diag, E0323, arm->enum_span.offset, NULL);
            return false;
        }
        for (vi = 0; vi < cov->ed->nvariants; vi++) {
            if (ident_eq(cov->ed->variants[vi].name, arm->variant)) {
                vd = &cov->ed->variants[vi];
                break;
            }
        }
        if (vd == NULL) {
            diag_set(s->diag, E0323, arm->variant_span.offset, NULL);
            return false;
        }
        arm->variant_index = (uint32_t)vi;
        if (cov->wildcard_cov || cov->variant_cov[vi] ||
            match_cov_complete(cov)) {
            diag_set(s->diag, E0326, arm->variant_span.offset, NULL);
            return false;
        }
        if (arm->nbinds != vd->npayload) {
            diag_set(s->diag, E0326, arm->variant_span.offset, NULL);
            return false;
        }
        for (bi = 0; bi < vd->npayload; bi++) {
            if (!owned &&
                type_contains_mut_ref(s, vd->payload[bi].resolved)) {
                size_t off = (bi < arm->nbinds)
                                 ? arm->binds[bi].offset
                                 : arm->variant_span.offset;
                diag_set(s->diag, E0402, off,
                         "cannot bind a mutable reference through a shared match scrutinee");
                return false;
            }
        }
        for (bi = 0; bi < arm->nbinds; bi++) {
            size_t bj;
            for (bj = 0; bj < bi; bj++) {
                if (ident_eq(arm->binds[bj], arm->binds[bi])) {
                    diag_set(s->diag, E0302, arm->binds[bi].offset, NULL);
                    return false;
                }
            }
        }
        if (!guarded) {
            cov->variant_cov[vi] = true;
        }
        return true;
    }
    }
    internal_error_fatal("unknown match pattern kind");
    return false;
}

/* A match takes ownership of a named drop-managed scrutinee when some arm
 * binds a drop-managed payload; otherwise the payload would have two owners. */
static bool match_binds_drop_payload(const Sema *s, TypeId sty,
                                     const MatchArm *arms, size_t narms) {
    const EnumDecl *ed;
    size_t ai;
    if (type_kind(s, sty) != TY_ENUM || !type_needs_flag(s, sty)) {
        return false;
    }
    ed = enum_of_type(s, sty);
    if (ed == NULL) {
        return false;
    }
    for (ai = 0; ai < narms; ai++) {
        size_t vi;
        if (arms[ai].pat_kind != PAT_ENUM || arms[ai].nbinds == 0) {
            continue;
        }
        for (vi = 0; vi < ed->nvariants; vi++) {
            const VariantDecl *vd = &ed->variants[vi];
            size_t pi;
            if (!ident_eq(vd->name, arms[ai].variant)) {
                continue;
            }
            for (pi = 0; pi < vd->npayload; pi++) {
                if (type_needs_flag(s, vd->payload[pi].resolved)) {
                    return true;
                }
            }
        }
    }
    return false;
}

/* Reading an enum through a reference copies it, so a match may do that as
 * long as no arm would take a non-Copy payload away from the owner. */
static bool match_peeks_through_ref(const Sema *s, const Expr *scr, TypeId sty,
                                    const MatchArm *arms, size_t narms) {
    const EnumDecl *ed;
    size_t ai;
    if (type_kind(s, sty) != TY_ENUM) {
        return false;
    }
    while (scr->kind == EX_GROUP) {
        scr = scr->u.group.inner;
    }
    if (!(scr->kind == EX_UNARY && scr->u.unary.op == UNARY_DEREF &&
          type_is_ref_id(s, scr->u.unary.operand->resolved_type)) &&
        !(scr->kind == EX_FIELD && borrow_path_ref_base(s, scr) != NULL)) {
        return false;
    }
    ed = enum_of_type(s, sty);
    for (ai = 0; ai < narms; ai++) {
        size_t vi;
        if (arms[ai].pat_kind != PAT_ENUM || arms[ai].nbinds == 0) {
            continue;
        }
        for (vi = 0; vi < ed->nvariants; vi++) {
            const VariantDecl *vd = &ed->variants[vi];
            size_t pi;
            if (!ident_eq(vd->name, arms[ai].variant)) {
                continue;
            }
            for (pi = 0; pi < vd->npayload; pi++) {
                if (!type_is_copy_id(s, vd->payload[pi].resolved) ||
                    type_contains_mut_ref(s, vd->payload[pi].resolved)) {
                    return false;
                }
            }
        }
    }
    return true;
}

static bool prepare_match_scrutinee(Sema *s, Expr *scr, size_t kw_offset,
                                    TypeId *out_ty, uint32_t *out_slot,
                                    bool *out_is_temp,
                                    uint32_t *out_borrow_id,
                                    const MatchArm *arms, size_t narms,
                                    uint32_t *out_flag, bool *out_owned) {
    uint32_t mark = s->next_borrow_id;
    bool peek = false;
    *out_owned = false;
    *out_borrow_id = UINT32_MAX;
    *out_flag = UINT32_MAX;
    if (scr == NULL) {
        diag_set(s->diag, E0326, kw_offset, NULL);
        return false;
    }
    if (scr->kind == EX_VAR) {
        TypeId ty;
        uint32_t slot;
        if (lookup_local(s, scr->u.var.name, &ty, &slot)) {
            if (!sema_defer_check_ref(s, slot, ty,
                                      scr->u.var.name.offset)) {
                return false;
            }
            scr->local_slot = slot;
            set_real(scr, ty);
            if (s->moved.items[slot]) {
                diag_set(s->diag, E0401, scr->u.var.name.offset, NULL);
                return false;
            }
            if (!match_scrutinee_type_ok(s, ty)) {
                diag_set(s->diag, E0326, scr->span.offset, NULL);
                return false;
            }
            if (has_mut_borrow(s, slot)) {
                diag_set(s->diag, E0402, scr->u.var.name.offset, NULL);
                return false;
            }
            *out_ty = ty;
            if (match_binds_drop_payload(s, ty, arms, narms)) {
                if (!consume_value(s, scr)) {
                    return false;
                }
                *out_slot = alloc_slot(s, ty);
                *out_flag = alloc_slot(s, TID_BOOL);
                *out_is_temp = true;
                *out_owned = true;
                return true;
            }
            *out_slot = slot;
            *out_is_temp = false;
            *out_borrow_id = add_borrow(s, slot, false, true);
            return true;
        }
    }
    {
        SType st;
        const Expr *outer = s->scrutinee;
        bool ok;
        s->scrutinee = unwrap_group_expr(scr);
        ok = synth(s, scr, &st);
        s->scrutinee = outer;
        if (!ok) {
            return false;
        }
        if (st.kind == SK_INTLIT || st.kind == SK_UNTYPED) {
            if (!check_expr(s, scr, TID_I32, E0326, SIZE_MAX)) {
                return false;
            }
            st = make_real(TID_I32);
        } else if (st.kind == SK_FLOATLIT || st.kind == SK_UNTYPED_FLOAT) {
            diag_set(s->diag, E0326, scr->span.offset,
                     "match scrutinee must be an enum, bool, or integer");
            return false;
        } else if (st.kind == SK_REAL) {
            peek = match_peeks_through_ref(s, scr, st.type, arms, narms);
            if (!peek && !consume_value(s, scr)) {
                return false;
            }
        }
        if (!match_scrutinee_type_ok(s, st.type)) {
            diag_set(s->diag, E0326, scr->span.offset, NULL);
            return false;
        }
        *out_ty = st.type;
        *out_slot = alloc_slot(s, st.type);
        if (!peek && type_needs_flag(s, st.type)) {
            *out_flag = alloc_slot(s, TID_BOOL);
        }
        if (!type_contains_ref(s, st.type)) {
            clear_temp_borrows_since(s, mark);
        }
        *out_is_temp = true;
        *out_owned = !peek;
        return true;
    }
}

static void match_arm_bind(Sema *s, MatchArm *arm, TypeId scrut_ty,
                           uint32_t scrut_slot, RefOrigin scr_orig,
                           bool owned) {
    const EnumDecl *ed;
    const VariantDecl *vd;
    size_t bi;
    arm->bind_slots = NULL;
    arm->bind_flag_slots = NULL;
    if (arm->pat_kind != PAT_ENUM) {
        return;
    }
    ed = enum_of_type(s, scrut_ty);
    if (ed == NULL || arm->variant_index >= ed->nvariants) {
        internal_error_fatal("invalid match arm variant");
    }
    vd = &ed->variants[arm->variant_index];
    if (arm->nbinds > 0) {
        arm->bind_slots = (uint32_t *)arena_alloc(
            s->arena, arm->nbinds * sizeof(uint32_t));
        arm->bind_flag_slots = (uint32_t *)arena_alloc(
            s->arena, arm->nbinds * sizeof(uint32_t));
    }
    for (bi = 0; bi < arm->nbinds; bi++) {
        TypeId bty = vd->payload[bi].resolved;
        uint32_t bslot = alloc_slot(s, bty);
        slot_scope_set(s, bslot, (uint32_t)s->scope_count);
        if (type_contains_ref(s, bty)) {
            bool local = !scr_orig.has_ref || scr_orig.local;
            uint32_t rscope = local && scr_orig.local_scope != 0
                                  ? scr_orig.local_scope
                                  : (uint32_t)s->scope_count;
            set_ref_slot_external(s, bslot, !local);
            slot_ref_scope_set(s, bslot, rscope);
            s->slot_ref_src.items[bslot] = (TypeId)scrut_slot + 1u;
        } else {
            slot_ref_scope_set(s, bslot, (uint32_t)s->scope_count);
        }
        arm->bind_slots[bi] = bslot;
        arm->bind_flag_slots[bi] = UINT32_MAX;
        scope_add(s, &s->scopes[s->scope_count - 1], arm->binds[bi], bty,
                  bslot);
    }
    for (bi = 0; owned && bi < arm->nbinds; bi++) {
        if (type_needs_flag(s, vd->payload[bi].resolved)) {
            arm->bind_flag_slots[bi] = alloc_slot(s, TID_BOOL);
        }
    }
}

/* A failing guard falls through to the next arm, so it must not consume the
 * payload it inspects, and whatever it moves from outer scopes stays moved in
 * every later arm. */
static bool check_match_guard(Sema *s, MatchArm *arm, size_t pre_len,
                              uint32_t *pre_snap) {
    uint32_t mark = s->next_borrow_id;
    size_t i;
    if (!check_expr(s, arm->guard, TID_BOOL, E0307, SIZE_MAX)) {
        return false;
    }
    for (i = 0; i < arm->nbinds && arm->bind_slots != NULL; i++) {
        if (s->moved.items[arm->bind_slots[i]] != 0) {
            diag_set(s->diag, E0401, arm->guard->span.offset,
                     "cannot move a pattern binding in a match guard");
            return false;
        }
    }
    for (i = 0; i < pre_len; i++) {
        pre_snap[i] |= s->moved.items[i];
    }
    clear_temp_borrows_since(s, mark);
    return true;
}

static RefOrigin match_scrutinee_origin(Sema *s, Expr *scr,
                                          TypeId sty, uint32_t sslot,
                                          bool is_temp) {
    RefOrigin o;
    if (!type_contains_ref(s, sty)) {
        return ref_origin_none();
    }
    if (!is_temp) {
        o.has_ref = true;
        if (!ref_slot_external(s, sslot)) {
            o.local = true;
            o.local_scope = slot_ref_scope_get(s, sslot);
            if (o.local_scope == 0) {
                o.local_scope = (uint32_t)s->scope_count;
            }
        }
        return o;
    }
    o = expr_ref_origin(s, scr);
    if (!o.has_ref) {
        o = ref_origin_local(s, (uint32_t)s->scope_count);
    }
    return o;
}

static bool arm_binds_ref(const Sema *s, const MatchArm *arm,
                          TypeId scrut_ty) {
    const VariantDecl *vd;
    size_t bi;
    if (arm->pat_kind != PAT_ENUM) {
        return false;
    }
    vd = &enum_of_type(s, scrut_ty)->variants[arm->variant_index];
    for (bi = 0; bi < arm->nbinds; bi++) {
        if (type_contains_ref(s, vd->payload[bi].resolved)) {
            return true;
        }
    }
    return false;
}

static bool check_match(Sema *s, Stmt *st) {
    Expr *scr = st->u.match_s.scrutinee;
    TypeId sty = TID_INVALID;
    uint32_t sslot = 0;
    uint32_t flag_slot = UINT32_MAX;
    bool is_temp = false;
    uint32_t match_borrow_id = UINT32_MAX;
    MatchCoverage cov;
    RefOrigin scr_orig;
    size_t pre_len;
    uint32_t *pre_snap;
    uint32_t *accum;
    size_t ai;
    uint32_t mark = s->next_borrow_id;
    uint32_t arms_mark;
    bool owned = false;
    ActiveMatch active;
    bool ok = false;

    if (!prepare_match_scrutinee(s, scr, st->u.match_s.kw_offset, &sty,
                                 &sslot, &is_temp, &match_borrow_id,
                                 st->u.match_s.arms, st->u.match_s.narms,
                                 &flag_slot, &owned)) {
        return false;
    }
    arms_mark = s->next_borrow_id;
    if (is_temp) {
        hold_scrutinee_borrows(s, mark, sslot);
        active.slot = sslot;
        active.scrutinee = scr;
        active.outer = s->active_matches;
        s->active_matches = &active;
    }
    st->u.match_s.scrutinee_slot = sslot;
    st->u.match_s.scrutinee_flag_slot = flag_slot;
    st->u.match_s.scrutinee_is_temp = is_temp;
    scr_orig = match_scrutinee_origin(s, scr, sty, sslot, is_temp);
    match_cov_init(&cov, s, sty);
    pre_len = s->local_types.len;
    pre_snap = moved_snapshot(s, pre_len);
    accum = (uint32_t *)xcalloc_or_fatal(pre_len == 0 ? 1 : pre_len,
                                         sizeof(uint32_t));

    for (ai = 0; ai < st->u.match_s.narms; ai++) {
        MatchArm *arm = &st->u.match_s.arms[ai];
        size_t bi;
        bool body_ok;
        moved_restore(s, pre_len, pre_snap);
        if (!check_match_pattern(s, arm, &cov, owned)) {
            goto cleanup;
        }
        push_scope(s);
        match_arm_bind(s, arm, sty, sslot, scr_orig,
                       flag_slot != UINT32_MAX);
        if (arm->guard != NULL) {
            if (!check_match_guard(s, arm, pre_len, pre_snap)) {
                pop_scope(s);
                goto cleanup;
            }
        }
        if (is_temp && !arm_binds_ref(s, arm, sty)) {
            uint32_t *lifted = suspend_borrows(s, mark, arms_mark);
            body_ok = check_stmt(s, arm->body);
            resume_borrows(s, lifted, mark, arms_mark);
        } else {
            body_ok = check_stmt(s, arm->body);
        }
        pop_scope(s);
        if (!body_ok) {
            goto cleanup;
        }
        for (bi = 0; bi < pre_len; bi++) {
            accum[bi] |= s->moved.items[bi];
        }
    }
    for (ai = 0; ai < pre_len; ai++) {
        s->moved.items[ai] |= accum[ai];
    }
    if (!match_cov_complete(&cov)) {
        diag_set(s->diag, E0325, st->u.match_s.kw_offset, NULL);
        goto cleanup;
    }
    ok = true;

cleanup:
    free(pre_snap);
    free(accum);
    match_cov_free(&cov);
    if (is_temp) {
        s->active_matches = active.outer;
        release_scrutinee_borrows(s, sslot);
    }
    if (match_borrow_id != UINT32_MAX) {
        remove_borrow_id(s, match_borrow_id);
    }
    return ok;
}

/* Set the temporary borrows of one finished arm aside: the arms are
 * alternatives, so they do not conflict with each other, but an arm that
 * yields a reference keeps its borrows while the match result is in use. */
static void stash_arm_borrows(Sema *s, uint32_t mark, bool keep,
                              BorrowRec **stash, size_t *nstash,
                              size_t *cap) {
    size_t i;
    if (keep) {
        for (i = 0; i < s->nborrows; i++) {
            const BorrowRec *br = &s->borrows[i];
            if (br->is_match || br->is_lexical || br->id < mark) {
                continue;
            }
            if (*nstash == *cap) {
                size_t new_cap = *cap == 0 ? 8u : *cap * 2u;
                BorrowRec *tmp = NULL;
                if (new_cap > *cap &&
                    new_cap <= SIZE_MAX / sizeof(BorrowRec)) {
                    tmp = (BorrowRec *)realloc(*stash,
                                               new_cap * sizeof(BorrowRec));
                }
                if (tmp == NULL) {
                    internal_error_fatal("out of memory in match checking");
                }
                *stash = tmp;
                *cap = new_cap;
            }
            (*stash)[(*nstash)++] = *br;
        }
    }
    clear_temp_borrows_since(s, mark);
}

static bool check_match_expr(Sema *s, Expr *e, TypeId want, SType *out) {
    Expr *scr = e->u.match_e.scrutinee;
    TypeId sty = TID_INVALID;
    uint32_t sslot = 0;
    uint32_t flag_slot = UINT32_MAX;
    bool is_temp = false;
    uint32_t match_borrow_id = UINT32_MAX;
    MatchCoverage cov;
    RefOrigin scr_orig;
    DeferredMatchArm *deferred = NULL;
    size_t ndeferred = 0;
    size_t deferred_cap = 0;
    TypeId rty = want;
    size_t pre_len;
    uint32_t *pre_snap;
    uint32_t *accum;
    size_t ai;
    uint32_t mark = s->next_borrow_id;
    bool owned = false;
    BorrowRec *stash = NULL;
    size_t nstash = 0;
    size_t stash_cap = 0;
    uint32_t arms_mark;
    uint32_t *lifted = NULL;
    bool ok = false;

    if (want == TID_VOID) {
        diag_set(s->diag, E0356, e->span.offset,
                 "match expression cannot have type void");
        return false;
    }
    if (!prepare_match_scrutinee(s, scr, e->u.match_e.kw_offset, &sty,
                                 &sslot, &is_temp, &match_borrow_id,
                                 e->u.match_e.arms, e->u.match_e.narms,
                                 &flag_slot, &owned)) {
        return false;
    }
    arms_mark = s->next_borrow_id;
    e->u.match_e.scrutinee_slot = sslot;
    e->u.match_e.scrutinee_flag_slot = flag_slot;
    e->u.match_e.scrutinee_is_temp = is_temp;
    scr_orig = match_scrutinee_origin(s, scr, sty, sslot, is_temp);
    match_cov_init(&cov, s, sty);
    pre_len = s->local_types.len;
    pre_snap = moved_snapshot(s, pre_len);
    accum = (uint32_t *)xcalloc_or_fatal(pre_len == 0 ? 1 : pre_len,
                                         sizeof(uint32_t));

    for (ai = 0; ai < e->u.match_e.narms; ai++) {
        MatchArm *arm = &e->u.match_e.arms[ai];
        uint32_t arm_mark = s->next_borrow_id;
        size_t bi;
        moved_restore(s, pre_len, pre_snap);
        if (!check_match_pattern(s, arm, &cov, owned)) {
            goto cleanup;
        }
        push_scope(s);
        match_arm_bind(s, arm, sty, sslot, scr_orig,
                       flag_slot != UINT32_MAX);
        if (arm->guard != NULL) {
            if (!check_match_guard(s, arm, pre_len, pre_snap)) {
                pop_scope(s);
                goto cleanup;
            }
        }
        if (is_temp && !arm_binds_ref(s, arm, sty)) {
            lifted = suspend_borrows(s, mark, arms_mark);
        }
        if (rty != TID_INVALID) {
            if (!check_expr(s, arm->value, rty, E0356, SIZE_MAX)) {
                pop_scope(s);
                goto cleanup;
            }
        } else {
            SType vst;
            if (!synth(s, arm->value, &vst)) {
                pop_scope(s);
                goto cleanup;
            }
            if (vst.kind == SK_REAL) {
                if (vst.type == TID_VOID) {
                    diag_set(s->diag, E0356, arm->value->span.offset,
                             "match expression arm cannot have type void");
                    pop_scope(s);
                    goto cleanup;
                }
                rty = vst.type;
                if (!consume_value(s, arm->value)) {
                    pop_scope(s);
                    goto cleanup;
                }
            } else if (vst.kind == SK_INTLIT || vst.kind == SK_UNTYPED ||
                       vst.kind == SK_FLOATLIT ||
                       vst.kind == SK_UNTYPED_FLOAT) {
                if (ndeferred == deferred_cap) {
                    size_t new_cap = deferred_cap == 0 ? 8u
                                                       : deferred_cap * 2u;
                    DeferredMatchArm *tmp;
                    if (new_cap < deferred_cap ||
                        new_cap > SIZE_MAX / sizeof(DeferredMatchArm)) {
                        pop_scope(s);
                        internal_error_fatal(
                            "match arm table overflow");
                    }
                    tmp = (DeferredMatchArm *)realloc(
                        deferred, new_cap * sizeof(DeferredMatchArm));
                    if (tmp == NULL) {
                        pop_scope(s);
                        internal_error_fatal(
                            "out of memory in match checking");
                    }
                    deferred = tmp;
                    deferred_cap = new_cap;
                }
                deferred[ndeferred].arm = arm;
                deferred[ndeferred].is_float =
                    (vst.kind == SK_FLOATLIT ||
                     vst.kind == SK_UNTYPED_FLOAT);
                ndeferred++;
            }
        }
        pop_scope(s);
        resume_borrows(s, lifted, mark, arms_mark);
        lifted = NULL;
        stash_arm_borrows(s, arm_mark,
                          type_contains_ref(s, arm->value->resolved_type),
                          &stash, &nstash, &stash_cap);
        for (bi = 0; bi < pre_len; bi++) {
            accum[bi] |= s->moved.items[bi];
        }
    }
    if (type_contains_ref(s, rty)) {
        for (ai = 0; ai < nstash; ai++) {
            (void)add_borrow(s, stash[ai].target_slot, stash[ai].is_mut,
                             false);
        }
    } else {
        clear_temp_borrows_since(s, mark);
    }
    if (!match_cov_complete(&cov)) {
        diag_set(s->diag, E0325, e->u.match_e.kw_offset, NULL);
        goto cleanup;
    }
    if (rty == TID_INVALID) {
        bool first_float;
        size_t di;
        if (ndeferred == 0) {
            diag_set(s->diag, E0356, e->span.offset,
                     "match expression has no result type");
            goto cleanup;
        }
        first_float = deferred[0].is_float;
        for (di = 0; di < ndeferred; di++) {
            if (deferred[di].is_float != first_float) {
                diag_set(s->diag, E0356,
                         deferred[di].arm->value->span.offset,
                         "match arm type mismatch");
                goto cleanup;
            }
        }
        rty = first_float ? TID_F64 : TID_I32;
    }
    {
        size_t di;
        for (di = 0; di < ndeferred; di++) {
            if (!check_expr(s, deferred[di].arm->value, rty, E0356,
                            SIZE_MAX)) {
                goto cleanup;
            }
        }
    }
    for (ai = 0; ai < pre_len; ai++) {
        s->moved.items[ai] |= accum[ai];
    }
    set_real(e, rty);
    *out = make_real(rty);
    ok = true;

cleanup:
    resume_borrows(s, lifted, mark, arms_mark);
    free(pre_snap);
    free(accum);
    free(stash);
    free(deferred);
    match_cov_free(&cov);
    if (match_borrow_id != UINT32_MAX) {
        remove_borrow_id(s, match_borrow_id);
    }
    return ok;
}

typedef struct GotoPrepScope {
    struct GotoPrepScope *parent;
    uint8_t *decl;
    size_t nitems;
    size_t cap;
} GotoPrepScope;

typedef struct GotoPrepLabel {
    Ident name;
    Stmt *stmt;
    size_t offset;
    bool is_loop;
    GotoPrepScope *scope;
    size_t item_idx;
    uint32_t id;
    bool backward;
} GotoPrepLabel;

typedef struct GotoPrepUse {
    Stmt *stmt;
    Ident name;
    size_t label_offset;
    size_t kw_offset;
    GotoPrepScope **path_scopes;
    size_t *path_items;
    size_t path_len;
} GotoPrepUse;

typedef struct GotoPrep {
    Sema *s;
    GotoPrepLabel *labels;
    size_t nlabels;
    size_t labels_cap;
    GotoPrepUse *uses;
    size_t nuses;
    size_t uses_cap;
    uint32_t next_id;
    GotoPrepScope *frame_scopes[SEMA_MAX_SCOPES];
    size_t frame_items[SEMA_MAX_SCOPES];
    size_t depth;
    bool in_defer;
} GotoPrep;

static GotoPrepScope *goto_prep_new_scope(GotoPrep *gp,
                                          GotoPrepScope *parent) {
    GotoPrepScope *sc =
        (GotoPrepScope *)arena_alloc(gp->s->arena, sizeof(GotoPrepScope));
    sc->parent = parent;
    sc->decl = NULL;
    sc->nitems = 0;
    sc->cap = 0;
    return sc;
}

static void goto_prep_mark_item(GotoPrep *gp, GotoPrepScope *sc, size_t idx,
                                bool is_decl) {
    if (idx >= sc->cap) {
        size_t new_cap = sc->cap == 0 ? 16u : sc->cap * 2u;
        while (new_cap <= idx) {
            if (new_cap > SIZE_MAX / 2u) {
                new_cap = idx + 1u;
                break;
            }
            new_cap *= 2u;
        }
        sc->decl = (uint8_t *)arena_grow(gp->s->arena, sc->decl,
                                         sc->cap > sc->nitems ? sc->nitems
                                                              : sc->cap,
                                         new_cap, sizeof(uint8_t));
        sc->cap = new_cap;
    }
    if (idx + 1u > sc->nitems) {
        sc->nitems = idx + 1u;
    }
    if (is_decl) {
        sc->decl[idx] = 1;
    }
}

static bool goto_prep_scope_has_decl(const GotoPrepScope *sc, size_t idx) {
    if (sc == NULL || idx >= sc->nitems || sc->decl == NULL) {
        return false;
    }
    return sc->decl[idx] != 0;
}

static void goto_prep_set_label_id(Stmt *st, uint32_t id) {
    if (st->kind == ST_LABEL) {
        st->u.label_s.label_id = id;
    } else if (st->kind == ST_WHILE) {
        st->u.while_s.label_id = id;
    } else if (st->kind == ST_FOR) {
        st->u.for_s.label_id = id;
    } else if (st->kind == ST_LOOP) {
        st->u.loop_s.label_id = id;
    } else if (st->kind == ST_DO_WHILE) {
        st->u.do_s.label_id = id;
    }
}

static void goto_prep_set_backward(Stmt *st) {
    if (st->kind == ST_LABEL) {
        st->u.label_s.has_backward_goto = true;
    } else if (st->kind == ST_WHILE) {
        st->u.while_s.has_backward_goto = true;
    } else if (st->kind == ST_FOR) {
        st->u.for_s.has_backward_goto = true;
    } else if (st->kind == ST_LOOP) {
        st->u.loop_s.has_backward_goto = true;
    } else if (st->kind == ST_DO_WHILE) {
        st->u.do_s.has_backward_goto = true;
    }
}

static bool goto_prep_add_label(GotoPrep *gp, Ident name, size_t offset,
                                bool is_loop, Stmt *stmt,
                                GotoPrepScope *scope, size_t item_idx) {
    size_t i;
    for (i = 0; i < gp->nlabels; i++) {
        GotoPrepLabel *old = &gp->labels[i];
        if (!ident_eq(old->name, name)) {
            continue;
        }
        if (!is_loop && !old->is_loop) {
            diag_set(gp->s->diag, E0354, offset, "duplicate label");
            return false;
        }
        if (!is_loop && old->is_loop) {
            diag_set(gp->s->diag, E0354, offset,
                     "label conflicts with a loop label");
            return false;
        }
        if (is_loop && !old->is_loop) {
            diag_set(gp->s->diag, E0354, offset,
                     "loop label conflicts with a general label");
            return false;
        }
    }
    if (gp->nlabels == gp->labels_cap) {
        size_t new_cap = gp->labels_cap == 0 ? 8u : gp->labels_cap * 2u;
        gp->labels = (GotoPrepLabel *)arena_grow(
            gp->s->arena, gp->labels, gp->nlabels, new_cap,
            sizeof(GotoPrepLabel));
        gp->labels_cap = new_cap;
    }
    {
        GotoPrepLabel *lb = &gp->labels[gp->nlabels++];
        lb->name = name;
        lb->stmt = stmt;
        lb->offset = offset;
        lb->is_loop = is_loop;
        lb->scope = scope;
        lb->item_idx = item_idx;
        lb->id = gp->next_id++;
        lb->backward = false;
        goto_prep_set_label_id(stmt, lb->id);
    }
    return true;
}

static bool goto_prep_add_use(GotoPrep *gp, Stmt *st) {
    GotoPrepUse *u;
    size_t i;
    if (gp->in_defer) {
        diag_set(gp->s->diag, E0357, st->u.goto_s.kw_offset,
                 "goto is not allowed inside a defer body");
        return false;
    }
    if (gp->nuses == gp->uses_cap) {
        size_t new_cap = gp->uses_cap == 0 ? 8u : gp->uses_cap * 2u;
        gp->uses = (GotoPrepUse *)arena_grow(
            gp->s->arena, gp->uses, gp->nuses, new_cap,
            sizeof(GotoPrepUse));
        gp->uses_cap = new_cap;
    }
    u = &gp->uses[gp->nuses++];
    memset(u, 0, sizeof(*u));
    u->stmt = st;
    u->name = st->u.goto_s.label;
    u->label_offset = st->u.goto_s.label.offset;
    u->kw_offset = st->u.goto_s.kw_offset;
    u->path_len = gp->depth;
    if (gp->depth > 0) {
        u->path_scopes = (GotoPrepScope **)arena_alloc(
            gp->s->arena, gp->depth * sizeof(GotoPrepScope *));
        u->path_items = (size_t *)arena_alloc(
            gp->s->arena, gp->depth * sizeof(size_t));
        for (i = 0; i < gp->depth; i++) {
            u->path_scopes[i] = gp->frame_scopes[i];
            u->path_items[i] = gp->frame_items[i];
        }
    }
    return true;
}

static bool goto_prep_visit_stmt(GotoPrep *gp, Stmt *st,
                                 GotoPrepScope *scope, size_t item_idx);

static bool goto_prep_visit_block(GotoPrep *gp, Stmt *block,
                                  GotoPrepScope *scope) {
    size_t i;
    if (gp->depth >= SEMA_MAX_SCOPES) {
        internal_error_fatal("goto prepass scope overflow");
    }
    gp->frame_scopes[gp->depth] = scope;
    gp->frame_items[gp->depth] = 0;
    gp->depth++;
    for (i = 0; i < block->u.block.count; i++) {
        Stmt *item = block->u.block.items[i];
        gp->frame_items[gp->depth - 1] = i;
        goto_prep_mark_item(gp, scope, i,
                            item->kind == ST_LOCAL ||
                            item->kind == ST_CONST ||
                            item->kind == ST_DEFER);
        if (!goto_prep_visit_stmt(gp, item, scope, i)) {
            return false;
        }
    }
    gp->depth--;
    return true;
}

static bool goto_prep_visit_body(GotoPrep *gp, Stmt *body,
                                 GotoPrepScope *parent) {
    GotoPrepScope *child = goto_prep_new_scope(gp, parent);
    bool ok;
    if (body == NULL) {
        return true;
    }
    goto_prep_mark_item(gp, child, 0,
                        body->kind == ST_LOCAL || body->kind == ST_CONST ||
                        body->kind == ST_DEFER);
    if (gp->depth >= SEMA_MAX_SCOPES) {
        internal_error_fatal("goto prepass scope overflow");
    }
    gp->frame_scopes[gp->depth] = child;
    gp->frame_items[gp->depth] = 0;
    gp->depth++;
    ok = goto_prep_visit_stmt(gp, body, child, 0);
    gp->depth--;
    return ok;
}

static bool goto_prep_visit_stmt(GotoPrep *gp, Stmt *st,
                                 GotoPrepScope *scope, size_t item_idx) {
    size_t i;
    if (st == NULL) {
        return true;
    }
    switch (st->kind) {
    case ST_BLOCK: {
        GotoPrepScope *child = goto_prep_new_scope(gp, scope);
        return goto_prep_visit_block(gp, st, child);
    }
    case ST_IF:
        if (!goto_prep_visit_body(gp, st->u.if_s.then_stmt, scope)) {
            return false;
        }
        if (st->u.if_s.else_stmt != NULL &&
            !goto_prep_visit_body(gp, st->u.if_s.else_stmt, scope)) {
            return false;
        }
        return true;
    case ST_WHILE:
        if (st->u.while_s.has_label) {
            if (!goto_prep_add_label(gp, st->u.while_s.label,
                                     st->u.while_s.label.offset, true, st,
                                     scope, item_idx)) {
                return false;
            }
        }
        return goto_prep_visit_body(gp, st->u.while_s.body, scope);
    case ST_FOR:
        if (st->u.for_s.has_label) {
            if (!goto_prep_add_label(gp, st->u.for_s.label,
                                     st->u.for_s.label.offset, true, st,
                                     scope, item_idx)) {
                return false;
            }
        }
        return goto_prep_visit_body(gp, st->u.for_s.body, scope);
    case ST_LOOP:
        if (st->u.loop_s.has_label) {
            if (!goto_prep_add_label(gp, st->u.loop_s.label,
                                     st->u.loop_s.label.offset, true, st,
                                     scope, item_idx)) {
                return false;
            }
        }
        return goto_prep_visit_body(gp, st->u.loop_s.body, scope);
    case ST_DO_WHILE:
        if (st->u.do_s.has_label) {
            if (!goto_prep_add_label(gp, st->u.do_s.label,
                                     st->u.do_s.label.offset, true, st,
                                     scope, item_idx)) {
                return false;
            }
        }
        return goto_prep_visit_body(gp, st->u.do_s.body, scope);
    case ST_MATCH:
        for (i = 0; i < st->u.match_s.narms; i++) {
            if (!goto_prep_visit_body(gp, st->u.match_s.arms[i].body,
                                      scope)) {
                return false;
            }
        }
        return true;
    case ST_UNCHECKED:
        return goto_prep_visit_stmt(gp, st->u.unchecked_s.body, scope,
                                    item_idx);
    case ST_DEFER: {
        bool old = gp->in_defer;
        bool ok;
        gp->in_defer = true;
        ok = goto_prep_visit_body(gp, st->u.defer_s.body, scope);
        gp->in_defer = old;
        return ok;
    }
    case ST_LABEL:
        if (!goto_prep_add_label(gp, st->u.label_s.label,
                                 st->u.label_s.label.offset, false, st,
                                 scope, item_idx)) {
            return false;
        }
        return goto_prep_visit_stmt(gp, st->u.label_s.body, scope, item_idx);
    case ST_GOTO:
        return goto_prep_add_use(gp, st);
    default:
        return true;
    }
}

static bool sema_prepare_gotos(Sema *s, FunctionDecl *fn) {
    GotoPrep gp;
    GotoPrepScope *root;
    size_t ui;
    size_t li;
    memset(&gp, 0, sizeof(gp));
    gp.s = s;
    gp.next_id = 1;
    if (fn->body == NULL || fn->body->kind != ST_BLOCK) {
        return true;
    }
    root = goto_prep_new_scope(&gp, NULL);
    if (!goto_prep_visit_block(&gp, fn->body, root)) {
        return false;
    }
    for (ui = 0; ui < gp.nuses; ui++) {
        GotoPrepUse *u = &gp.uses[ui];
        GotoPrepLabel *target = NULL;
        size_t matches = 0;
        size_t fi;
        size_t stop;
        size_t source_item;
        bool forward_decl = false;
        for (li = 0; li < gp.nlabels; li++) {
            if (!ident_eq(gp.labels[li].name, u->name)) {
                continue;
            }
            matches++;
            target = &gp.labels[li];
        }
        if (matches == 0) {
            diag_set(s->diag, E0354, u->label_offset, "unknown goto label");
            return false;
        }
        if (matches > 1) {
            diag_set(s->diag, E0354, u->label_offset,
                     "ambiguous goto label");
            return false;
        }
        stop = u->path_len;
        if (stop == 0 || u->path_scopes[stop - 1] == NULL) {
            diag_set(s->diag, E0361, u->kw_offset,
                     "goto has no enclosing statement scope");
            return false;
        }
        for (fi = 0; fi < u->path_len; fi++) {
            if (u->path_scopes[fi] == target->scope) {
                break;
            }
        }
        if (fi >= u->path_len) {
            diag_set(s->diag, E0361, u->kw_offset,
                     "goto cannot jump into a nested scope");
            return false;
        }
        source_item = u->path_items[fi];
        if (source_item >= target->item_idx) {
            size_t k;
            for (k = target->item_idx; k <= source_item; k++) {
                if (goto_prep_scope_has_decl(target->scope, k)) {
                    diag_set(s->diag, E0361, u->kw_offset,
                             "goto would re-enter a local, constant, or defer declaration");
                    return false;
                }
            }
            target->backward = true;
        } else {
            size_t k;
            for (k = source_item + 1u; k < target->item_idx; k++) {
                if (goto_prep_scope_has_decl(target->scope, k)) {
                    forward_decl = true;
                    break;
                }
            }
            if (forward_decl) {
                diag_set(s->diag, E0361, u->kw_offset,
                         "goto would bypass a local, constant, or defer declaration");
                return false;
            }
        }
        u->stmt->u.goto_s.label_id = target->id;
    }
    for (li = 0; li < gp.nlabels; li++) {
        if (gp.labels[li].backward) {
            goto_prep_set_backward(gp.labels[li].stmt);
        }
    }
    return true;
}

static void carry_enter(Sema *s, size_t outer_slots) {
    if (s->carry_top >= 2u * SEMA_MAX_LOOPS) {
        internal_error_fatal("loop region overflow");
    }
    s->carry[s->carry_top].outer_slots = outer_slots;
    s->carry[s->carry_top].first_borrow = s->next_borrow_id;
    s->carry_top++;
}

static bool sema_enter_loop(Sema *s, size_t pre_len, bool has_label,
                            Ident label, uint32_t loop_id) {
    size_t i;
    if (s->loop_top >= SEMA_MAX_LOOPS) {
        internal_error_fatal("loop stack overflow");
    }
    if (has_label) {
        for (i = s->loop_top; i > 0; i--) {
            if (s->loop_has_label[i - 1] &&
                ident_eq(s->loop_labels[i - 1], label)) {
                diag_set(s->diag, E0354, label.offset,
                         "duplicate loop label");
                return false;
            }
        }
    }
    s->loop_limits[s->loop_top] = pre_len;
    s->loop_has_label[s->loop_top] = has_label ? 1u : 0u;
    s->loop_labels[s->loop_top] = label;
    s->loop_ids[s->loop_top] = loop_id;
    s->loop_carry[s->loop_top] = s->carry_top;
    s->loop_top++;
    carry_enter(s, pre_len);
    s->loop_depth++;
    return true;
}

static void sema_leave_loop(Sema *s) {
    if (s->loop_top > 0) {
        s->loop_top--;
        s->carry_top = s->loop_carry[s->loop_top];
    }
    if (s->loop_depth > 0) {
        s->loop_depth--;
    }
}

static bool sema_resolve_jump(Sema *s, Stmt *st) {
    size_t i;
    if (st->u.jump.has_label) {
        for (i = s->loop_top; i > 0; i--) {
            if (s->loop_has_label[i - 1] &&
                ident_eq(s->loop_labels[i - 1], st->u.jump.label)) {
                st->u.jump.target_loop_id = s->loop_ids[i - 1];
                break;
            }
        }
        if (i == 0) {
            diag_set(s->diag, E0354, st->u.jump.label.offset,
                     "unknown loop label");
            return false;
        }
    } else {
        if (s->loop_top == 0 || s->loop_depth == 0) {
            diag_set(s->diag, E0309, st->u.jump.kw_offset, NULL);
            return false;
        }
        st->u.jump.target_loop_id = s->loop_ids[s->loop_top - 1];
    }
    if (s->defer_top > 0) {
        size_t target_idx = SIZE_MAX;
        size_t di;
        for (di = 0; di < s->loop_top; di++) {
            if (s->loop_ids[di] == st->u.jump.target_loop_id) {
                target_idx = di;
                break;
            }
        }
        if (target_idx == SIZE_MAX ||
            target_idx < s->defers[s->defer_top - 1].loop_watermark) {
            diag_set(s->diag, E0357, st->u.jump.kw_offset,
                     "break or continue cannot transfer control out of a defer body");
            return false;
        }
    }
    return true;
}

static bool check_defer(Sema *s, Stmt *st) {
    size_t cutoff = s->local_types.len;
    uint32_t *snap = moved_snapshot(s, cutoff);
    NllBlockCtx *saved_nll = s->nll_ctx;
    bool ok;
    if (s->defer_top >= SEMA_MAX_DEFERS) {
        internal_error_fatal("defer nesting overflow");
    }
    s->defers[s->defer_top].cutoff = cutoff;
    s->defers[s->defer_top].loop_watermark = s->loop_top;
    s->defer_top++;
    s->nll_ctx = NULL;
    ok = check_stmt(s, st->u.defer_s.body);
    s->nll_ctx = saved_nll;
    s->defer_top--;
    moved_restore(s, cutoff, snap);
    free(snap);
    return ok;
}

static bool check_select_stmt(Sema *s, Stmt *st) {
    size_t i;
    size_t pre_len;
    uint32_t *base_snap;
    uint32_t *pre_snap;
    uint32_t *accum;
    bool seen_default = false;
    if (st->u.select_s.narms == 0) {
        diag_set(s->diag, E0372, st->u.select_s.kw_offset,
                 "select requires at least one arm");
        return false;
    }
    st->u.select_s.index_slot = alloc_slot(s, TID_I64);
    for (i = 0; i < st->u.select_s.narms; i++) {
        SelectArm *arm = &st->u.select_s.arms[i];
        Expr *act = arm->action;
        Expr *arg0 = NULL;
        TypeId h = TID_INVALID;
        TypeId t = TID_INVALID;
        if (act == NULL) {
            internal_error_fatal("missing select arm action");
        }
        if (act->kind == EX_VAR &&
            ident_eq_cstr(act->u.var.name, "default", 7)) {
            if (seen_default) {
                diag_set(s->diag, E0372, act->span.offset,
                         "duplicate default arm in select");
                return false;
            }
            seen_default = true;
            arm->kind = SELECT_DEFAULT;
            arm->chan_type = TID_INVALID;
            arm->payload_type = TID_INVALID;
            set_real(act, TID_VOID);
        } else if (act->kind == EX_CALL &&
                   act->u.call.ntype_args == 0 &&
                   (ident_eq_cstr(act->u.call.callee, "chan_recv", 9) ||
                    ident_eq_cstr(act->u.call.callee, "chan_send", 9) ||
                    ident_eq_cstr(act->u.call.callee, "chan_closed", 11))) {
            bool is_recv = ident_eq_cstr(act->u.call.callee, "chan_recv", 9);
            bool is_send = ident_eq_cstr(act->u.call.callee, "chan_send", 9);
            size_t wantn = (is_recv || is_send) ? 2u : 1u;
            if (act->u.call.nargs != wantn) {
                diag_set(s->diag, E0305, act->u.call.callee.offset, NULL);
                return false;
            }
            arg0 = act->u.call.args[0];
            if (!synth_handle_arg(s, arg0, TY_CHAN, &h, &t)) {
                if (s->diag->code == DIAG_NONE) {
                    diag_set(s->diag, E0372, arg0->span.offset,
                             "select arm requires a channel");
                }
                return false;
            }
            if (is_recv) {
                TypeId ref_ty = intern_ref(s, t, true);
                if (!check_expr(s, act->u.call.args[1], ref_ty, E0306,
                                SIZE_MAX)) {
                    return false;
                }
                arm->kind = SELECT_RECV;
            } else if (is_send) {
                if (!check_expr(s, act->u.call.args[1], t, E0306,
                                SIZE_MAX)) {
                    return false;
                }
                arm->kind = SELECT_SEND;
            } else {
                arm->kind = SELECT_CLOSED;
            }
            arm->chan_type = h;
            arm->payload_type = t;
            act->call_is_builtin = true;
            set_real(act, TID_BOOL);
        } else {
            diag_set(s->diag, E0372, act->span.offset,
                     "select arm must be chan_recv(c, &mut v), chan_send(c, v), chan_closed(c), or default");
            return false;
        }
        clear_temp_borrows(s);
    }
    clear_temp_borrows(s);
    pre_len = s->local_types.len;
    base_snap = moved_snapshot(s, pre_len);
    pre_snap = moved_snapshot(s, pre_len);
    accum = (uint32_t *)calloc(pre_len == 0 ? 1u : pre_len, sizeof(uint32_t));
    if (accum == NULL) {
        free(base_snap);
        free(pre_snap);
        internal_error_fatal("out of memory checking select");
    }
    for (i = 0; i < st->u.select_s.narms; i++) {
        SelectArm *arm = &st->u.select_s.arms[i];
        moved_restore(s, pre_len, pre_snap);
        if (!check_stmt(s, arm->body)) {
            free(base_snap);
            free(pre_snap);
            free(accum);
            return false;
        }
        {
            size_t bi;
            for (bi = 0; bi < pre_len; bi++) {
                accum[bi] |= s->moved.items[bi];
            }
        }
    }
    moved_restore(s, pre_len, base_snap);
    {
        size_t bi;
        for (bi = 0; bi < pre_len; bi++) {
            s->moved.items[bi] |= accum[bi];
        }
    }
    free(base_snap);
    free(pre_snap);
    free(accum);
    return true;
}

static bool check_stmt_inner(Sema *s, Stmt *st) {
    switch (st->kind) {
    case ST_BLOCK:
        push_scope(s);
        if (!check_block_items(s, st)) {
            pop_scope(s);
            return false;
        }
        pop_scope(s);
        return true;
    case ST_LOCAL:
        return check_local_decl(s, st);
    case ST_CONST:
        return check_const_stmt(s, st);
    case ST_IF: {
        size_t pre_len;
        uint32_t *pre_snap;
        uint32_t *then_moved;
        size_t i;
        if (!check_expr(s, st->u.if_s.cond, TID_BOOL, E0307, SIZE_MAX)) {
            return false;
        }
        clear_temp_borrows(s);
        pre_len = s->local_types.len;
        pre_snap = moved_snapshot(s, pre_len);
        if (!check_stmt(s, st->u.if_s.then_stmt)) {
            free(pre_snap);
            return false;
        }
        then_moved = moved_snapshot(s, pre_len);
        moved_restore(s, pre_len, pre_snap);
        if (st->u.if_s.else_stmt != NULL) {
            if (!check_stmt(s, st->u.if_s.else_stmt)) {
                free(pre_snap);
                free(then_moved);
                return false;
            }
        }
        for (i = 0; i < pre_len; i++) {
            s->moved.items[i] |= then_moved[i];
        }
        free(pre_snap);
        free(then_moved);
        return true;
    }
    case ST_FOR: {
        size_t pre_len;
        uint32_t *pre_snap;
        size_t ci;
        pre_len = s->local_types.len;
        if (!sema_enter_loop(s, pre_len, st->u.for_s.has_label,
                             st->u.for_s.label, st->u.for_s.loop_id)) {
            return false;
        }
        if (st->u.for_s.has_backward_goto) {
            if (s->goto_top >= SEMA_MAX_LOOPS) {
                internal_error_fatal("goto barrier overflow");
            }
            s->goto_limits[s->goto_top++] = pre_len;
        }
        push_scope(s);
        pre_snap = moved_snapshot(s, pre_len);
        if (st->u.for_s.init != NULL) {
            NllBlockCtx *saved_nll = s->nll_ctx;
            bool ok_init;
            s->nll_ctx = NULL;
            ok_init = check_stmt_inner(s, st->u.for_s.init);
            s->nll_ctx = saved_nll;
            if (!ok_init) {
                sema_leave_loop(s);
                pop_scope(s);
                free(pre_snap);
                return false;
            }
            clear_temp_borrows(s);
            /* The initializer runs once; its variables live across rounds. */
            s->carry_top--;
            carry_enter(s, s->local_types.len);
        }
        for (ci = 0; ci < st->u.for_s.nclauses; ci++) {
            ContractClause *cl = &st->u.for_s.clauses[ci];
            if (!check_contract_clause(s, cl, false, false)) {
                sema_leave_loop(s);
                pop_scope(s);
                free(pre_snap);
                return false;
            }
            cl->index = s->contract_counts[cl->kind]++;
            if (cl->kind == CONTRACT_DECREASES) {
                TypeId mt = cl->expr->resolved_type;
                cl->slot = alloc_slot(s, mt);
                cl->temp_slot = alloc_slot(s, mt);
            }
        }
        if (!check_expr(s, st->u.for_s.cond, TID_BOOL, E0307, SIZE_MAX)) {
            sema_leave_loop(s);
            pop_scope(s);
            free(pre_snap);
            return false;
        }
        clear_temp_borrows(s);
        if (!check_stmt(s, st->u.for_s.body)) {
            sema_leave_loop(s);
            pop_scope(s);
            free(pre_snap);
            return false;
        }
        if (st->u.for_s.step != NULL) {
            if (!check_stmt(s, st->u.for_s.step)) {
                sema_leave_loop(s);
                pop_scope(s);
                free(pre_snap);
                return false;
            }
        }
        sema_leave_loop(s);
        pop_scope(s);
        moved_restore(s, pre_len, pre_snap);
        free(pre_snap);
        return true;
    }
    case ST_WHILE: {
        size_t pre_len;
        uint32_t *pre_snap;
        size_t ci;
        pre_len = s->local_types.len;
        if (!sema_enter_loop(s, pre_len, st->u.while_s.has_label,
                             st->u.while_s.label, st->u.while_s.loop_id)) {
            return false;
        }
        if (st->u.while_s.has_backward_goto) {
            if (s->goto_top >= SEMA_MAX_LOOPS) {
                internal_error_fatal("goto barrier overflow");
            }
            s->goto_limits[s->goto_top++] = pre_len;
        }
        for (ci = 0; ci < st->u.while_s.nclauses; ci++) {
            ContractClause *cl = &st->u.while_s.clauses[ci];
            if (!check_contract_clause(s, cl, false, false)) {
                sema_leave_loop(s);
                return false;
            }
            cl->index = s->contract_counts[cl->kind]++;
            if (cl->kind == CONTRACT_DECREASES) {
                TypeId mt = cl->expr->resolved_type;
                cl->slot = alloc_slot(s, mt);
                cl->temp_slot = alloc_slot(s, mt);
            }
        }
        pre_snap = moved_snapshot(s, pre_len);
        if (!check_expr(s, st->u.while_s.cond, TID_BOOL, E0307, SIZE_MAX)) {
            sema_leave_loop(s);
            free(pre_snap);
            return false;
        }
        clear_temp_borrows(s);
        if (!check_stmt(s, st->u.while_s.body)) {
            sema_leave_loop(s);
            free(pre_snap);
            return false;
        }
        sema_leave_loop(s);
        moved_restore(s, pre_len, pre_snap);
        free(pre_snap);
        return true;
    }
    case ST_LOOP: {
        size_t pre_len = s->local_types.len;
        uint32_t *pre_snap;
        if (!sema_enter_loop(s, pre_len, st->u.loop_s.has_label,
                             st->u.loop_s.label, st->u.loop_s.loop_id)) {
            return false;
        }
        if (st->u.loop_s.has_backward_goto) {
            if (s->goto_top >= SEMA_MAX_LOOPS) {
                internal_error_fatal("goto barrier overflow");
            }
            s->goto_limits[s->goto_top++] = pre_len;
        }
        pre_snap = moved_snapshot(s, pre_len);
        if (!check_stmt(s, st->u.loop_s.body)) {
            sema_leave_loop(s);
            free(pre_snap);
            return false;
        }
        sema_leave_loop(s);
        moved_restore(s, pre_len, pre_snap);
        free(pre_snap);
        return true;
    }
    case ST_DO_WHILE: {
        size_t pre_len = s->local_types.len;
        uint32_t *pre_snap;
        if (!sema_enter_loop(s, pre_len, st->u.do_s.has_label,
                             st->u.do_s.label, st->u.do_s.loop_id)) {
            return false;
        }
        if (st->u.do_s.has_backward_goto) {
            if (s->goto_top >= SEMA_MAX_LOOPS) {
                internal_error_fatal("goto barrier overflow");
            }
            s->goto_limits[s->goto_top++] = pre_len;
        }
        pre_snap = moved_snapshot(s, pre_len);
        if (!check_stmt(s, st->u.do_s.body)) {
            sema_leave_loop(s);
            free(pre_snap);
            return false;
        }
        if (!check_expr(s, st->u.do_s.cond, TID_BOOL, E0307, SIZE_MAX)) {
            sema_leave_loop(s);
            free(pre_snap);
            return false;
        }
        clear_temp_borrows(s);
        sema_leave_loop(s);
        moved_restore(s, pre_len, pre_snap);
        free(pre_snap);
        return true;
    }
    case ST_RETURN:
        if (s->defer_top > 0) {
            diag_set(s->diag, E0357, st->u.return_s.kw_offset,
                     "return cannot transfer control out of a defer body");
            return false;
        }
        if (st->u.return_s.value == NULL) {
            if (s->cur_ret != TID_VOID) {
                diag_set(s->diag, E0308, st->u.return_s.kw_offset, NULL);
                return false;
            }
            return true;
        }
        if (s->cur_ret == TID_VOID) {
            diag_set(s->diag, E0308, st->u.return_s.kw_offset, NULL);
            return false;
        }
        if (!check_expr(s, st->u.return_s.value, s->cur_ret, E0308,
                        SIZE_MAX)) {
            return false;
        }
        if (type_is_ref_id(s, s->cur_ret)) {
            Expr *root = unwrap_group_expr(st->u.return_s.value);
            RefOrigin ro = expr_ref_origin(s, root);
            bool place = root != NULL && !expr_place_has_call(root) &&
                         (root->kind == EX_VAR ||
                          root->kind == EX_FIELD ||
                          root->kind == EX_INDEX ||
                          (root->kind == EX_UNARY &&
                           root->u.unary.op == UNARY_DEREF));
            if (root != NULL &&
                (root->kind == EX_BORROW || root->kind == EX_CALL ||
                 root->kind == EX_METHOD_CALL)) {
                place = true;
            }
            if (!place || root == NULL || root->is_global ||
                !type_is_ref_id(s, root->resolved_type) ||
                !ro.has_ref || ro.local) {
                diag_set(s->diag, E0408,
                         st->u.return_s.value->span.offset,
                         "returned reference must derive from a reference parameter");
                return false;
            }
        } else if (type_is_slice_id(s, s->cur_ret)) {
            Expr *root = unwrap_group_expr(st->u.return_s.value);
            bool ok = false;
            if (root != NULL && root->kind == EX_ARRAY_LIT) {
                ok = true;
            } else if (root != NULL && root->kind == EX_VAR &&
                       type_is_slice_id(s, root->resolved_type) &&
                       ref_slot_external(s, root->local_slot)) {
                ok = true;
            } else if (root != NULL && root->kind == EX_SLICE) {
                Expr *base = root->u.slice.base;
                if (base != NULL && base->kind == EX_VAR &&
                    type_is_slice_id(s, base->resolved_type) &&
                    ref_slot_external(s, base->local_slot)) {
                    ok = true;
                } else if (base != NULL && base->kind == EX_ARRAY_LIT) {
                    ok = true;
                }
            }
            if (!ok) {
                diag_set(s->diag, E0408,
                         st->u.return_s.value->span.offset,
                         "returned slice must derive from a slice parameter or slice literal");
                return false;
            }
        } else if (type_contains_ref(s, s->cur_ret)) {
            RefOrigin ro = expr_ref_origin(s, st->u.return_s.value);
            if (ro.has_ref && ro.local) {
                diag_set(s->diag, E0408,
                         st->u.return_s.value->span.offset,
                         "returned value may contain a reference to local storage");
                return false;
            }
        }
        return true;
    case ST_BREAK:
    case ST_CONTINUE:
        return sema_resolve_jump(s, st);
    case ST_DEFER:
        return check_defer(s, st);
    case ST_LABEL: {
        bool ok;
        if (st->u.label_s.has_backward_goto) {
            if (s->goto_top >= SEMA_MAX_LOOPS) {
                internal_error_fatal("goto barrier overflow");
            }
            s->goto_limits[s->goto_top++] = s->local_types.len;
            carry_enter(s, s->local_types.len);
        }
        ok = check_stmt(s, st->u.label_s.body);
        return ok;
    }
    case ST_GOTO:
        if (s->defer_top > 0) {
            diag_set(s->diag, E0357, st->u.goto_s.kw_offset,
                     "goto cannot transfer control out of a defer body");
            return false;
        }
        if (st->u.goto_s.label_id == 0) {
            internal_error_fatal("goto was not resolved during preparation");
        }
        return true;
    case ST_ASSIGN:
        return check_assign(s, st);
    case ST_EXPR: {
        SType stv;
        if (!synth(s, st->u.expr_s.expr, &stv)) {
            return false;
        }
        if (stv.kind == SK_INTLIT || stv.kind == SK_UNTYPED) {
            if (!check_expr(s, st->u.expr_s.expr, TID_I32, E0304,
                            SIZE_MAX)) {
                return false;
            }
            return true;
        }
        if (!consume_value(s, st->u.expr_s.expr)) {
            return false;
        }
        if (type_kind(s, st->u.expr_s.expr->resolved_type) == TY_THREAD) {
            diag_set(s->diag, E0331, st->u.expr_s.expr->span.offset, NULL);
            return false;
        }
        return true;
    }
    case ST_MATCH:
        return check_match(s, st);
    case ST_UNCHECKED: {
        size_t ui;
        if (st->u.unchecked_s.proof == NULL ||
            st->u.unchecked_s.proof_len == 0) {
            diag_set(s->diag, E0350, st->u.unchecked_s.proof_offset,
                     "unchecked requires a non-empty invariant/proof annotation");
            return false;
        }
        for (ui = 0; ui < st->u.unchecked_s.proof_len; ui++) {
            if (st->u.unchecked_s.proof[ui] == 0) {
                diag_set(s->diag, E0350, st->u.unchecked_s.proof_offset,
                         "unchecked annotation must not contain NUL");
                return false;
            }
            if (st->u.unchecked_s.proof[ui] < 0x20u ||
                st->u.unchecked_s.proof[ui] == 0x7Fu) {
                diag_set(s->diag, E0350, st->u.unchecked_s.proof_offset,
                         "unchecked annotation must be printable");
                return false;
            }
        }
        s->unchecked_depth++;
        {
            bool ok = check_stmt(s, st->u.unchecked_s.body);
            s->unchecked_depth--;
            return ok;
        }
    }
    case ST_THROW: {
        TypeId err;
        if (s->defer_top > 0) {
            diag_set(s->diag, E0357, st->u.throw_s.kw_offset,
                     "throw cannot transfer control out of a defer body");
            return false;
        }
        if (s->cur_fn != NULL && s->cur_fn->is_drop) {
            diag_set(s->diag, E0369, st->u.throw_s.kw_offset,
                     "cannot throw from a destructor");
            return false;
        }
        if (!error_type_lookup(s, st->u.throw_s.kw_offset, &err)) {
            return false;
        }
        return check_expr(s, st->u.throw_s.value, err, E0369, SIZE_MAX);
    }
    case ST_TRY: {
        TypeId err;
        size_t pre_len;
        uint32_t *pre_snap;
        uint32_t *try_snap;
        uint32_t *catch_snap;
        uint32_t slot;
        size_t mi;
        if (s->defer_top > 0) {
            diag_set(s->diag, E0357, st->u.try_s.kw_offset,
                     "try cannot transfer control out of a defer body");
            return false;
        }
        if (s->cur_fn != NULL && s->cur_fn->is_drop) {
            diag_set(s->diag, E0369, st->u.try_s.kw_offset,
                     "try is not allowed in a destructor");
            return false;
        }
        if (!error_type_lookup(s, st->u.try_s.kw_offset, &err)) {
            return false;
        }
        pre_len = s->local_types.len;
        pre_snap = moved_snapshot(s, pre_len);
        if (!check_stmt(s, st->u.try_s.body)) {
            free(pre_snap);
            return false;
        }
        try_snap = moved_snapshot(s, pre_len);
        moved_restore(s, pre_len, pre_snap);
        push_scope(s);
        slot = alloc_slot(s, err);
        st->u.try_s.catch_slot = slot;
        scope_add(s, &s->scopes[s->scope_count - 1],
                  st->u.try_s.catch_name, err, slot);
        if (!check_stmt(s, st->u.try_s.catch_body)) {
            pop_scope(s);
            free(pre_snap);
            free(try_snap);
            return false;
        }
        pop_scope(s);
        catch_snap = moved_snapshot(s, pre_len);
        for (mi = 0; mi < pre_len; mi++) {
            s->moved.items[mi] |= try_snap[mi] | catch_snap[mi];
        }
        free(pre_snap);
        free(try_snap);
        free(catch_snap);
        return true;
    }
    case ST_SCOPE: {
        size_t cutoff = s->local_types.len;
        bool ok;
        if (s->thread_scope_top >= SEMA_MAX_THREAD_SCOPES) {
            diag_set(s->diag, E0205, st->span.offset,
                     "scope nesting limit exceeded");
            return false;
        }
        s->scope_cutoff[s->thread_scope_top] = cutoff;
        s->scope_borrow_depth[s->thread_scope_top] =
            (uint32_t)(s->scope_count + 1);
        s->thread_scope_top++;
        ok = check_stmt(s, st->u.scope_s.body);
        s->thread_scope_top--;
        return ok;
    }
    case ST_SELECT:
        return check_select_stmt(s, st);
    case ST_EMPTY:
        return true;
    }
    internal_error_fatal("unknown statement kind");
    return false;
}

static bool check_stmt(Sema *s, Stmt *st) {
    if (!check_stmt_inner(s, st)) {
        return false;
    }
    clear_temp_borrows(s);
    return true;
}

static FunctionDecl *trait_method_lookup(const TraitDecl *td, Ident name) {
    size_t i;
    if (td == NULL) {
        return NULL;
    }
    for (i = 0; i < td->nmethods; i++) {
        if (ident_eq(td->methods[i]->name, name)) {
            return td->methods[i];
        }
    }
    return NULL;
}

static bool trait_cycle_dfs(Sema *s, TraitDecl *td, uint8_t *state,
                            size_t depth) {
    size_t i;
    if (depth > 64u) {
        diag_set(s->diag, E0367, td->name_offset,
                 "recursive trait constraint");
        return false;
    }
    state[td->index] = 1u;
    for (i = 0; i < td->nsupertraits; i++) {
        TraitBoundRef *b = &td->supertraits[i];
        TraitDecl *st = trait_lookup_name(s, b->name);
        if (st == NULL) {
            continue;
        }
        if (state[st->index] == 1u) {
            diag_set(s->diag, E0367, b->offset,
                     "recursive trait supertrait constraint");
            return false;
        }
        if (state[st->index] == 0u &&
            !trait_cycle_dfs(s, st, state, depth + 1u)) {
            return false;
        }
    }
    state[td->index] = 2u;
    return true;
}

static bool typeref_mentions_param(const TypeRef *tr,
                                   GenericParamDecl *params, size_t nparams,
                                   Ident name) {
    size_t i;
    if (tr->is_named && ident_eq(tr->name, name)) {
        return true;
    }
    for (i = 0; i < tr->ntype_args; i++) {
        if (typeref_mentions_param(&tr->type_args[i], params, nparams,
                                   name)) {
            return true;
        }
    }
    return false;
}

static bool typeref_shape_equal(const TypeRef *a, const TypeRef *b) {
    size_t i;
    if (a->is_ref != b->is_ref || a->ref_mut != b->ref_mut ||
        a->is_slice != b->is_slice || a->is_ptr != b->is_ptr ||
        a->ptr_mut != b->ptr_mut || a->is_array != b->is_array ||
        a->is_named != b->is_named || a->is_fn != b->is_fn ||
        a->is_projection != b->is_projection ||
        a->array_len != b->array_len ||
        a->ntype_args != b->ntype_args) {
        return false;
    }
    if (a->is_named) {
        if (!ident_eq(a->name, b->name)) {
            return false;
        }
    } else if (a->builtin != b->builtin) {
        return false;
    }
    if (a->is_projection && !ident_eq(a->projection, b->projection)) {
        return false;
    }
    for (i = 0; i < a->ntype_args; i++) {
        if (!typeref_shape_equal(&a->type_args[i], &b->type_args[i])) {
            return false;
        }
    }
    return true;
}

/* Put the `&`, `[]`, `*` or `[N]` written around a type parameter back around
 * the type that replaced it. */
static bool typeref_rewrap(const TypeRef *in, TypeRef *out) {
    if (!in->is_ref && !in->is_slice && !in->is_ptr && !in->is_array) {
        return true;
    }
    if (out->is_ref || out->is_slice || out->is_ptr || out->is_array ||
        out->is_fn) {
        return false;
    }
    out->is_ref = in->is_ref;
    out->ref_mut = in->ref_mut;
    out->is_slice = in->is_slice;
    out->is_ptr = in->is_ptr;
    out->ptr_mut = in->ptr_mut;
    out->is_array = in->is_array;
    out->array_len = in->array_len;
    return true;
}

static bool subst_impl_typeref(Sema *s, ImplDecl *impl, const TypeRef *in,
                               GenericParamDecl *tparams, size_t ntparams,
                               TypeRef *out, size_t depth) {
    int idx;
    size_t i;
    if (depth > 32u) {
        return false;
    }
    *out = *in;
    out->resolved = TID_INVALID;
    out->type_args = NULL;
    out->ntype_args = 0;
    out->fn_params = NULL;
    out->fn_ret = NULL;
    if (in->is_projection) {
        if (in->is_named && ident_eq_cstr(in->name, "Self", 4)) {
            const AssocTypeBinding *ab =
                impl_assoc_binding_lookup(impl, in->projection);
            if (ab != NULL) {
                return subst_impl_typeref(s, impl, &ab->type, tparams,
                                          ntparams, out, depth + 1u);
            }
            if (impl->trait != NULL) {
                TraitDecl *dt = trait_declaring_assoc(s, impl->trait,
                                                      in->projection, 0);
                if (dt != NULL && dt != impl->trait) {
                    size_t ci;
                    for (ci = 0; ci < s->prog->nimpls; ci++) {
                        ImplDecl *cand = s->prog->impls[ci];
                        TraitDecl *ct = cand->trait != NULL
                                            ? cand->trait
                                            : trait_lookup_name(
                                                  s, cand->trait_name);
                        const AssocTypeBinding *cab;
                        if (cand->is_inherent || ct != dt) {
                            continue;
                        }
                        cab = impl_assoc_binding_lookup(cand,
                                                        in->projection);
                        if (cab == NULL) {
                            continue;
                        }
                        if (!typeref_shape_equal(&cand->target,
                                                 &impl->target)) {
                            continue;
                        }
                        return subst_impl_typeref(s, cand, &cab->type, NULL,
                                                  0, out, depth + 1u);
                    }
                }
            }
            return false;
        }
        if (in->ntype_args > 0) {
            out->type_args = (TypeRef *)arena_alloc(
                s->arena, in->ntype_args * sizeof(TypeRef));
            for (i = 0; i < in->ntype_args; i++) {
                if (!subst_impl_typeref(s, impl, &in->type_args[i], tparams,
                                        ntparams, &out->type_args[i],
                                        depth + 1u)) {
                    return false;
                }
            }
            out->ntype_args = in->ntype_args;
        }
        return true;
    }
    if (in->is_named) {
        if (ident_eq_cstr(in->name, "Self", 4) && in->ntype_args == 0) {
            return subst_impl_typeref(s, impl, &impl->target, NULL, 0, out,
                                      depth + 1u) &&
                   typeref_rewrap(in, out);
        }
        if (tparams != NULL &&
            (idx = generic_param_index(tparams, ntparams, in->name)) >= 0 &&
            impl->trait_args != NULL &&
            (size_t)idx < impl->ntrait_args) {
            TypeRef base;
            if (!subst_impl_typeref(s, impl, &impl->trait_args[idx],
                                    NULL, 0, &base, depth + 1u)) {
                return false;
            }
            if (in->ntype_args == 0) {
                *out = base;
                return typeref_rewrap(in, out);
            }
            if (!base.is_named || base.is_projection ||
                base.ntype_args != 0) {
                return false;
            }
            *out = base;
            out->type_args = (TypeRef *)arena_alloc(
                s->arena, in->ntype_args * sizeof(TypeRef));
            for (i = 0; i < in->ntype_args; i++) {
                if (!subst_impl_typeref(s, impl, &in->type_args[i],
                                        tparams, ntparams,
                                        &out->type_args[i], depth + 1u)) {
                    return false;
                }
            }
            out->ntype_args = in->ntype_args;
            return true;
        }
    }
    if (in->ntype_args > 0) {
        out->type_args = (TypeRef *)arena_alloc(
            s->arena, in->ntype_args * sizeof(TypeRef));
        for (i = 0; i < in->ntype_args; i++) {
            if (!subst_impl_typeref(s, impl, &in->type_args[i], tparams,
                                    ntparams, &out->type_args[i],
                                    depth + 1u)) {
                return false;
            }
        }
        out->ntype_args = in->ntype_args;
    }
    return true;
}

static bool bounds_match_subst(Sema *s, ImplDecl *impl,
                               GenericParamDecl *trait_params,
                               size_t ntrait_params,
                               GenericParamDecl *a, GenericParamDecl *b) {
    size_t i;
    size_t j;
    if (a->nbounds != b->nbounds) {
        return false;
    }
    for (i = 0; i < a->nbounds; i++) {
        bool found = false;
        for (j = 0; j < b->nbounds; j++) {
            if (ident_eq(a->bounds[i].name, b->bounds[j].name)) {
                if (a->bounds[i].ntype_args != b->bounds[j].ntype_args) {
                    return false;
                }
                {
                    size_t k;
                    bool args_ok = true;
                    for (k = 0; k < a->bounds[i].ntype_args; k++) {
                        TypeRef sub;
                        if (!subst_impl_typeref(s, impl,
                                                &a->bounds[i].type_args[k],
                                                trait_params, ntrait_params,
                                                &sub, 0) ||
                            !typeref_shape_equal(&sub,
                                                 &b->bounds[j].type_args[k])) {
                            args_ok = false;
                            break;
                        }
                    }
                    if (!args_ok) {
                        return false;
                    }
                }
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

static bool impl_method_bounds_match(Sema *s, ImplDecl *impl,
                                     TraitDecl *td, FunctionDecl *trait_m,
                                     FunctionDecl *impl_m,
                                     size_t nmethod_params) {
    size_t i;
    if (trait_m->ntype_params != nmethod_params) {
        return false;
    }
    for (i = 0; i < trait_m->ntype_params; i++) {
        GenericParamDecl *tp = &trait_m->type_params[i];
        GenericParamDecl *ip = &impl_m->type_params[i];
        if (tp->kind_arity != ip->kind_arity) {
            return false;
        }
        if (!bounds_match_subst(s, impl,
                                td != NULL ? td->type_params : NULL,
                                td != NULL ? td->ntype_params : 0,
                                tp, ip)) {
            return false;
        }
    }
    return true;
}

static bool impl_method_signature_matches(Sema *s, ImplDecl *impl,
                                          FunctionDecl *tm, FunctionDecl *m) {
    TPatCtx ct;
    TPatCtx ci;
    size_t i;
    TraitDecl *td = impl->trait;
    if (tm->nparams != m->nparams ||
        tm->ntype_params != m->ntype_params) {
        return false;
    }
    if (!impl_method_bounds_match(s, impl, td, tm, m, m->ntype_params)) {
        return false;
    }
    memset(&ct, 0, sizeof(ct));
    ct.s = s;
    ct.p1 = impl->type_params;
    ct.n1 = impl->ntype_params;
    ct.base1 = 0;
    ct.p2 = tm->type_params;
    ct.n2 = tm->ntype_params;
    ct.base2 = (int)impl->ntype_params;
    ct.ok = true;
    ct.trait_sub = impl->trait;
    ct.impl_sub = impl;
    memset(&ci, 0, sizeof(ci));
    ci.s = s;
    ci.p1 = impl->type_params;
    ci.n1 = impl->ntype_params;
    ci.base1 = 0;
    ci.p2 = m->type_params;
    ci.n2 = m->ntype_params;
    ci.base2 = (int)impl->ntype_params;
    ci.ok = true;
    {
        TypeRef sub_t;
        TypeRef sub_i;
        TPat *tr_t;
        TPat *tr_i;
        if (!subst_impl_typeref(s, impl, &tm->ret_type,
                                td != NULL ? td->type_params : NULL,
                                td != NULL ? td->ntype_params : 0,
                                &sub_t, 0) ||
            !subst_impl_typeref(s, impl, &m->ret_type, NULL, 0, &sub_i,
                                0)) {
            return false;
        }
        tr_t = build_tpat(&ct, &sub_t);
        tr_i = build_tpat(&ci, &sub_i);
        if (!ct.ok || !ci.ok || !tpat_equal(tr_t, tr_i)) {
            return false;
        }
    }
    for (i = 0; i < tm->nparams; i++) {
        TypeRef sub_t;
        TypeRef sub_i;
        TPat *pt_t;
        TPat *pt_i;
        if (!subst_impl_typeref(s, impl, &tm->params[i].type,
                                td != NULL ? td->type_params : NULL,
                                td != NULL ? td->ntype_params : 0,
                                &sub_t, 0) ||
            !subst_impl_typeref(s, impl, &m->params[i].type, NULL, 0, &sub_i,
                                0)) {
            return false;
        }
        pt_t = build_tpat(&ct, &sub_t);
        pt_i = build_tpat(&ci, &sub_i);
        if (!ct.ok || !ci.ok || !tpat_equal(pt_t, pt_i)) {
            return false;
        }
    }
    return true;
}

static bool impl_method_receiver_matches(Sema *s, ImplDecl *impl,
                                         FunctionDecl *m, bool inherent) {
    TPatCtx ctx;
    TPat *self_pat;
    TypeRef sub;
    TPat *p0_pat;
    if (m->nparams == 0) {
        diag_set(s->diag, inherent ? E0424 : E0365, m->name_offset,
                 "impl methods require a leading receiver parameter");
        return false;
    }
    if (!inherent && impl->trait != NULL && impl->trait->ntype_params > 0) {
        FunctionDecl *tm = trait_method_lookup(impl->trait, m->name);
        if (tm != NULL && tm->nparams > 0) {
            const TypeRef *p0 = &tm->params[0].type;
            if (!(p0->is_named && !p0->is_ref && !p0->is_array &&
                  !p0->is_ptr && !p0->is_fn && !p0->is_projection &&
                  p0->ntype_args == 0 &&
                  ident_eq_cstr(p0->name, "Self", 4))) {
                return true;
            }
        }
    }
    if (!subst_impl_typeref(s, impl, &m->params[0].type, NULL, 0, &sub, 0)) {
        diag_set(s->diag, E0420, m->params[0].type.span.offset,
                 "unknown associated type");
        return false;
    }
    tpat_ctx_init(&ctx, s, impl->type_params, impl->ntype_params, 0);
    if (!inherent && impl->trait != NULL) {
        const FunctionDecl *tm = trait_method_lookup(impl->trait, m->name);
        if (tm != NULL && method_takes_self_ref(tm)) {
            if (!sub.is_ref || sub.ref_mut) {
                diag_set(s->diag, E0365, m->name_offset,
                         "impl method receiver does not match target");
                return false;
            }
            sub.is_ref = false;
        }
    }
    self_pat = build_tpat(&ctx, &impl->target);
    p0_pat = build_tpat(&ctx, &sub);
    if (!ctx.ok || self_pat == NULL || p0_pat == NULL ||
        !tpat_equal(self_pat, p0_pat)) {
        diag_set(s->diag, inherent ? E0424 : E0365, m->name_offset,
                 inherent
                     ? "inherent method first parameter must match impl target"
                     : "impl method receiver does not match target");
        return false;
    }
    return true;
}

static bool validate_impl_assoc_bindings(Sema *s, ImplDecl *impl) {
    TraitDecl *td = impl->trait;
    size_t i;
    if (impl->is_inherent) {
        if (impl->nassoc_bindings > 0) {
            diag_set(s->diag, E0419, impl->assoc_bindings[0].name_offset,
                     "inherent impls cannot declare associated types");
            return false;
        }
        return true;
    }
    for (i = 0; i < td->nassoc_types; i++) {
        bool found = false;
        size_t bi;
        for (bi = 0; bi < impl->nassoc_bindings; bi++) {
            if (ident_eq(impl->assoc_bindings[bi].name,
                         td->assoc_types[i].name)) {
                found = true;
                break;
            }
        }
        if (!found) {
            diag_set(s->diag, E0419, impl->trait_offset,
                     "missing associated type binding");
            return false;
        }
    }
    for (i = 0; i < impl->nassoc_bindings; i++) {
        AssocTypeBinding *ab = &impl->assoc_bindings[i];
        if (!trait_find_assoc_decl(s, td, ab->name, 0)) {
            diag_set(s->diag, E0419, ab->name_offset,
                     "associated type does not exist in trait");
            return false;
        }
        if (!validate_typeref_semantics(s, &ab->type, true,
                                        impl->type_params,
                                        impl->ntype_params, NULL, 0, true,
                                        false)) {
            return false;
        }
    }
    return true;
}

/* The module that defines a sealed struct may promise Send/Share for a buffer
 * it keeps private, because no other code can reach the handle. */
static bool marker_hidden_buf(const Sema *s, const StructDecl *sd, size_t i) {
    const TypeRef *tr = &sd->fields[i].type;
    return sd->is_sealed && !sd->fields[i].is_pub &&
           decl_visible_from(s, sd->name_offset, false) && tr->is_named &&
           !tr->is_ref && !tr->is_slice && !tr->is_ptr && !tr->is_array &&
           !tr->is_fn && ident_eq_cstr(tr->name, "buf", 3);
}

static bool marker_positive_typeid_ok(const Sema *s, TypeId id,
                                      bool want_share, MarkSet *visiting,
                                      size_t depth, bool check_explicit) {
    TypeKind k;
    size_t i;
    bool pos = false;
    bool neg = false;
    if (depth > 64u || id == TID_INVALID || (size_t)id >= s->prog->ntypes) {
        return false;
    }
    if (visiting->marks[id] != 0u) {
        return true;
    }
    marks_set(visiting, id, 1u);
    if (check_explicit) {
        (void)marker_explicit_state(s, id, want_share, &pos, &neg);
        if (neg) {
            return false;
        }
        if (pos) {
            return true;
        }
    }
    k = type_kind(s, id);
    if (k == TY_REF_SHARED || k == TY_REF_MUT || k == TY_SLICE_SHARED ||
        k == TY_SLICE_MUT || k == TY_BUF || k == TY_THREAD ||
        k == TY_VOID) {
        return false;
    }
    if (k == TY_PTR || k == TY_PTR_MUT) {
        return true;
    }
    if (k == TY_ARRAY) {
        bool ok = marker_positive_typeid_ok(s, type_def(s, id)->base,
                                            want_share, visiting, depth + 1u,
                                            true);
        return ok;
    }
    if (k == TY_STRUCT) {
        const StructDecl *sd = type_def(s, id)->st;
        if (sd == NULL) {
            return false;
        }
        for (i = 0; i < sd->nfields; i++) {
            if (depth == 0u && marker_hidden_buf(s, sd, i)) {
                continue;
            }
            if (!marker_positive_typeid_ok(s, sd->fields[i].type.resolved,
                                           want_share, visiting, depth + 1u,
                                           true)) {
                return false;
            }
        }
        return true;
    }
    if (k == TY_ENUM) {
        const EnumDecl *ed = type_def(s, id)->en;
        if (ed == NULL) {
            return false;
        }
        for (i = 0; i < ed->nvariants; i++) {
            size_t pi;
            for (pi = 0; pi < ed->variants[i].npayload; pi++) {
                if (!marker_positive_typeid_ok(
                        s, ed->variants[i].payload[pi].resolved,
                        want_share, visiting, depth + 1u, true)) {
                    return false;
                }
            }
        }
        return true;
    }
    return typekind_is_copy_value(k);
}

typedef struct MSub {
    Ident name;
    const TypeRef *tr;
} MSub;

/* What the marker implementations of a generic type say about all of its
 * instances: -1 opted out, 1 opted in when every type argument qualifies, 0
 * nothing. */
static int marker_generic_state(const Sema *s, const void *decl,
                                bool want_share) {
    ImplIter it;
    ImplDecl *impl;
    int state = 0;
    impl_iter_head(s, &it, IK_MARKER, 0, head_of_decl(decl));
    while ((impl = impl_iter_next(&it)) != NULL) {
        bool share = marker_name_is(impl->trait_name, "Share", 5);
        size_t i;
        if (impl->is_negative) {
            if (!share || want_share) {
                return -1;
            }
            continue;
        }
        if (want_share && !share) {
            continue;
        }
        for (i = 0; i < impl->target.ntype_args; i++) {
            const TypeRef *arg = &impl->target.type_args[i];
            size_t j;
            if (!arg->is_named || arg->is_ref || arg->is_slice ||
                arg->is_ptr || arg->is_array || arg->is_fn ||
                arg->ntype_args != 0 ||
                generic_param_index(impl->type_params, impl->ntype_params,
                                    arg->name) < 0) {
                break;
            }
            for (j = 0; j < i; j++) {
                if (ident_eq(impl->target.type_args[j].name, arg->name)) {
                    break;
                }
            }
            if (j < i) {
                break;
            }
        }
        if (i > 0 && i == impl->target.ntype_args) {
            state = 1;
        }
    }
    return state;
}

static bool marker_scan_typeref(const Sema *s, const TypeRef *tr,
                                const MSub *env, size_t nenv,
                                GenericParamDecl *impl_params,
                                size_t nimpl_params, bool want_share,
                                size_t depth) {
    size_t i;
    if (depth > 48u) {
        return false;
    }
    if (tr->is_ref || tr->is_slice) {
        return false;
    }
    if (tr->is_ptr) {
        return true;
    }
    if (tr->is_array) {
        TypeRef base = *tr;
        base.is_array = false;
        base.array_len = 0;
        return marker_scan_typeref(s, &base, env, nenv, impl_params,
                                   nimpl_params, want_share, depth + 1u);
    }
    if (tr->is_fn) {
        return false;
    }
    if (!tr->is_named) {
        return tr->builtin != TY_VOID;
    }
    for (i = 0; i < nenv; i++) {
        if (ident_eq(env[i].name, tr->name)) {
            if (env[i].tr == tr) {
                return true;
            }
            return marker_scan_typeref(s, env[i].tr, env, nenv, impl_params,
                                       nimpl_params, want_share, depth + 1u);
        }
    }
    if (generic_param_index(impl_params, nimpl_params, tr->name) >= 0) {
        return true;
    }
    if (ident_eq_cstr(tr->name, "Thread", 6) ||
        ident_eq_cstr(tr->name, "buf", 3)) {
        return false;
    }
    {
        StructDecl *sd = NULL;
        EnumDecl *ed = NULL;
        bool is_struct = false;
        if (!type_decl_lookup(s, tr->name, &sd, &ed, &is_struct)) {
            return false;
        }
        if (depth > 0u && tr->ntype_args > 0) {
            int state = marker_generic_state(
                s, is_struct ? (const void *)sd : (const void *)ed,
                want_share);
            if (state < 0) {
                return false;
            }
            if (state > 0) {
                for (i = 0; i < tr->ntype_args; i++) {
                    if (!marker_scan_typeref(s, &tr->type_args[i], env, nenv,
                                             impl_params, nimpl_params,
                                             want_share, depth + 1u)) {
                        return false;
                    }
                }
                return true;
            }
        }
        if (is_struct) {
            GenericParamDecl *gps = sd->type_params;
            size_t ng = sd->ntype_params;
            MSub next[AEGIR_MAX_GENERIC_PARAMS * 2u];
            if (depth > 0u && sd->type_id != TID_INVALID) {
                bool pos = false;
                bool neg = false;
                (void)marker_explicit_state(s, sd->type_id, want_share,
                                            &pos, &neg);
                if (neg) {
                    return false;
                }
            }
            size_t nnext = 0;
            size_t fi;
            for (fi = 0; fi < nenv &&
                         nnext < AEGIR_MAX_GENERIC_PARAMS * 2u; fi++) {
                next[nnext++] = env[fi];
            }
            for (fi = 0; fi < ng && fi < tr->ntype_args &&
                         nnext < AEGIR_MAX_GENERIC_PARAMS * 2u; fi++) {
                next[nnext].name = gps[fi].name;
                next[nnext].tr = &tr->type_args[fi];
                nnext++;
            }
            for (fi = 0; fi < sd->nfields; fi++) {
                if (depth == 0u && marker_hidden_buf(s, sd, fi)) {
                    continue;
                }
                if (!marker_scan_typeref(s, &sd->fields[fi].type, next,
                                         nnext, impl_params, nimpl_params,
                                         want_share, depth + 1u)) {
                    return false;
                }
            }
            return true;
        } else {
            GenericParamDecl *gps = ed->type_params;
            size_t ng = ed->ntype_params;
            MSub next[AEGIR_MAX_GENERIC_PARAMS * 2u];
            if (depth > 0u && ed->type_id != TID_INVALID) {
                bool pos = false;
                bool neg = false;
                (void)marker_explicit_state(s, ed->type_id, want_share,
                                            &pos, &neg);
                if (neg) {
                    return false;
                }
            }
            size_t nnext = 0;
            size_t vi;
            for (vi = 0; vi < nenv &&
                         nnext < AEGIR_MAX_GENERIC_PARAMS * 2u; vi++) {
                next[nnext++] = env[vi];
            }
            for (vi = 0; vi < ng && vi < tr->ntype_args &&
                         nnext < AEGIR_MAX_GENERIC_PARAMS * 2u; vi++) {
                next[nnext].name = gps[vi].name;
                next[nnext].tr = &tr->type_args[vi];
                nnext++;
            }
            for (vi = 0; vi < ed->nvariants; vi++) {
                size_t pi;
                for (pi = 0; pi < ed->variants[vi].npayload; pi++) {
                    if (!marker_scan_typeref(
                            s, &ed->variants[vi].payload[pi], next,
                            nnext, impl_params, nimpl_params, want_share,
                            depth + 1u)) {
                        return false;
                    }
                }
            }
            return true;
        }
    }
}

static bool marker_positive_target_ok(Sema *s, ImplDecl *impl, bool want_share,
                                      size_t off) {
    size_t i;
    if (!marker_scan_typeref(s, &impl->target, NULL, 0, impl->type_params,
                             impl->ntype_params, want_share, 0)) {
        diag_set(s->diag, E0439, off,
                 "cannot opt in a type containing references, slices, buf, or Thread");
        return false;
    }
    for (i = 0; i < impl->ntype_params; i++) {
        GenericParamDecl *gp = &impl->type_params[i];
        size_t bi;
        bool bound_ok = false;
        for (bi = 0; bi < gp->nbounds; bi++) {
            if (want_share) {
                if (marker_name_is(gp->bounds[bi].name, "Share", 5)) {
                    bound_ok = true;
                }
            } else if (marker_name_is(gp->bounds[bi].name, "Send", 4) ||
                       marker_name_is(gp->bounds[bi].name, "Share", 5)) {
                bound_ok = true;
            }
        }
        if (!bound_ok) {
            diag_set(s->diag, E0439, gp->name.offset,
                     "generic Send/Share impl requires a Send/Share type-parameter bound");
            return false;
        }
    }
    return true;
}


/* Reject an inherent method already provided by an earlier implementation with
 * an overlapping target; the earliest such implementation is reported. */
static bool inherent_overlap_check(Sema *s, ImplDecl *impl) {
    const ImplDecl *best = NULL;
    size_t best_method = 0;
    size_t mi;
    for (mi = 0; mi < impl->nmethods; mi++) {
        ImplIter it;
        ImplDecl *prev;
        impl_iter_inherent_tr(s, &it, impl->methods[mi]->name, impl);
        while ((prev = impl_iter_next(&it)) != NULL) {
            if (prev->index >= impl->index ||
                (best != NULL && prev->index >= best->index)) {
                break;
            }
            if (impl_targets_overlap(s, prev, impl)) {
                best = prev;
                best_method = mi;
                break;
            }
        }
    }
    if (best == NULL) {
        return true;
    }
    diag_set(s->diag, E0423, impl->methods[best_method]->name_offset,
             "duplicate inherent method across overlapping implementations");
    return false;
}

static bool trait_impl_structural_pass(Sema *s) {
    size_t i;
    /* Trait names must be unique and disjoint from user type names. */
    for (i = 0; i < s->prog->ntraits; i++) {
        TraitDecl *td = s->prog->traits[i];
        const StructDecl *sd;
        const EnumDecl *ed;
        sema_set_mod(s, td->name_offset);
        if (ident_eq_cstr(td->name, SEMA_THREAD_TYPE_NAME,
                          sizeof(SEMA_THREAD_TYPE_NAME) - 1u) ||
            ident_eq_cstr(td->name, "buf", 3) ||
            ident_eq_cstr(td->name, "Send", 4) ||
            ident_eq_cstr(td->name, "Share", 5) ||
            ident_eq_cstr(td->name, "Copy", 4)) {
            diag_set(s->diag, E0302, td->name_offset, NULL);
            return false;
        }
        if (trait_lookup_name(s, td->name) != td) {
            diag_set(s->diag, E0302, td->name_offset, NULL);
            return false;
        }
        sd = (StructDecl *)name_map_get(&s->struct_names, td->name);
        ed = (EnumDecl *)name_map_get(&s->enum_names, td->name);
        if (sd != NULL || ed != NULL) {
            size_t other = sd != NULL ? sd->name_offset : ed->name_offset;
            diag_set(s->diag, E0302,
                     other > td->name_offset ? other : td->name_offset, NULL);
            return false;
        }
    }
    /* Trait generic parameters, supertraits, and cycles. */
    for (i = 0; i < s->prog->ntraits; i++) {
        TraitDecl *td = s->prog->traits[i];
        size_t j;
        s->cur_trait = td;
        s->cur_impl = NULL;
        sema_set_mod(s, td->name_offset);
        if (!validate_generic_param_bounds(s, td->type_params,
                                           td->ntype_params, NULL, 0,
                                           false)) {
            s->cur_trait = NULL;
            return false;
        }
        for (j = 0; j < td->nsupertraits; j++) {
            TraitBoundRef *b = &td->supertraits[j];
            size_t k;
            TraitDecl *st = trait_lookup_name(s, b->name);
            if (st == NULL) {
                diag_set(s->diag, E0362, b->offset,
                         "unknown supertrait");
                s->cur_trait = NULL;
                return false;
            }
            if (!require_visible(s, st->name_offset, st->is_pub, b->offset)) {
                s->cur_trait = NULL;
                return false;
            }
            if (b->ntype_args != st->ntype_params) {
                diag_set(s->diag, E0421, b->offset,
                         "wrong number of trait arguments");
                s->cur_trait = NULL;
                return false;
            }
            for (k = 0; k < b->ntype_args; k++) {
                if (!validate_typeref_with_kind(s, &b->type_args[k],
                                                &st->type_params[k], false,
                                                td->type_params,
                                                td->ntype_params, NULL, 0)) {
                    s->cur_trait = NULL;
                    return false;
                }
            }
            for (k = 0; k < j; k++) {
                if (ident_eq(td->supertraits[k].name, b->name)) {
                    diag_set(s->diag, E0362, b->offset,
                             "duplicate supertrait");
                    s->cur_trait = NULL;
                    return false;
                }
            }
        }
    }
    s->cur_trait = NULL;
    if (s->prog->ntraits > 0) {
        uint8_t *state = (uint8_t *)calloc(s->prog->ntraits, 1u);
        if (state == NULL) {
            internal_error_fatal("out of memory checking trait cycles");
        }
        for (i = 0; i < s->prog->ntraits; i++) {
            TraitDecl *td = s->prog->traits[i];
            if (state[td->index] == 0u &&
                !trait_cycle_dfs(s, td, state, 0)) {
                free(state);
                return false;
            }
        }
        free(state);
    }
    /* Trait method signatures. */
    for (i = 0; i < s->prog->ntraits; i++) {
        TraitDecl *td = s->prog->traits[i];
        size_t mi;
        s->cur_trait = td;
        s->cur_impl = NULL;
        sema_set_mod(s, td->name_offset);
        if (!validate_generic_param_bounds(s, td->type_params,
                                           td->ntype_params, NULL, 0,
                                           false)) {
            s->cur_trait = NULL;
            return false;
        }
        for (mi = 0; mi < td->nmethods; mi++) {
            FunctionDecl *m = td->methods[mi];
            size_t mj;
            size_t pi;
            for (mj = 0; mj < mi; mj++) {
                if (ident_eq(td->methods[mj]->name, m->name)) {
                    diag_set(s->diag, E0302, m->name_offset, NULL);
                    s->cur_trait = NULL;
                    return false;
                }
            }
            if (m->body != NULL || m->nclauses > 0) {
                diag_set(s->diag, E0362, m->name_offset,
                         "trait methods must be signature-only declarations");
                s->cur_trait = NULL;
                return false;
            }
            if (!validate_generic_param_bounds(s, m->type_params,
                                               m->ntype_params,
                                               td->type_params,
                                               td->ntype_params, true)) {
                s->cur_trait = NULL;
                return false;
            }
            if (!validate_typeref_semantics(s, &m->ret_type, true,
                                            td->type_params,
                                            td->ntype_params,
                                            m->type_params, m->ntype_params,
                                            true, true)) {
                s->cur_trait = NULL;
                return false;
            }
            if (td->ntype_params == 0 && m->nparams == 0) {
                diag_set(s->diag, E0362, m->name_offset,
                         "trait methods require a leading Self parameter");
                s->cur_trait = NULL;
                return false;
            }
            for (pi = 0; pi < m->nparams; pi++) {
                Param *pm = &m->params[pi];
                size_t pj;
                if (!validate_typeref_semantics(s, &pm->type, true,
                                                td->type_params,
                                                td->ntype_params,
                                                m->type_params,
                                                m->ntype_params, true,
                                                false)) {
                    s->cur_trait = NULL;
                    return false;
                }
                for (pj = 0; pj < pi; pj++) {
                    if (ident_eq(m->params[pj].name, pm->name)) {
                        diag_set(s->diag, E0313, pm->name.offset, NULL);
                        s->cur_trait = NULL;
                        return false;
                    }
                }
            }
            if (td->ntype_params == 0) {
                TypeRef *p0 = &m->params[0].type;
                if (!p0->is_named || (p0->is_ref && p0->ref_mut) ||
                    p0->is_slice || p0->is_ptr || p0->is_array ||
                    p0->ntype_args != 0 || p0->is_projection ||
                    !ident_eq_cstr(p0->name, "Self", 4)) {
                    diag_set(s->diag, E0362, p0->span.offset,
                             "trait method first parameter must have type Self or &Self");
                    s->cur_trait = NULL;
                    return false;
                }
            }
        }
    }
    s->cur_trait = NULL;
    /* Bounds on generic structs/enums/functions. */
    for (i = 0; i < s->prog->nitems; i++) {
        TopItem *it = &s->prog->items[i];
        if (it->kind == TOP_STRUCT) {
            StructDecl *sd = (StructDecl *)it->ptr;
            sema_set_mod(s, sd->name_offset);
            if (!validate_generic_param_bounds(s, sd->type_params,
                                               sd->ntype_params, NULL, 0,
                                               false)) {
                return false;
            }
        } else if (it->kind == TOP_ENUM) {
            EnumDecl *ed = (EnumDecl *)it->ptr;
            sema_set_mod(s, ed->name_offset);
            if (!validate_generic_param_bounds(s, ed->type_params,
                                               ed->ntype_params, NULL, 0,
                                               false)) {
                return false;
            }
        } else if (it->kind == TOP_FUNCTION) {
            FunctionDecl *fn = (FunctionDecl *)it->ptr;
            sema_set_mod(s, fn->name_offset);
            if (!validate_generic_param_bounds(s, fn->type_params,
                                               fn->ntype_params, NULL, 0,
                                               false)) {
                return false;
            }
        }
    }
    /* Impl declarations: targets, method sets/signatures, coherence. */
    for (i = 0; i < s->prog->nimpls; i++) {
        ImplDecl *impl = s->prog->impls[i];
        TraitDecl *td = NULL;
        ImplDecl *prev;
        ImplIter it;
        size_t mi;
        s->cur_trait = NULL;
        s->cur_impl = impl;
        sema_set_mod(s, impl->kw_offset);
        if (!impl->is_inherent) {
            td = trait_lookup_name(s, impl->trait_name);
            if (td == NULL) {
                diag_set(s->diag, E0365, impl->trait_offset,
                         "unknown trait in implementation");
                s->cur_impl = NULL;
                return false;
            }
            if (!require_visible(s, td->name_offset, td->is_pub,
                                 impl->trait_offset)) {
                s->cur_impl = NULL;
                return false;
            }
            impl->trait = td;
            impl_index_trait(s, impl);
            if (impl->ntrait_args != td->ntype_params) {
                diag_set(s->diag, E0421, impl->trait_offset,
                         "wrong number of trait arguments");
                s->cur_impl = NULL;
                return false;
            }
            for (mi = 0; mi < impl->ntrait_args; mi++) {
                if (!validate_typeref_with_kind(s, &impl->trait_args[mi],
                                                &td->type_params[mi], false,
                                                impl->type_params,
                                                impl->ntype_params, NULL, 0)) {
                    s->cur_impl = NULL;
                    return false;
                }
            }
        } else {
            impl->trait = NULL;
            impl_index_inherent(s, impl);
        }
        if (!validate_generic_param_bounds(s, impl->type_params,
                                           impl->ntype_params, NULL, 0,
                                           false)) {
            s->cur_impl = NULL;
            return false;
        }
        if (td != NULL && td == s->builtin_copy) {
            diag_set(s->diag, E0366, impl->trait_offset,
                     "Copy is decided by the type and cannot be implemented");
            return false;
        }
        if (impl->is_negative && td != s->builtin_send &&
            td != s->builtin_share) {
            diag_set(s->diag, E0366, impl->trait_offset,
                     "negative implementations are only supported for Send/Share");
            return false;
        }
        if (td == s->builtin_send || td == s->builtin_share) {
            bool want_share = td == s->builtin_share;
            TypeRef *tg = &impl->target;
            StructDecl *msd = NULL;
            EnumDecl *med = NULL;
            bool mis_struct = false;
            if (impl->nmethods != 0) {
                diag_set(s->diag, E0439, impl->methods[0]->name_offset,
                         "Send/Share implementations cannot declare methods");
                return false;
            }
            if (!tg->is_named || tg->is_ref || tg->is_array || tg->is_ptr ||
                tg->is_fn || ident_eq_cstr(tg->name, "Thread", 6) ||
                ident_eq_cstr(tg->name, "buf", 3) ||
                generic_param_index(impl->type_params, impl->ntype_params,
                                    tg->name) >= 0 ||
                !type_decl_lookup(s, tg->name, &msd, &med, &mis_struct)) {
                diag_set(s->diag, E0439, tg->span.offset,
                         "Send/Share impl target must be a declared struct or enum");
                return false;
            }
            if (!impl->is_negative &&
                !marker_positive_target_ok(s, impl, want_share,
                                           impl->trait_offset)) {
                return false;
            }
            impl_iter_trait_tr(s, &it, td, impl);
            while ((prev = impl_iter_next(&it)) != NULL) {
                if (prev->index >= impl->index) {
                    break;
                }
                if (prev->trait == td && impl_targets_overlap(s, prev, impl)) {
                    diag_set(s->diag, E0440, impl->trait_offset,
                             "conflicting or overlapping Send/Share implementation");
                    return false;
                }
            }
            continue;
        }
        {
            TypeRef *tg = &impl->target;
            if (tg->is_named && !tg->is_ref && !tg->is_array &&
                tg->ntype_args == 0 && !tg->is_projection &&
                generic_param_index(impl->type_params, impl->ntype_params,
                                    tg->name) >= 0) {
                if (impl->is_inherent) {
                    diag_set(s->diag, E0424, tg->span.offset,
                             "inherent implementation target cannot be a bare type parameter");
                } else {
                    diag_set(s->diag, E0366, tg->span.offset,
                             "blanket trait implementations for a bare type parameter are unsupported");
                }
                s->cur_impl = NULL;
                return false;
            }
        }
        if (impl->ntype_params > 0) {
            for (mi = 0; mi < impl->ntype_params; mi++) {
                if (impl->type_params[mi].kind_arity > 0 &&
                    !impl->is_inherent) {
                    diag_set(s->diag, E0422,
                             impl->type_params[mi].name.offset,
                             "higher-kinded impl type parameters are unsupported");
                    s->cur_impl = NULL;
                    return false;
                }
            }
        }
        for (mi = 0; mi < impl->ntype_params; mi++) {
            size_t ti;
            bool used = typeref_mentions_param(&impl->target,
                                               impl->type_params,
                                               impl->ntype_params,
                                               impl->type_params[mi].name);
            for (ti = 0; ti < impl->ntrait_args && !used; ti++) {
                used = typeref_mentions_param(&impl->trait_args[ti],
                                              impl->type_params,
                                              impl->ntype_params,
                                              impl->type_params[mi].name);
            }
            if (!used) {
                diag_set(s->diag, E0365, impl->type_params[mi].name.offset,
                         "impl type parameter is not used in target");
                s->cur_impl = NULL;
                return false;
            }
        }
        if (!validate_impl_assoc_bindings(s, impl)) {
            s->cur_impl = NULL;
            return false;
        }
        if (!impl->is_inherent) {
            size_t ai;
            for (ai = 0; ai < td->ntype_params; ai++) {
                size_t bi;
                for (bi = 0; bi < td->type_params[ai].nbounds; bi++) {
                    if (!symbolic_satisfies_trait(
                            s, impl, &impl->trait_args[ai],
                            &td->type_params[ai].bounds[bi],
                            impl->trait_args[ai].span.offset, 0)) {
                        s->cur_impl = NULL;
                        return false;
                    }
                }
            }
        }
        for (mi = 0; mi < impl->nmethods; mi++) {
            FunctionDecl *m = impl->methods[mi];
            FunctionDecl *tm;
            size_t mj;
            size_t pi;
            for (mj = 0; mj < mi; mj++) {
                if (ident_eq(impl->methods[mj]->name, m->name)) {
                    diag_set(s->diag, E0302, m->name_offset, NULL);
                    s->cur_impl = NULL;
                    return false;
                }
            }
            if (m->body == NULL || m->is_prototype) {
                diag_set(s->diag, impl->is_inherent ? E0424 : E0365,
                         m->name_offset, "impl methods must have a body");
                s->cur_impl = NULL;
                return false;
            }
            if (!validate_generic_param_bounds(s, m->type_params,
                                               m->ntype_params,
                                               impl->type_params,
                                               impl->ntype_params, true)) {
                s->cur_impl = NULL;
                return false;
            }
            for (pi = 0; pi < m->ntype_params; pi++) {
                if (generic_param_index(impl->type_params,
                                        impl->ntype_params,
                                        m->type_params[pi].name) >= 0) {
                    diag_set(s->diag, E0302,
                             m->type_params[pi].name.offset,
                             "duplicate type parameter");
                    s->cur_impl = NULL;
                    return false;
                }
            }
            if (!validate_typeref_semantics(s, &m->ret_type, true,
                                            impl->type_params,
                                            impl->ntype_params,
                                            m->type_params,
                                            m->ntype_params, true, true)) {
                s->cur_impl = NULL;
                return false;
            }
            for (pi = 0; pi < m->nparams; pi++) {
                Param *pm = &m->params[pi];
                size_t pj;
                if (!validate_typeref_semantics(s, &pm->type, true,
                                                impl->type_params,
                                                impl->ntype_params,
                                                m->type_params,
                                                m->ntype_params, true, false)) {
                    s->cur_impl = NULL;
                    return false;
                }
                for (pj = 0; pj < pi; pj++) {
                    if (ident_eq(m->params[pj].name, pm->name)) {
                        diag_set(s->diag, E0313, pm->name.offset, NULL);
                        s->cur_impl = NULL;
                        return false;
                    }
                }
            }
            if (!impl_method_receiver_matches(s, impl, m, impl->is_inherent)) {
                s->cur_impl = NULL;
                return false;
            }
            if (impl->is_inherent) {
                continue;
            }
            tm = trait_method_lookup(td, m->name);
            if (tm == NULL) {
                diag_set(s->diag, E0365, m->name_offset,
                         "impl method does not exist in trait");
                s->cur_impl = NULL;
                return false;
            }
            if (!impl_method_signature_matches(s, impl, tm, m)) {
                diag_set(s->diag, E0365, m->name_offset,
                         "impl method signature does not match trait method");
                s->cur_impl = NULL;
                return false;
            }
            m->trait_method = tm;
        }
        if (!impl->is_inherent) {
            for (mi = 0; mi < td->nmethods; mi++) {
                FunctionDecl *tm = td->methods[mi];
                bool found = false;
                size_t mj;
                for (mj = 0; mj < impl->nmethods; mj++) {
                    if (ident_eq(impl->methods[mj]->name, tm->name)) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    diag_set(s->diag, E0365, impl->trait_offset,
                             "missing required trait method");
                    s->cur_impl = NULL;
                    return false;
                }
            }
        }
        if (impl->is_inherent) {
            if (!inherent_overlap_check(s, impl)) {
                s->cur_impl = NULL;
                return false;
            }
            s->cur_impl = NULL;
            continue;
        }
        impl_iter_trait_tr(s, &it, td, impl);
        while ((prev = impl_iter_next(&it)) != NULL) {
            if (prev->index >= impl->index) {
                break;
            }
            if (prev->trait == td && impl_targets_overlap(s, prev, impl) &&
                impl_trait_args_overlap(s, prev, impl)) {
                diag_set(s->diag, E0364, impl->trait_offset,
                         "conflicting or overlapping trait implementation");
                s->cur_impl = NULL;
                return false;
            }
        }
        s->cur_impl = NULL;
    }
    return true;
}

static bool impl_finalize_pass(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nimpls; i++) {
        ImplDecl *impl = s->prog->impls[i];
        size_t mi;
        if (!impl->is_inherent && impl->trait == NULL) {
            internal_error_fatal("impl finalized before validation");
        }
        sema_set_mod(s, impl->kw_offset);
        s->cur_trait = NULL;
        s->cur_impl = impl;
        if (impl->ntype_params == 0) {
            TypeRef tmp = impl->target;
            TypeId tid;
            tmp.resolved = TID_INVALID;
            if (!resolve_type(s, &tmp, true)) {
                s->cur_impl = NULL;
                return false;
            }
            tid = tmp.resolved;
            if (type_kind(s, tid) == TY_VOID) {
                diag_set(s->diag, E0319, impl->target.span.offset, NULL);
                s->cur_impl = NULL;
                return false;
            }
            impl->self_type_id = tid;
            impl->target_resolved = true;
            impl->target.resolved = tid;
            if (impl->trait == s->builtin_send ||
                impl->trait == s->builtin_share) {
                if (!impl->is_negative) {
                    bool want_share = impl->trait == s->builtin_share;
                    MarkSet *visiting = marks_begin(s);
                    bool ok;
                    ok = marker_positive_typeid_ok(s, tid, want_share,
                                                   visiting, 0, false);
                    marks_end(s, visiting);
                    if (!ok) {
                        diag_set(
                            s->diag, E0439, impl->trait_offset,
                            "cannot opt in a type containing references, slices, buf, or Thread");
                        s->cur_impl = NULL;
                        return false;
                    }
                }
            } else if (!impl->is_inherent) {
                TypeId targs[AEGIR_MAX_GENERIC_PARAMS];
                size_t ti;
                for (ti = 0; ti < impl->trait->ntype_params; ti++) {
                    if (!resolve_type_arg_for_param(
                            s, &impl->trait_args[ti],
                            &impl->trait->type_params[ti], false,
                            &targs[ti])) {
                        s->cur_impl = NULL;
                        return false;
                    }
                }
                if (!require_trait_impl_args(s, tid, impl->trait->name,
                                             targs,
                                             impl->trait->ntype_params,
                                             impl->trait_offset)) {
                    s->cur_impl = NULL;
                    return false;
                }
            }
            {
                size_t ai;
                for (ai = 0; ai < impl->nassoc_bindings; ai++) {
                    TypeId assoc_tid;
                    if (!resolve_impl_assoc_binding(
                            s, impl, tid, NULL, true,
                            impl->assoc_bindings[ai].name,
                            impl->assoc_bindings[ai].name_offset,
                            &assoc_tid)) {
                        s->cur_impl = NULL;
                        return false;
                    }
                }
            }
        } else {
            if (impl->trait != s->builtin_send &&
                impl->trait != s->builtin_share &&
                !validate_impl_target_bounds(s, impl, &impl->target, 0)) {
                s->cur_impl = NULL;
                return false;
            }
        }
        for (mi = 0; mi < impl->nmethods; mi++) {
            FunctionDecl *m = impl->methods[mi];
            char buf[48];
            int n;
            char *name_bytes;
            size_t name_len;
            if (m->orig_name.data == NULL) {
                m->orig_name = m->name;
            }
            m->is_impl_method = true;
            m->impl_decl = impl;
            m->is_template = true;
            m->ret_type_id = TID_INVALID;
            m->index = 0;
            n = snprintf(buf, sizeof(buf), "$impl$%u$%u",
                         (unsigned)impl->index, (unsigned)mi);
            if (n <= 0 || (size_t)n >= sizeof(buf)) {
                internal_error_fatal("impl method name overflow");
            }
            name_len = (size_t)n;
            name_bytes = (char *)arena_alloc(s->arena, name_len);
            memcpy(name_bytes, buf, name_len);
            m->name.data = name_bytes;
            m->name.len = name_len;
            m->name.offset = m->name_offset;
            sema_push_function(s, m);
        }
        if (impl->ntype_params == 0) {
            for (mi = 0; mi < impl->nmethods; mi++) {
                FunctionDecl *m = impl->methods[mi];
                FunctionDecl *inst = NULL;
                if (m->ntype_params != 0) {
                    continue;
                }
                if (!instantiate_impl_method(s, impl, m, impl->self_type_id,
                                             NULL, NULL, 0, m->name_offset,
                                             &inst)) {
                    s->cur_impl = NULL;
                    return false;
                }
            }
        }
        s->cur_impl = NULL;
    }
    return true;
}

static bool check_type_decls(Sema *s) {
    size_t i;
    NameMap seen_names;
    memset(&seen_names, 0, sizeof(seen_names));
    for (i = 0; i < s->prog->nitems; i++) {
        TopItem *it = &s->prog->items[i];
        Ident name;
        size_t off;
        if (it->kind == TOP_STRUCT) {
            StructDecl *sd = (StructDecl *)it->ptr;
            name = sd->name;
            off = sd->name_offset;
        } else if (it->kind == TOP_ENUM) {
            EnumDecl *ed = (EnumDecl *)it->ptr;
            name = ed->name;
            off = ed->name_offset;
        } else {
            continue;
        }
        sema_set_mod(s, off);
        if (ident_eq_cstr(name, SEMA_THREAD_TYPE_NAME,
                          sizeof(SEMA_THREAD_TYPE_NAME) - 1u) ||
            ident_eq_cstr(name, "buf", 3) ||
            ident_eq_cstr(name, "Send", 4) ||
            ident_eq_cstr(name, "Share", 5) ||
            ident_eq_cstr(name, "Copy", 4)) {
            diag_set(s->diag, E0302, off, NULL);
            return false;
        }
        if (name_map_get(&seen_names, name) != NULL) {
            diag_set(s->diag, E0302, off, NULL);
            return false;
        }
        name_map_insert(s, &seen_names, name, it);
    }
    for (i = 0; i < s->prog->nitems; i++) {
        TopItem *it = &s->prog->items[i];
        if (it->kind == TOP_STRUCT) {
            StructDecl *sd = (StructDecl *)it->ptr;
            size_t fi;
            if (sd->ntype_params > 0) {
                continue;
            }
            sema_set_mod(s, sd->name_offset);
            for (fi = 0; fi < sd->nfields; fi++) {
                FieldDecl *fd = &sd->fields[fi];
                size_t fj;
                if (sd->repr_c) {
                    s->ffi_ctx++;
                }
                if (!validate_field_type(s, &fd->type, sd->type_id, true,
                                         sd->repr_c)) {
                    if (sd->repr_c) {
                        s->ffi_ctx--;
                    }
                    return false;
                }
                if (sd->repr_c) {
                    s->ffi_ctx--;
                }
                if (sd->repr_c &&
                    !type_is_ffi_safe(s, fd->type.resolved)) {
                    diag_set(s->diag, E0351, fd->type.span.offset,
                             "repr(c) struct fields must be C-compatible "
                             "values, pointers, references, slices, str, or "
                             "function pointers");
                    return false;
                }
                for (fj = 0; fj < fi; fj++) {
                    if (ident_eq(sd->fields[fj].name, fd->name)) {
                        diag_set(s->diag, E0302, fd->name.offset, NULL);
                        return false;
                    }
                }
            }
        } else if (it->kind == TOP_ENUM) {
            EnumDecl *ed = (EnumDecl *)it->ptr;
            size_t vi;
            if (ed->ntype_params > 0) {
                continue;
            }
            sema_set_mod(s, ed->name_offset);
            for (vi = 0; vi < ed->nvariants; vi++) {
                VariantDecl *vd = &ed->variants[vi];
                size_t vj;
                size_t pi;
                for (vj = 0; vj < vi; vj++) {
                    if (ident_eq(ed->variants[vj].name, vd->name)) {
                        diag_set(s->diag, E0302, vd->name.offset, NULL);
                        return false;
                    }
                }
                for (pi = 0; pi < vd->npayload; pi++) {
                    TypeRef *pr = &vd->payload[pi];
                    if (!validate_field_type(s, pr, ed->type_id, true,
                                             false)) {
                        return false;
                    }
                }
            }
        }
    }
    s->types_resolved = true;
    return check_aggregate_cycles(s);
}

/* `drop[T, ...] Name[T, ...]` must pass its own unbounded parameters through
 * in declaration order, so one destructor covers every instance of `Name`.
 * Returns NULL when valid, else the diagnostic detail and its offset. */
static const char *generic_drop_shape_error(const FunctionDecl *fn,
                                            const StructDecl *sd,
                                            size_t *off) {
    const TypeRef *self_ty = &fn->params[0].type;
    size_t i;
    *off = fn->drop_type_offset;
    if (sd->ntype_params == 0) {
        return "generic drop target must be a generic struct";
    }
    if (sd->ntype_params != fn->ntype_params ||
        self_ty->ntype_args != fn->ntype_params) {
        return "generic drop must cover every type parameter of its struct";
    }
    for (i = 0; i < fn->ntype_params; i++) {
        const GenericParamDecl *gp = &fn->type_params[i];
        const TypeRef *arg = &self_ty->type_args[i];
        if (gp->nbounds > 0) {
            *off = gp->name.offset;
            return "generic drop type parameters cannot have bounds";
        }
        if (gp->kind_arity != sd->type_params[i].kind_arity ||
            !arg->is_named || arg->is_ref || arg->is_slice || arg->is_ptr ||
            arg->is_array || arg->is_fn || arg->is_projection ||
            arg->ntype_args != 0 || !ident_eq(arg->name, gp->name)) {
            *off = arg->span.offset;
            return "generic drop arguments must be its type parameters in order";
        }
    }
    return NULL;
}

/* A destructor added elsewhere would change when a sealed value ends. */
static bool require_own_drop(Sema *s, const StructDecl *sd, size_t off) {
    if (!struct_is_foreign_sealed(s, sd)) {
        return true;
    }
    diag_set(s->diag, E0371, off,
             "a sealed struct gets its destructor from its defining module");
    return false;
}

static bool signature_generic_drop(Sema *s, FunctionDecl *fn) {
    StructDecl *sd = NULL;
    bool is_struct = false;
    const char *detail;
    size_t off = fn->drop_type_offset;
    if (!type_decl_lookup(s, fn->drop_type_name, &sd, NULL, &is_struct)) {
        diag_set(s->diag, E0303, off, NULL);
        return false;
    }
    if (!is_struct) {
        diag_set(s->diag, E0349, off, "drop target must be a struct type");
        return false;
    }
    if (!require_visible(s, sd->name_offset, sd->is_pub, off)) {
        return false;
    }
    if (!require_own_drop(s, sd, off)) {
        return false;
    }
    detail = generic_drop_shape_error(fn, sd, &off);
    if (detail == NULL && sd->drop_fn != fn) {
        detail = "duplicate drop declaration";
    }
    if (detail != NULL) {
        diag_set(s->diag, E0349, off, detail);
        return false;
    }
    return true;
}

static bool signature_function(Sema *s, FunctionDecl *fn) {
    size_t pi;
    if (fn->is_template && fn->is_drop) {
        return signature_generic_drop(s, fn);
    }
    if (fn->is_template) {
        if (top_decl_conflict(s, fn->name, fn->name_offset, TD_FUNCTION,
                              true)) {
            diag_set(s->diag, E0302, fn->name_offset, NULL);
            return false;
        }
        for (pi = 0; pi < fn->nparams; pi++) {
            size_t pj;
            for (pj = 0; pj < pi; pj++) {
                if (ident_eq(fn->params[pj].name, fn->params[pi].name)) {
                    diag_set(s->diag, E0313, fn->params[pi].name.offset,
                             NULL);
                    return false;
                }
            }
        }
        return true;
    }
    if (fn->origin != NULL) {
        return true;
    }
    if (fn->is_extern || fn->is_export) {
        if (fn->abi_len != 1u || fn->abi_data == NULL ||
            fn->abi_data[0] != (uint8_t)'C') {
            diag_set(s->diag, E0330, fn->abi_offset, NULL);
            return false;
        }
        s->ffi_ctx++;
        if (!resolve_type(s, &fn->ret_type, true)) {
            s->ffi_ctx--;
            return false;
        }
        fn->ret_type_id = fn->ret_type.resolved;
        if (type_kind(s, fn->ret_type_id) != TY_VOID &&
            !type_is_ffi_safe(s, fn->ret_type_id)) {
            s->ffi_ctx--;
            diag_set(s->diag, E0330, fn->ret_type.base_span.offset, NULL);
            return false;
        }
        if (top_decl_conflict(s, fn->name, fn->name_offset, TD_EXTERN,
                              false)) {
            s->ffi_ctx--;
            diag_set(s->diag, E0302, fn->name_offset, NULL);
            return false;
        }
        for (pi = 0; pi < fn->nparams; pi++) {
            Param *pm = &fn->params[pi];
            size_t pj;
            if (!resolve_type(s, &pm->type, true)) {
                s->ffi_ctx--;
                return false;
            }
            if (type_kind(s, pm->type.resolved) == TY_VOID ||
                !type_is_ffi_safe(s, pm->type.resolved)) {
                s->ffi_ctx--;
                diag_set(s->diag, E0330, pm->type.base_span.offset, NULL);
                return false;
            }
            for (pj = 0; pj < pi; pj++) {
                if (ident_eq(fn->params[pj].name, pm->name)) {
                    s->ffi_ctx--;
                    diag_set(s->diag, E0313, pm->name.offset, NULL);
                    return false;
                }
            }
        }
        s->ffi_ctx--;
        if (fn->is_extern) {
            fn->local_count = (uint32_t)fn->nparams;
            return true;
        }
        if (ident_eq_cstr(fn->name, "main", 4)) {
            diag_set(s->diag, E0315, fn->name_offset,
                     "main cannot be exported");
            return false;
        }
        s->ffi_ctx++;
    }
    if (!resolve_type(s, &fn->ret_type, true)) {
        return false;
    }
    fn->ret_type_id = fn->ret_type.resolved;
    if (!fn->is_drop &&
        top_decl_conflict(s, fn->name, fn->name_offset, TD_FUNCTION, false)) {
        diag_set(s->diag, E0302, fn->name_offset, NULL);
        return false;
    }
    for (pi = 0; pi < fn->nparams; pi++) {
        Param *pm = &fn->params[pi];
        size_t pj;
        if (!resolve_type(s, &pm->type, true)) {
            return false;
        }
        if (!pm->type.is_ref &&
            type_kind(s, pm->type.resolved) == TY_VOID) {
            diag_set(s->diag, E0319, pm->type.span.offset, NULL);
            return false;
        }
        for (pj = 0; pj < pi; pj++) {
            if (ident_eq(fn->params[pj].name, pm->name)) {
                diag_set(s->diag, E0313, pm->name.offset, NULL);
                return false;
            }
        }
    }
    if (fn->is_drop) {
        StructDecl *sd;
        TypeId pty;
        if (fn->nparams != 1 || fn->ret_type_id != TID_VOID ||
            fn->params[0].type.is_ref) {
            diag_set(s->diag, E0349, fn->drop_type_offset, NULL);
            return false;
        }
        pty = fn->params[0].type.resolved;
        if (type_kind(s, pty) != TY_STRUCT) {
            diag_set(s->diag, E0349, fn->drop_type_offset,
                     "drop target must be a struct type");
            return false;
        }
        sd = s->prog->types[pty].st;
        if (sd == NULL || sd->origin != NULL || sd->ntype_params > 0) {
            diag_set(s->diag, E0349, fn->drop_type_offset,
                     "drop target must be a non-generic struct");
            return false;
        }
        if (!require_own_drop(s, sd, fn->drop_type_offset)) {
            return false;
        }
        if (sd->drop_fn != fn) {
            diag_set(s->diag, E0349, fn->drop_type_offset,
                     "duplicate drop declaration");
            return false;
        }
    }
    if (fn->is_export) {
        s->ffi_ctx--;
    }
    return true;
}

static int typeref_type_param_index(Ident name, const GenericParamDecl *params,
                                      size_t nparams) {
    size_t i;
    for (i = 0; i < nparams; i++) {
        if (ident_eq(params[i].name, name)) {
            return (int)i;
        }
    }
    return -1;
}

static bool validate_generic_typeref(Sema *s, TypeRef *tr,
                                     GenericParamDecl *tparams,
                                     size_t ntparams,
                                     bool allow_ref) {
    TypeKind base_kind = TY_VOID;
    bool base_is_tparam = false;
    size_t i;
    if (tr->is_ref) {
        if (!allow_ref) {
            diag_set(s->diag, E0327, tr->span.offset, NULL);
            return false;
        }
        if (tr->is_array) {
            diag_set(s->diag, E0343, tr->span.offset,
                     "arrays cannot be the base of a reference type");
            return false;
        }
    }
    if (tr->is_projection) {
        return validate_typeref_semantics(s, tr, false, tparams, ntparams,
                                          NULL, 0, allow_ref, false);
    }
    if (!tr->is_named) {
        if ((size_t)tr->builtin > (size_t)TID_BUF) {
            diag_set(s->diag, E0303, tr->base_span.offset, NULL);
            return false;
        }
        base_kind = (TypeKind)tr->builtin;
        if (tr->ntype_args != 0) {
            diag_set(s->diag, E0342, tr->name.offset, NULL);
            return false;
        }
    } else {
        int idx = typeref_type_param_index(tr->name, tparams, ntparams);
        if (idx >= 0) {
            GenericParamDecl *gp = &tparams[idx];
            base_is_tparam = true;
            if (gp->kind_arity > 0) {
                if (tr->ntype_args != gp->kind_arity) {
                    diag_set(s->diag, E0422, tr->base_span.offset,
                             "type constructor arity mismatch");
                    return false;
                }
                for (i = 0; i < tr->ntype_args; i++) {
                    if (!validate_generic_typeref(s, &tr->type_args[i],
                                                  tparams, ntparams, false)) {
                        return false;
                    }
                }
            } else if (tr->ntype_args != 0) {
                diag_set(s->diag, E0422, tr->base_span.offset,
                         "type parameter does not accept type arguments");
                return false;
            }
        } else if (ident_eq_cstr(tr->name, SEMA_THREAD_TYPE_NAME,
                                 sizeof(SEMA_THREAD_TYPE_NAME) - 1u)) {
            base_kind = TY_THREAD;
            if (tr->ntype_args != 0) {
                diag_set(s->diag, E0342, tr->name.offset, NULL);
                return false;
            }
        } else if (ident_eq_cstr(tr->name, "buf", 3)) {
            base_kind = TY_BUF;
            if (tr->ntype_args != 0) {
                diag_set(s->diag, E0342, tr->name.offset, NULL);
                return false;
            }
        } else {
            StructDecl *sd = NULL;
            EnumDecl *ed = NULL;
            bool is_struct = false;
            size_t want_args;
            if (!type_decl_lookup(s, tr->name, &sd, &ed, &is_struct)) {
                diag_set(s->diag, E0303, tr->base_span.offset, NULL);
                return false;
            }
            want_args = is_struct ? sd->ntype_params : ed->ntype_params;
            if (tr->ntype_args != want_args) {
                diag_set(s->diag, E0342, tr->name.offset,
                         want_args == 0 ? "non-generic type takes no type arguments"
                                        : "wrong number of type arguments");
                return false;
            }
            base_kind = is_struct ? TY_STRUCT : TY_ENUM;
            {
                GenericParamDecl *ep = is_struct ? sd->type_params
                                                 : ed->type_params;
                for (i = 0; i < tr->ntype_args; i++) {
                    TypeRef *a = &tr->type_args[i];
                    if (i < want_args && ep != NULL &&
                        ep[i].kind_arity > 0) {
                        bool ok = false;
                        if (!a->is_ref && !a->is_array && !a->is_projection &&
                            a->is_named && a->ntype_args == 0) {
                            int pi = typeref_type_param_index(a->name,
                                                              tparams,
                                                              ntparams);
                            if (pi >= 0 &&
                                tparams[pi].kind_arity == ep[i].kind_arity) {
                                ok = true;
                            } else {
                                StructDecl *asd = NULL;
                                EnumDecl *aed = NULL;
                                bool astruct = false;
                                if (type_decl_lookup(s, a->name, &asd, &aed,
                                                     &astruct)) {
                                    size_t ar = astruct
                                                    ? asd->ntype_params
                                                    : aed->ntype_params;
                                    if (ar == ep[i].kind_arity) {
                                        ok = true;
                                    }
                                }
                            }
                        }
                        if (!ok) {
                            diag_set(s->diag, E0422, a->base_span.offset,
                                     "higher-kinded type argument must be a type constructor");
                            return false;
                        }
                    } else if (!validate_generic_typeref(s, a, tparams,
                                                         ntparams, false)) {
                        return false;
                    }
                }
            }
        }
    }
    if (tr->is_ref) {
        if (!base_is_tparam && base_kind == TY_VOID) {
            diag_set(s->diag, E0319, tr->base_span.offset, NULL);
            return false;
        }
    } else if (tr->is_array) {
        if (!base_is_tparam && base_kind == TY_VOID) {
            diag_set(s->diag, E0319, tr->base_span.offset, NULL);
            return false;
        }
        if (!base_is_tparam && !typekind_is_copy_scalar(base_kind)) {
            diag_set(s->diag, E0343, tr->base_span.offset,
                     "array element type must be Copy scalar or str");
            return false;
        }
        if (tr->array_len == 0 || tr->array_len > AEGIR_MAX_ARRAY_LEN) {
            diag_set(s->diag, E0343, tr->span.offset,
                     "array length must be 1..65536");
            return false;
        }
    }
    return true;
}

static bool typeref_alpha_equal(const TypeRef *a, const TypeRef *b,
                                const GenericParamDecl *atp, size_t natp,
                                const GenericParamDecl *btp, size_t nbtp) {
    size_t i;
    if (a->is_ref != b->is_ref || a->ref_mut != b->ref_mut ||
        a->is_array != b->is_array || a->is_named != b->is_named ||
        a->is_projection != b->is_projection) {
        return false;
    }
    if (a->is_projection && !ident_eq(a->projection, b->projection)) {
        return false;
    }
    if (a->is_array && a->array_len != b->array_len) {
        return false;
    }
    if (!a->is_named) {
        if (a->builtin != b->builtin || a->ntype_args != b->ntype_args) {
            return false;
        }
    } else {
        int ai = typeref_type_param_index(a->name, atp, natp);
        int bi = typeref_type_param_index(b->name, btp, nbtp);
        if (ai >= 0 || bi >= 0) {
            if (ai < 0 || bi < 0 || ai != bi) {
                return false;
            }
            if (a->ntype_args != 0 || b->ntype_args != 0) {
                return false;
            }
        } else {
            if (a->name.len != b->name.len ||
                memcmp(a->name.data, b->name.data, a->name.len) != 0 ||
                a->ntype_args != b->ntype_args) {
                return false;
            }
        }
    }
    for (i = 0; i < a->ntype_args; i++) {
        if (i >= b->ntype_args ||
            !typeref_alpha_equal(&a->type_args[i], &b->type_args[i],
                                 atp, natp, btp, nbtp)) {
            return false;
        }
    }
    return true;
}

static bool contract_expr_alpha_equal(const Expr *a, const Expr *b,
                                      const FunctionDecl *afn,
                                      const FunctionDecl *bfn) {
    size_t i;
    while (a != NULL && a->kind == EX_GROUP) {
        a = a->u.group.inner;
    }
    while (b != NULL && b->kind == EX_GROUP) {
        b = b->u.group.inner;
    }
    if (a == NULL || b == NULL) {
        return a == b;
    }
    if (a->kind != b->kind) {
        return false;
    }
    switch (a->kind) {
    case EX_INT:
        return a->u.int_lit.value == b->u.int_lit.value;
    case EX_FLOAT:
        return a->u.float_lit.len == b->u.float_lit.len &&
               memcmp(a->u.float_lit.text, b->u.float_lit.text,
                      a->u.float_lit.len) == 0;
    case EX_BOOL:
        return a->u.bool_lit.value == b->u.bool_lit.value;
    case EX_STR:
        return a->u.str_lit.len == b->u.str_lit.len &&
               memcmp(a->u.str_lit.data, b->u.str_lit.data,
                      a->u.str_lit.len) == 0;
    case EX_VAR: {
        size_t ai;
        int apos = -1;
        int bpos = -1;
        for (ai = 0; ai < afn->nparams; ai++) {
            if (ident_eq(afn->params[ai].name, a->u.var.name)) {
                apos = (int)ai;
                break;
            }
        }
        for (ai = 0; ai < bfn->nparams; ai++) {
            if (ident_eq(bfn->params[ai].name, b->u.var.name)) {
                bpos = (int)ai;
                break;
            }
        }
        if (apos >= 0 || bpos >= 0) {
            return apos >= 0 && bpos >= 0 && apos == bpos;
        }
        return ident_eq(a->u.var.name, b->u.var.name);
    }
    case EX_UNARY:
        return a->u.unary.op == b->u.unary.op &&
               contract_expr_alpha_equal(a->u.unary.operand,
                                         b->u.unary.operand, afn, bfn);
    case EX_CHAIN:
        if (a->u.chain.count != b->u.chain.count ||
            !contract_expr_alpha_equal(a->u.chain.first,
                                       b->u.chain.first, afn, bfn)) {
            return false;
        }
        for (i = 0; i < a->u.chain.count; i++) {
            if (a->u.chain.ops[i].op != b->u.chain.ops[i].op ||
                !contract_expr_alpha_equal(a->u.chain.rest[i],
                                           b->u.chain.rest[i], afn, bfn)) {
                return false;
            }
        }
        return true;
    case EX_CAST:
        return typeref_alpha_equal(&a->u.cast.type, &b->u.cast.type,
                                   afn->type_params, afn->ntype_params,
                                   bfn->type_params, bfn->ntype_params) &&
               contract_expr_alpha_equal(a->u.cast.operand,
                                         b->u.cast.operand, afn, bfn);
    case EX_FIELD:
        return ident_eq(a->u.field.field, b->u.field.field) &&
               contract_expr_alpha_equal(a->u.field.base,
                                         b->u.field.base, afn, bfn);
    case EX_CALL:
        if (!ident_eq(a->u.call.callee, b->u.call.callee) ||
            a->u.call.nargs != b->u.call.nargs) {
            return false;
        }
        for (i = 0; i < a->u.call.nargs; i++) {
            if (!contract_expr_alpha_equal(a->u.call.args[i],
                                           b->u.call.args[i], afn, bfn)) {
                return false;
            }
        }
        return true;
    case EX_BORROW:
        return a->u.borrow.is_mut == b->u.borrow.is_mut &&
               contract_expr_alpha_equal(a->u.borrow.operand,
                                         b->u.borrow.operand, afn, bfn);
    default:
        return false;
    }
}

static bool prototype_clauses_match(const Sema *s, const FunctionDecl *pr,
                                    const FunctionDecl *def) {
    size_t pi;
    size_t di;
    uint8_t *used;
    bool ok = true;
    (void)s;
    if (pr->nclauses == 0) {
        return true;
    }
    if (def->nclauses < pr->nclauses) {
        return false;
    }
    used = (uint8_t *)calloc(def->nclauses, sizeof(uint8_t));
    if (used == NULL) {
        internal_error_fatal("out of memory matching prototype contracts");
    }
    for (pi = 0; pi < pr->nclauses && ok; pi++) {
        bool found = false;
        for (di = 0; di < def->nclauses; di++) {
            if (used[di] != 0u || def->clauses[di].kind != pr->clauses[pi].kind) {
                continue;
            }
            if (contract_expr_alpha_equal(pr->clauses[pi].expr,
                                          def->clauses[di].expr, pr, def)) {
                used[di] = 1u;
                found = true;
                break;
            }
        }
        if (!found) {
            ok = false;
        }
    }
    free(used);
    return ok;
}

static bool signature_prototype(Sema *s, FunctionDecl *fn) {
    size_t pi;
    bool generic = fn->ntype_params > 0;
    if (generic) {
        if (!validate_generic_typeref(s, &fn->ret_type, fn->type_params,
                                      fn->ntype_params, true)) {
            return false;
        }
        for (pi = 0; pi < fn->nparams; pi++) {
            Param *pm = &fn->params[pi];
            size_t pj;
            if (!validate_generic_typeref(s, &pm->type, fn->type_params,
                                          fn->ntype_params, true)) {
                return false;
            }
            for (pj = 0; pj < pi; pj++) {
                if (ident_eq(fn->params[pj].name, pm->name)) {
                    diag_set(s->diag, E0313, pm->name.offset, NULL);
                    return false;
                }
            }
        }
        if (top_decl_conflict(s, fn->name, fn->name_offset, TD_PROTOTYPE,
                              true)) {
            diag_set(s->diag, E0302, fn->name_offset, NULL);
            return false;
        }
        return true;
    }
    if (!resolve_type(s, &fn->ret_type, true)) {
        return false;
    }
    fn->ret_type_id = fn->ret_type.resolved;
    if (top_decl_conflict(s, fn->name, fn->name_offset, TD_PROTOTYPE,
                          false)) {
        diag_set(s->diag, E0302, fn->name_offset, NULL);
        return false;
    }
    for (pi = 0; pi < fn->nparams; pi++) {
        Param *pm = &fn->params[pi];
        size_t pj;
        if (!resolve_type(s, &pm->type, true)) {
            return false;
        }
        if (!pm->type.is_ref &&
            type_kind(s, pm->type.resolved) == TY_VOID) {
            diag_set(s->diag, E0319, pm->type.span.offset, NULL);
            return false;
        }
        for (pj = 0; pj < pi; pj++) {
            if (ident_eq(fn->params[pj].name, pm->name)) {
                diag_set(s->diag, E0313, pm->name.offset, NULL);
                return false;
            }
        }
    }
    return true;
}

/* Attach destructors to their structs before any type is resolved: generic
 * instances created while checking declarations must already see them, and
 * drop-dependent type rules must not depend on declaration order. Invalid
 * targets stay unattached and are diagnosed by the signature pass. */
static void drop_attach_pass(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nitems; i++) {
        TopItem *it = &s->prog->items[i];
        FunctionDecl *fn;
        StructDecl *sd = NULL;
        bool is_struct = false;
        size_t off = 0;
        if (it->kind != TOP_FUNCTION) {
            continue;
        }
        fn = (FunctionDecl *)it->ptr;
        if (!fn->is_drop) {
            continue;
        }
        s->has_drop = true;
        if (type_decl_lookup(s, fn->drop_type_name, &sd, NULL, &is_struct) &&
            is_struct && sd->drop_fn == NULL &&
            (!sd->is_sealed ||
             sema_module_of_offset(s, sd->name_offset) ==
                 sema_module_of_offset(s, fn->drop_type_offset)) &&
            (fn->is_template
                 ? generic_drop_shape_error(fn, sd, &off) == NULL
                 : sd->ntype_params == 0)) {
            sd->drop_fn = fn;
        }
    }
}

static bool signature_pass(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nitems; i++) {
        TopItem *it = &s->prog->items[i];
        if (it->kind == TOP_PROTOTYPE) {
            FunctionDecl *fn = (FunctionDecl *)it->ptr;
            sema_set_mod(s, fn->name_offset);
            if (!signature_prototype(s, fn)) {
                return false;
            }
        } else if (it->kind == TOP_FUNCTION) {
            FunctionDecl *fn = (FunctionDecl *)it->ptr;
            sema_set_mod(s, fn->name_offset);
            if (!signature_function(s, fn)) {
                return false;
            }
        }
    }
    return true;
}

static bool prototype_match_pass(Sema *s) {
    size_t i;
    NameMap defs;
    NameMap generic_defs;
    memset(&defs, 0, sizeof(defs));
    memset(&generic_defs, 0, sizeof(generic_defs));
    for (i = 0; s->prog->nprotos > 0 && i < s->prog->nfuncs; i++) {
        FunctionDecl *fn = s->prog->funcs[i];
        if (fn->origin == NULL && !fn->is_extern && !fn->is_export &&
            !fn->is_drop && fn->body != NULL) {
            name_map_insert(s, fn->is_template ? &generic_defs : &defs,
                            fn->name, fn);
        }
    }
    for (i = 0; i < s->prog->nprotos; i++) {
        FunctionDecl *pr = s->prog->protos[i];
        bool generic = pr->ntype_params > 0;
        FunctionDecl *def = (FunctionDecl *)name_map_get(
            generic ? &generic_defs : &defs, pr->name);
        size_t pi;
        if (def == NULL) {
            diag_set(s->diag, E0359, pr->name_offset,
                     "prototype has no matching definition");
            return false;
        }
        if (pr->is_pub != def->is_pub) {
            diag_set(s->diag, E0359, pr->name_offset,
                     "prototype visibility does not match definition");
            return false;
        }
        if (generic) {
            if (def->ntype_params != pr->ntype_params ||
                !typeref_alpha_equal(&pr->ret_type, &def->ret_type,
                                     pr->type_params, pr->ntype_params,
                                     def->type_params, def->ntype_params) ||
                pr->nparams != def->nparams) {
                diag_set(s->diag, E0359, pr->name_offset,
                         "prototype does not match definition");
                return false;
            }
            for (pi = 0; pi < pr->nparams; pi++) {
                if (!typeref_alpha_equal(&pr->params[pi].type,
                                         &def->params[pi].type,
                                         pr->type_params, pr->ntype_params,
                                         def->type_params,
                                         def->ntype_params)) {
                    diag_set(s->diag, E0359, pr->name_offset,
                             "prototype does not match definition");
                    return false;
                }
            }
        } else {
            if (pr->ret_type_id != def->ret_type_id ||
                pr->nparams != def->nparams) {
                diag_set(s->diag, E0359, pr->name_offset,
                         "prototype does not match definition");
                return false;
            }
            for (pi = 0; pi < pr->nparams; pi++) {
                if (pr->params[pi].type.resolved !=
                    def->params[pi].type.resolved) {
                    diag_set(s->diag, E0359, pr->name_offset,
                             "prototype does not match definition");
                    return false;
                }
            }
        }
        if (!prototype_clauses_match(s, pr, def)) {
            diag_set(s->diag, E0359, pr->name_offset,
                     "prototype contracts do not match definition");
            return false;
        }
    }
    return true;
}

static Ident sema_internal_ident(Sema *s, const char *text, size_t len) {
    Ident id;
    char *data = (char *)arena_alloc(s->arena, len + 1u);
    memcpy(data, text, len);
    data[len] = '\0';
    id.data = data;
    id.len = len;
    id.offset = 0;
    return id;
}

static bool global_type_pass(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nglobals; i++) {
        GlobalDecl *gd = s->prog->globals[i];
        TypeKind k;
        sema_set_mod(s, gd->name_offset);
        if (!resolve_type(s, &gd->type, true)) {
            return false;
        }
        gd->type_id = gd->type.resolved;
        k = type_kind(s, gd->type_id);
        if (k == TY_VOID) {
            diag_set(s->diag, E0319, gd->type.span.offset, NULL);
            return false;
        }
        if (gd->thread_local) {
            if (k != TY_BOOL && !typekind_is_integer(k)) {
                diag_set(s->diag, E0441, gd->type.span.offset,
                         "@thread_local requires a bool or integer scalar type");
                return false;
            }
            if (top_decl_conflict(s, gd->name, gd->name_offset, TD_GLOBAL,
                                  false)) {
                diag_set(s->diag, E0302, gd->name_offset, NULL);
                return false;
            }
            continue;
        }
        if (k == TY_REF_SHARED || k == TY_REF_MUT) {
            TypeId inner = type_def(s, gd->type_id)->base;
            TypeKind ik = type_kind(s, inner);
            if (ik == TY_VOID) {
                diag_set(s->diag, E0319, gd->type.base_span.offset, NULL);
                return false;
            }
            if (ik == TY_BUF || ik == TY_THREAD ||
                ik == TY_REF_SHARED || ik == TY_REF_MUT) {
                diag_set(s->diag, E0358, gd->type.span.offset,
                         "reference global has unsupported target type");
                return false;
            }
            if (s->has_spawn) {
                diag_set(s->diag, E0358, gd->type.span.offset,
                         "reference globals require a single-threaded program");
                return false;
            }
        } else {
            if (k == TY_BUF || k == TY_THREAD) {
                diag_set(s->diag, E0358, gd->type.span.offset,
                         "global type must be readable and Send");
                return false;
            }
            if (!type_is_send_id(s, gd->type_id)) {
                diag_set(s->diag, E0358, gd->type.span.offset,
                         "global type must be readable and Send");
                return false;
            }
            if (type_needs_drop(s, gd->type_id) && s->has_spawn) {
                diag_set(s->diag, E0358, gd->type.span.offset,
                         "drop-managed globals require a single-threaded program");
                return false;
            }
        }
        if (top_decl_conflict(s, gd->name, gd->name_offset, TD_GLOBAL,
                              false)) {
            diag_set(s->diag, E0302, gd->name_offset, NULL);
            return false;
        }
    }
    return true;
}

static bool global_ref_setup(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nglobals; i++) {
        GlobalDecl *gd = s->prog->globals[i];
        sema_set_mod(s, gd->name_offset);
        TypeKind k = type_kind(s, gd->type_id);
        Expr *root;
        Expr *op;
        GlobalDecl *target;
        TypeId inner;
        bool want_mut;
        if (k != TY_REF_SHARED && k != TY_REF_MUT) {
            continue;
        }
        root = unwrap_group_expr(gd->init);
        if (root == NULL || root->kind != EX_BORROW ||
            root->u.borrow.operand == NULL ||
            root->u.borrow.operand->kind != EX_VAR) {
            diag_set(s->diag, E0358, gd->init != NULL ? gd->init->span.offset
                                                      : gd->name_offset,
                     "reference global initializer must borrow a module global");
            return false;
        }
        op = root->u.borrow.operand;
        target = global_lookup(s, op->u.var.name);
        if (target == NULL) {
            diag_set(s->diag, E0358, op->u.var.name.offset,
                     "reference global initializer must borrow a module global");
            return false;
        }
        inner = type_def(s, gd->type_id)->base;
        want_mut = type_is_ref_mut_id(s, gd->type_id);
        if (target->index >= gd->index) {
            diag_set(s->diag, E0358, op->u.var.name.offset,
                     "reference global target must be declared earlier");
            return false;
        }
        if (type_is_ref_id(s, target->type_id) ||
            target->type_id != inner) {
            diag_set(s->diag, E0358, op->u.var.name.offset,
                     "reference global target type mismatch");
            return false;
        }
        if (target->thread_local) {
            diag_set(s->diag, E0441, op->u.var.name.offset,
                     "reference globals cannot alias thread-local globals");
            return false;
        }
        if (root->u.borrow.is_mut != want_mut) {
            diag_set(s->diag, E0358, root->u.borrow.amp_offset,
                     "reference global mutability mismatch");
            return false;
        }
        if (target->ref_borrowed_mut ||
            (want_mut && target->ref_borrowed)) {
            diag_set(s->diag, E0358, root->u.borrow.amp_offset,
                     "global is already borrowed by a reference global");
            return false;
        }
        target->ref_borrowed = true;
        if (want_mut) {
            target->ref_borrowed_mut = true;
        }
        gd->has_ref_target = true;
        gd->ref_target_index = target->index;
        gd->ref_is_mut = want_mut;
        gd->is_runtime_init = true;
    }
    return true;
}

static bool global_init_pass(Sema *s) {
    size_t i;
    FunctionDecl *init_fn = NULL;
    bool init_started = false;
    for (i = 0; i < s->prog->nglobals; i++) {
        GlobalDecl *gd = s->prog->globals[i];
        TypeKind k = type_kind(s, gd->type_id);
        bool is_scalar_int_bool = (k == TY_BOOL || typekind_is_integer(k));
        sema_set_mod(s, gd->name_offset);
        bool use_static = is_scalar_int_bool &&
                          expr_is_const_candidate(s, gd->init) &&
                          !gd->has_ref_target;
        if (gd->thread_local && !use_static) {
            diag_set(s->diag, E0441, gd->init != NULL ? gd->init->span.offset
                                                      : gd->name_offset,
                     "thread-local global initializer must be a compile-time constant");
            return false;
        }
        if (use_static) {
            ConstValue val;
            bool old_mode = s->const_mode;
            DiagCode old_error = s->const_error;
            uint32_t old_depth = s->const_depth;
            bool old_init = s->in_global_init;
            bool ok;
            memset(&val, 0, sizeof(val));
            s->const_mode = true;
            s->const_error = gd->thread_local ? E0441 : E0358;
            s->const_depth++;
            s->in_global_init = true;
            ok = check_expr(s, gd->init, gd->type_id, E0304, SIZE_MAX) &&
                 const_eval_expr(s, gd->init, &val);
            s->const_depth = old_depth;
            s->const_mode = old_mode;
            s->const_error = old_error;
            s->in_global_init = old_init;
            if (!ok) {
                return false;
            }
            if (val.kind != CONST_BOOL && val.kind != CONST_INT) {
                diag_set(s->diag, E0358, gd->init->span.offset,
                         "global initializer is not a compile-time constant");
                return false;
            }
            gd->value_kind = val.kind;
            if (val.kind == CONST_BOOL) {
                gd->bool_value = val.b;
            } else if (const_signed(gd->type_id)) {
                int64_t x = const_signed_value(gd->type_id, val.bits);
                if (x < 0) {
                    gd->int_neg = true;
                    gd->int_mag = (uint64_t)(-(x + 1)) + 1u;
                } else {
                    gd->int_neg = false;
                    gd->int_mag = (uint64_t)x;
                }
            } else {
                gd->int_neg = false;
                gd->int_mag = const_unsigned_value(gd->type_id, val.bits);
            }
            gd->is_runtime_init = false;
            gd->needs_fini = false;
            continue;
        }
        if (!init_started) {
            init_fn = (FunctionDecl *)arena_alloc(s->arena,
                                                  sizeof(FunctionDecl));
            memset(init_fn, 0, sizeof(*init_fn));
            init_fn->name = sema_internal_ident(s, "__ag_init", 9u);
            init_fn->ret_type_id = TID_VOID;
            init_fn->nparams = 0;
            init_fn->result_slot = UINT32_MAX;
            init_fn->is_init = true;
            init_fn->emitted = true;
            init_fn->old_slots = NULL;
            init_fn->param_drop_flags = NULL;
            s->pending_init_fn = init_fn;
            s->local_types.items = NULL;
            s->local_types.len = 0;
            s->local_types.cap = 0;
            s->moved.items = NULL;
            s->moved.len = 0;
            s->moved.cap = 0;
            s->ref_ext.items = NULL;
            s->ref_ext.len = 0;
            s->ref_ext.cap = 0;
            s->borrows = NULL;
            s->nborrows = 0;
            s->borrows_cap = 0;
            s->next_borrow_id = 1;
            s->nll_ctx = NULL;
            s->cur_fn_has_goto = false;
            s->nll_collecting_local = false;
            s->scope_count = 0;
            s->loop_top = 0;
            s->carry_top = 0;
            s->loop_depth = 0;
            s->defer_top = 0;
            s->contract_mode = false;
            s->contract_ensures = false;
            s->cur_fn = init_fn;
            s->cur_ret = TID_VOID;
            init_started = true;
        }
        {
            bool old_init = s->in_global_init;
            uint32_t old_allow = s->allow_global_borrow_init;
            bool ok;
            s->in_global_init = true;
            s->allow_global_borrow_init = gd->has_ref_target
                                              ? gd->ref_target_index
                                              : UINT32_MAX;
            s->nborrows = 0;
            s->next_borrow_id = 1;
            ok = check_expr(s, gd->init, gd->type_id, E0304, SIZE_MAX);
            s->nborrows = 0;
            s->in_global_init = old_init;
            s->allow_global_borrow_init = old_allow;
            if (!ok) {
                return false;
            }
        }
        gd->is_runtime_init = true;
        gd->needs_fini = type_needs_cleanup(s, gd->type_id);
    }
    if (init_fn != NULL) {
        if (s->local_types.len > (size_t)UINT32_MAX) {
            internal_error_fatal("too many global initializer temps");
        }
        init_fn->local_count = (uint32_t)s->local_types.len;
        init_fn->local_types = s->local_types.items;
        s->prog->init_fn = init_fn;
    }
    return true;
}

typedef struct GlobalDeps {
    uint32_t *items;
    size_t len;
    size_t cap;
} GlobalDeps;

static bool deps_add(GlobalDeps *d, uint32_t idx) {
    if (d->len == d->cap) {
        size_t new_cap = d->cap == 0 ? 4u : d->cap * 2u;
        uint32_t *tmp;
        if (new_cap < d->cap ||
            new_cap > SIZE_MAX / sizeof(uint32_t)) {
            return false;
        }
        tmp = (uint32_t *)realloc(d->items, new_cap * sizeof(uint32_t));
        if (tmp == NULL) {
            return false;
        }
        d->items = tmp;
        d->cap = new_cap;
    }
    d->items[d->len++] = idx;
    return true;
}

static bool global_dependency_pass(Sema *s) {
    size_t n = s->prog->nglobals;
    GlobalDeps *deps;
    uint8_t *done;
    size_t runtime_count = 0;
    size_t i;
    size_t emitted = 0;
    size_t *order;
    if (n == 0) {
        return true;
    }
    deps = (GlobalDeps *)calloc(n, sizeof(GlobalDeps));
    done = (uint8_t *)calloc(n, sizeof(uint8_t));
    order = (size_t *)calloc(n, sizeof(size_t));
    if (deps == NULL || done == NULL || order == NULL) {
        free(deps);
        free(done);
        free(order);
        internal_error_fatal("out of memory ordering global initializers");
    }
    for (i = 0; i < n; i++) {
        GlobalDecl *gd = s->prog->globals[i];
        if (!gd->is_runtime_init) {
            done[i] = 1u;
            continue;
        }
        runtime_count++;
        {
            GlobalWalk gw;
            uint8_t *seen = (uint8_t *)calloc(n, sizeof(uint8_t));
            size_t *offsets = (size_t *)malloc(n * sizeof(size_t));
            uint8_t *fseen = (uint8_t *)calloc(
                s->prog->nfuncs == 0 ? 1u : s->prog->nfuncs, 1u);
            size_t j;
            if (seen == NULL || offsets == NULL || fseen == NULL) {
                free(seen);
                free(offsets);
                free(fseen);
                internal_error_fatal("out of memory scanning global dependencies");
            }
            for (j = 0; j < n; j++) {
                offsets[j] = SIZE_MAX;
            }
            memset(&gw, 0, sizeof(gw));
            gw.s = s;
            gw.seen = seen;
            gw.offsets = offsets;
            gw.nglobals = n;
            gw.fn_seen = fseen;
            gw.nfn = s->prog->nfuncs;
            gw.follow_calls = true;
            walk_global_expr(&gw, gd->init);
            if (gw.saw_spawn) {
                free(seen);
                free(offsets);
                free(fseen);
                diag_set(s->diag, E0358, gd->name_offset,
                         "global initializer cannot spawn threads");
                goto fail;
            }
            if (seen[i] != 0u) {
                size_t off = offsets[i] != SIZE_MAX ? offsets[i]
                                                    : gd->name_offset;
                free(seen);
                free(offsets);
                free(fseen);
                diag_set(s->diag, E0358, off,
                         "global initializer cannot reference itself");
                goto fail;
            }
            for (j = 0; j < n; j++) {
                if (seen[j] != 0u && s->prog->globals[j]->is_runtime_init) {
                    if (!deps_add(&deps[i], (uint32_t)j)) {
                        free(seen);
                        free(offsets);
                        free(fseen);
                        internal_error_fatal("out of memory recording global dependency");
                    }
                }
            }
            free(seen);
            free(offsets);
            free(fseen);
        }
    }
    while (emitted < runtime_count) {
        size_t pick = n;
        for (i = 0; i < n; i++) {
            GlobalDecl *gd = s->prog->globals[i];
            size_t di;
            bool ready = true;
            if (!gd->is_runtime_init || done[i] != 0u) {
                continue;
            }
            for (di = 0; di < deps[i].len; di++) {
                uint32_t dep = deps[i].items[di];
                if (dep >= n || done[dep] == 0u) {
                    ready = false;
                    break;
                }
            }
            if (ready) {
                pick = i;
                break;
            }
        }
        if (pick == n) {
            size_t first = n;
            for (i = 0; i < n; i++) {
                if (s->prog->globals[i]->is_runtime_init &&
                    done[i] == 0u) {
                    first = i;
                    break;
                }
            }
            diag_set(s->diag, E0358,
                     first < n ? s->prog->globals[first]->name_offset : 0,
                     "cyclic global initialization dependency");
            goto fail;
        }
        done[pick] = 1u;
        order[emitted++] = pick;
    }
    s->prog->ninit_order = emitted;
    if (emitted > 0) {
        size_t bytes = emitted * sizeof(uint32_t);
        uint32_t *out = (uint32_t *)arena_alloc(s->arena, bytes);
        for (i = 0; i < emitted; i++) {
            out[i] = (uint32_t)order[i];
        }
        s->prog->init_order = out;
    }
    for (i = 0; i < n; i++) {
        free(deps[i].items);
    }
    free(deps);
    free(done);
    free(order);
    return true;
fail:
    for (i = 0; i < n; i++) {
        free(deps[i].items);
    }
    free(deps);
    free(done);
    free(order);
    return false;
}

static void sema_append_hidden_functions(Sema *s) {
    size_t i;
    bool need_fini = false;
    if (s->pending_init_fn != NULL) {
        sema_push_function(s, s->pending_init_fn);
        s->prog->init_fn = s->pending_init_fn;
    }
    for (i = 0; i < s->prog->nglobals; i++) {
        GlobalDecl *gd = s->prog->globals[i];
        if (!gd->is_runtime_init) {
            gd->needs_fini = false;
            continue;
        }
        gd->needs_fini = type_needs_cleanup(s, gd->type_id);
        if (gd->needs_fini) {
            need_fini = true;
        }
    }
    if (need_fini) {
        FunctionDecl *fini = (FunctionDecl *)arena_alloc(
            s->arena, sizeof(FunctionDecl));
        memset(fini, 0, sizeof(*fini));
        fini->name = sema_internal_ident(s, "__ag_fini", 9u);
        fini->ret_type_id = TID_VOID;
        fini->nparams = 0;
        fini->result_slot = UINT32_MAX;
        fini->is_fini = true;
        fini->emitted = true;
        fini->old_slots = NULL;
        fini->param_drop_flags = NULL;
        sema_push_function(s, fini);
        s->prog->fini_fn = fini;
    }
}

/* Shared field/payload rules for one component of a drop-managed aggregate. */
static bool drop_component_check(Sema *s, TypeId owner, const TypeRef *part) {
    MarkSet *seen;
    bool cyclic;
    if (part->resolved == TID_INVALID) {
        return true;
    }
    if (type_contains_ref(s, part->resolved)) {
        diag_set(s->diag, E0349, part->span.offset,
                 "drop-managed types cannot contain references");
        return false;
    }
    seen = marks_begin(s);
    cyclic = type_reaches_id(s, part->resolved, owner, seen);
    marks_end(s, seen);
    if (cyclic) {
        diag_set(s->diag, E0349, part->span.offset,
                 "recursive aggregate types cannot be drop-managed");
        return false;
    }
    return true;
}

/* Runs once over declared types and again after bodies for the instances they
 * created; `*from_struct`/`*from_enum` remember what was already checked. */
static bool drop_restrictions_check(Sema *s, size_t *from_struct,
                                    size_t *from_enum) {
    size_t i;
    if (!s->has_drop) {
        return true;
    }
    for (i = *from_struct; i < s->prog->nstructs; i++) {
        const StructDecl *sd = s->prog->structs[i];
        size_t fi;
        if ((sd->origin == NULL && sd->ntype_params > 0) ||
            !type_needs_drop(s, sd->type_id)) {
            continue;
        }
        for (fi = 0; fi < sd->nfields; fi++) {
            if (!drop_component_check(s, sd->type_id, &sd->fields[fi].type)) {
                return false;
            }
        }
    }
    *from_struct = i;
    for (i = *from_enum; i < s->prog->nenums; i++) {
        const EnumDecl *ed = s->prog->enums[i];
        size_t vi;
        if ((ed->origin == NULL && ed->ntype_params > 0) ||
            !type_needs_drop(s, ed->type_id)) {
            continue;
        }
        for (vi = 0; vi < ed->nvariants; vi++) {
            size_t pi;
            for (pi = 0; pi < ed->variants[vi].npayload; pi++) {
                if (!drop_component_check(s, ed->type_id,
                                          &ed->variants[vi].payload[pi])) {
                    return false;
                }
            }
        }
    }
    *from_enum = i;
    return true;
}

/* Aggregates that own drop-managed values without declaring `drop` get one
 * hidden function each; declared destructors destroy their own fields.
 * Copy composites containing `str` also get a hidden retain helper. */
static void sema_append_drop_glue(Sema *s) {
    size_t i;
    for (i = AEGIR_BUILTIN_TYPE_COUNT; i < s->prog->ntypes; i++) {
        if (type_is_recursive_sema(s, (TypeId)i)) {
            s->has_box = true;
            break;
        }
    }
    for (i = AEGIR_BUILTIN_TYPE_COUNT; i < s->prog->ntypes; i++) {
        const TypeDef *td = &s->prog->types[i];
        bool has_user_drop = false;
        size_t off = 0;
        if (td->kind == TY_STRUCT) {
            if (td->st == NULL ||
                (td->st->origin == NULL && td->st->ntype_params > 0)) {
                continue;
            }
            has_user_drop = (td->st->drop_fn != NULL);
            off = td->st->name_offset;
        } else if (td->kind == TY_ENUM) {
            if (td->en == NULL ||
                (td->en->origin == NULL && td->en->ntype_params > 0)) {
                continue;
            }
            off = td->en->name_offset;
        } else if (td->kind == TY_ARRAY) {
            off = 0;
        } else {
            continue;
        }
        if (!has_user_drop && type_needs_cleanup(s, (TypeId)i)) {
            FunctionDecl *fn = (FunctionDecl *)arena_alloc(
                s->arena, sizeof(FunctionDecl));
            memset(fn, 0, sizeof(*fn));
            fn->name = sema_internal_ident(s, "__ag_drop", 9u);
            fn->name_offset = off;
            fn->ret_type_id = TID_VOID;
            fn->nparams = 1;
            fn->params = (Param *)arena_alloc(s->arena, sizeof(Param));
            memset(fn->params, 0, sizeof(Param));
            fn->params[0].name = sema_internal_ident(s, "self", 4u);
            fn->params[0].type.resolved = (TypeId)i;
            fn->local_count = 1;
            fn->local_types = (TypeId *)arena_alloc(s->arena, sizeof(TypeId));
            fn->local_types[0] = (TypeId)i;
            fn->result_slot = UINT32_MAX;
            fn->is_drop_glue = true;
            fn->emitted = true;
            sema_push_function(s, fn);
            s->prog->types[i].drop_glue = fn;
        }
        if (!has_user_drop && type_needs_copy_str_rc(s, (TypeId)i)) {
            FunctionDecl *rfn = (FunctionDecl *)arena_alloc(
                s->arena, sizeof(FunctionDecl));
            memset(rfn, 0, sizeof(*rfn));
            rfn->name = sema_internal_ident(s, "__ag_retain", 11u);
            rfn->name_offset = off;
            rfn->ret_type_id = (TypeId)i;
            rfn->nparams = 1;
            rfn->params = (Param *)arena_alloc(s->arena, sizeof(Param));
            memset(rfn->params, 0, sizeof(Param));
            rfn->params[0].name = sema_internal_ident(s, "self", 4u);
            rfn->params[0].type.resolved = (TypeId)i;
            rfn->local_count = 1;
            rfn->local_types = (TypeId *)arena_alloc(s->arena, sizeof(TypeId));
            rfn->local_types[0] = (TypeId)i;
            rfn->result_slot = UINT32_MAX;
            rfn->is_retain_glue = true;
            rfn->emitted = true;
            sema_push_function(s, rfn);
            s->prog->types[i].retain_glue = rfn;
        }
    }
}

static bool main_check(Sema *s, bool require_main) {
    size_t i;
    FunctionDecl *main_fn = NULL;
    for (i = 0; i < s->prog->nfuncs; i++) {
        if (s->prog->funcs[i]->is_template ||
            s->prog->funcs[i]->origin != NULL) {
            continue;
        }
        if (ident_eq_cstr(s->prog->funcs[i]->name, "main", 4)) {
            main_fn = s->prog->funcs[i];
            s->prog->main_index = (uint32_t)i;
            break;
        }
    }
    if (main_fn == NULL) {
        if (!require_main) {
            return true;
        }
        diag_set(s->diag, E0315, source_line1_offset(s->src), "missing main");
        return false;
    }
    if (main_fn->is_extern || main_fn->is_export ||
        main_fn->ret_type_id != TID_I32 || main_fn->nparams != 0) {
        diag_set(s->diag, E0315, main_fn->name_offset,
                 "main must be i32 main()");
        return false;
    }
    return true;
}

static bool body_pass(Sema *s) {
    size_t fi;
    for (fi = 0; fi < s->prog->nfuncs; fi++) {
        FunctionDecl *fn = s->prog->funcs[fi];
        size_t pi;
        size_t ci;
        bool ok;
        if (fn->is_extern || fn->is_template || fn->emitted) {
            continue;
        }
        sema_set_mod(s, fn->name_offset);
        if (fn->origin != NULL) {
            sema_push_bind(s, fn->type_params, fn->type_arg_ids,
                           fn->ntype_args);
        }
        s->cur_fn = fn;
        s->cur_ret = fn->ret_type_id;
        s->loop_depth = 0;
        s->loop_top = 0;
        s->carry_top = 0;
        s->defer_top = 0;
        s->goto_top = 0;
        s->unchecked_depth = 0;
        s->scope_count = 0;
        s->contract_mode = false;
        s->contract_ensures = false;
        memset(s->contract_counts, 0, sizeof(s->contract_counts));
        s->local_types.items = NULL;
        s->local_types.len = 0;
        s->local_types.cap = 0;
        s->moved.items = NULL;
        s->moved.len = 0;
        s->moved.cap = 0;
        s->ref_ext.items = NULL;
        s->ref_ext.len = 0;
        s->ref_ext.cap = 0;
        s->slot_scope.items = NULL;
        s->slot_scope.len = 0;
        s->slot_scope.cap = 0;
        s->slot_ref_scope.items = NULL;
        s->slot_ref_scope.len = 0;
        s->slot_ref_scope.cap = 0;
        s->slot_ref_src.items = NULL;
        s->slot_ref_src.len = 0;
        s->slot_ref_src.cap = 0;
        s->borrows = NULL;
        s->nborrows = 0;
        s->borrows_cap = 0;
        s->next_borrow_id = 1;
        s->nll_ctx = NULL;
        s->cur_fn_has_goto = sema_has_goto_or_label(fn->body);
        s->nll_collecting_local = false;

        push_scope(s);
        for (pi = 0; pi < fn->nparams; pi++) {
            TypeId t;
            uint32_t slot;
            t = fn->params[pi].type.resolved;
            slot = alloc_slot(s, t);
            if (type_contains_ref(s, t) || type_is_slice_id(s, t)) {
                set_ref_slot_external(s, slot, true);
            }
            slot_scope_set(s, slot, (uint32_t)s->scope_count);
            slot_ref_scope_set(s, slot, (uint32_t)s->scope_count);
            scope_add(s, &s->scopes[s->scope_count - 1],
                      fn->params[pi].name, t, slot);
        }
        fn->param_drop_flags = NULL;
        if (fn->nparams > 0) {
            fn->param_drop_flags = (uint32_t *)arena_alloc(
                s->arena, fn->nparams * sizeof(uint32_t));
            for (pi = 0; pi < fn->nparams; pi++) {
                fn->param_drop_flags[pi] = UINT32_MAX;
            }
            for (pi = 0; pi < fn->nparams; pi++) {
                TypeId pt = fn->params[pi].type.resolved;
                if (fn->is_drop && pi == 0) {
                    continue;
                }
                if (type_needs_flag(s, pt)) {
                    fn->param_drop_flags[pi] = alloc_slot(s, TID_BOOL);
                }
            }
        }
        fn->result_slot = UINT32_MAX;
        fn->uses_result = false;
        if (fn->nparams > 0) {
            fn->old_slots = (uint32_t *)arena_alloc(
                s->arena, fn->nparams * sizeof(uint32_t));
            for (pi = 0; pi < fn->nparams; pi++) {
                fn->old_slots[pi] = UINT32_MAX;
            }
        } else {
            fn->old_slots = NULL;
        }
        for (ci = 0; ci < fn->nclauses; ci++) {
            ContractClause *cl = &fn->clauses[ci];
            if (!check_contract_clause(s, cl, true,
                                       cl->kind == CONTRACT_ENSURES)) {
                pop_scope(s);
                if (fn->origin != NULL) {
                    sema_pop_bind(s);
                }
                return false;
            }
            cl->index = s->contract_counts[cl->kind]++;
        }
        if (!sema_prepare_gotos(s, fn)) {
            pop_scope(s);
            if (fn->origin != NULL) {
                sema_pop_bind(s);
            }
            return false;
        }
        if (fn->is_export) {
            s->ffi_ctx++;
        }
        ok = check_block_items(s, fn->body);
        if (fn->is_export) {
            s->ffi_ctx--;
        }
        pop_scope(s);
        if (fn->origin != NULL) {
            sema_pop_bind(s);
        }
        if (!ok) {
            return false;
        }
        if (s->cur_ret != TID_VOID) {
            if (!guarantees_return(fn->body)) {
                diag_set(s->diag, E0312, fn->body->u.block.rbrace_offset,
                         NULL);
                return false;
            }
        }
        if (s->local_types.len > (size_t)UINT32_MAX) {
            internal_error_fatal("too many local variables");
        }
        fn->local_count = (uint32_t)s->local_types.len;
        fn->local_types = s->local_types.items;
        fn->emitted = true;
    }
    return true;
}

static void sema_make_builtin_traits(Sema *s) {
    TraitDecl *send = (TraitDecl *)arena_alloc(s->arena, sizeof(TraitDecl));
    TraitDecl *share = (TraitDecl *)arena_alloc(s->arena, sizeof(TraitDecl));
    TraitDecl *copy = (TraitDecl *)arena_alloc(s->arena, sizeof(TraitDecl));
    TraitBoundRef *sup;
    memset(send, 0, sizeof(*send));
    memset(share, 0, sizeof(*share));
    send->name.data = "Send";
    send->name.len = 4u;
    send->name_offset = 0u;
    send->index = UINT32_MAX;
    send->is_pub = true;
    share->name.data = "Share";
    share->name.len = 5u;
    share->name_offset = 0u;
    share->index = UINT32_MAX;
    share->is_pub = true;
    memset(copy, 0, sizeof(*copy));
    copy->name.data = "Copy";
    copy->name.len = 4u;
    copy->index = UINT32_MAX;
    copy->is_pub = true;
    sup = (TraitBoundRef *)arena_alloc(s->arena, sizeof(TraitBoundRef));
    sup->name.data = "Send";
    sup->name.len = 4u;
    sup->offset = 0u;
    share->supertraits = sup;
    share->nsupertraits = 1u;
    s->builtin_send = send;
    s->builtin_share = share;
    s->builtin_copy = copy;
    name_map_insert(s, &s->trait_names, send->name, send);
    name_map_insert(s, &s->trait_names, share->name, share);
    name_map_insert(s, &s->trait_names, copy->name, copy);
}

/* Group value declarations by name. Only counts per name matter to users, so
 * the order inside a group does not. */
static void sema_index_top_decls(Sema *s) {
    size_t i;
    for (i = 0; i < s->prog->nitems; i++) {
        const TopItem *it = &s->prog->items[i];
        TopDeclNode *node;
        TopDeclNode *first;
        Ident name;
        if (it->kind == TOP_FUNCTION || it->kind == TOP_PROTOTYPE) {
            const FunctionDecl *fn = (const FunctionDecl *)it->ptr;
            if (it->kind == TOP_FUNCTION && fn->is_drop) {
                continue;
            }
            name = fn->name;
        } else if (it->kind == TOP_CONST) {
            name = ((const ConstDecl *)it->ptr)->name;
        } else if (it->kind == TOP_GLOBAL) {
            name = ((const GlobalDecl *)it->ptr)->name;
        } else {
            continue;
        }
        node = (TopDeclNode *)arena_alloc(s->arena, sizeof(TopDeclNode));
        node->item = it;
        node->next = NULL;
        first = (TopDeclNode *)name_map_get(&s->top_decls, name);
        if (first == NULL) {
            name_map_insert(s, &s->top_decls, name, node);
        } else {
            node->next = first->next;
            first->next = node;
        }
    }
}

static void sema_build_index(Sema *s) {
    size_t i;
    sema_make_builtin_traits(s);
    for (i = 0; i < BI_COUNT; i++) {
        Ident name;
        name.data = SEMA_BUILTINS[i].name;
        name.len = SEMA_BUILTINS[i].name_len;
        name.offset = 0;
        s->builtin_ids[i] = (BuiltinId)i;
        name_map_insert(s, &s->builtin_names, name, &s->builtin_ids[i]);
    }
    sema_index_top_decls(s);
    for (i = 0; i < s->prog->nconsts; i++) {
        ConstDecl *cd = s->prog->consts[i];
        name_map_insert(s, &s->const_names, cd->name, cd);
    }
    for (i = 0; i < s->prog->nglobals; i++) {
        GlobalDecl *gd = s->prog->globals[i];
        name_map_insert(s, &s->global_names, gd->name, gd);
    }
    for (i = 0; i < s->prog->nprotos; i++) {
        FunctionDecl *fn = s->prog->protos[i];
        name_map_insert(s, &s->proto_names, fn->name, fn);
    }
    for (i = 0; i < s->prog->ntraits; i++) {
        TraitDecl *td = s->prog->traits[i];
        name_map_insert(s, &s->trait_names, td->name, td);
    }
    for (i = 0; i < s->prog->nstructs; i++) {
        StructDecl *sd = s->prog->structs[i];
        if (sd->origin == NULL) {
            name_map_insert(s, &s->struct_names, sd->name, sd);
        } else {
            inst_map_insert(s, &s->struct_insts, sd->origin,
                            sd->type_arg_ids, sd->ntype_args, NULL, 0, sd);
        }
    }
    for (i = 0; i < s->prog->nenums; i++) {
        EnumDecl *ed = s->prog->enums[i];
        if (ed->origin == NULL) {
            name_map_insert(s, &s->enum_names, ed->name, ed);
        } else {
            inst_map_insert(s, &s->enum_insts, ed->origin,
                            ed->type_arg_ids, ed->ntype_args, NULL, 0, ed);
        }
    }
    for (i = 0; i < s->prog->nfuncs; i++) {
        FunctionDecl *fn = s->prog->funcs[i];
        if (fn->is_impl_method) {
            if (fn->origin != NULL) {
                inst_map_insert(s, &s->func_insts, fn->origin,
                                fn->type_arg_ids, fn->ntype_args,
                                NULL, 0, fn);
            }
            continue;
        }
        if (fn->origin != NULL) {
            inst_map_insert(s, &s->func_insts, fn->origin,
                            fn->type_arg_ids, fn->ntype_args, NULL, 0, fn);
        } else if (fn->is_template) {
            name_map_insert(s, &s->template_names, fn->name, fn);
        } else {
            name_map_insert(s, &s->func_names, fn->name, fn);
        }
    }
    for (i = 0; i < s->prog->nimpls; i++) {
        ImplDecl *impl = s->prog->impls[i];
        if (marker_name_is(impl->trait_name, "Send", 4) ||
            marker_name_is(impl->trait_name, "Share", 5)) {
            impl_index_add(s, impl_key(IK_MARKER, 0,
                                       head_of_typeref(s, impl,
                                                       &impl->target), 0),
                           impl);
        }
    }
}

typedef struct EffectCalls {
    uint32_t *callees;
    size_t len;
    size_t cap;
} EffectCalls;

static void effect_call_add(EffectCalls *c, uint32_t callee) {
    if (c->len == c->cap) {
        size_t cap = c->cap == 0 ? 256u : c->cap * 2u;
        uint32_t *grown = (uint32_t *)realloc(c->callees,
                                              cap * sizeof(uint32_t));
        if (grown == NULL) {
            internal_error_fatal("out of memory scanning exception effects");
        }
        c->callees = grown;
        c->cap = cap;
    }
    c->callees[c->len++] = callee;
}

static bool effect_scan_expr(Sema *s, const Expr *e, bool in_cleanup,
                             bool collect, bool *saw_throw);
static bool effect_scan_stmt(Sema *s, const Stmt *st, bool in_cleanup,
                             bool collect, bool *saw_throw);

static bool effect_scan_match_arms(Sema *s, const MatchArm *arms, size_t n,
                                   bool in_cleanup, bool collect,
                                   bool *saw_throw) {
    size_t i;
    for (i = 0; i < n; i++) {
        const MatchArm *arm = &arms[i];
        if (arm->guard != NULL &&
            !effect_scan_expr(s, arm->guard, in_cleanup, collect,
                              saw_throw)) {
            return false;
        }
        if (arm->body != NULL &&
            !effect_scan_stmt(s, arm->body, in_cleanup, collect,
                              saw_throw)) {
            return false;
        }
        if (arm->value != NULL &&
            !effect_scan_expr(s, arm->value, in_cleanup, collect,
                              saw_throw)) {
            return false;
        }
    }
    return true;
}

static bool effect_scan_expr(Sema *s, const Expr *e, bool in_cleanup,
                             bool collect, bool *saw_throw) {
    size_t i;
    if (e == NULL) {
        return true;
    }
    switch (e->kind) {
    case EX_INT:
    case EX_FLOAT:
    case EX_BOOL:
    case EX_STR:
        return true;
    case EX_VAR:
        if (e->is_cb_ref && (size_t)e->cb_ref_target < s->prog->nfuncs) {
            const FunctionDecl *cb = s->prog->funcs[e->cb_ref_target];
            if (cb != NULL && cb->may_throw && !collect) {
                diag_set(s->diag, E0369, e->span.offset,
                         "throwing function cannot be used as an FFI callback");
                return false;
            }
        }
        return true;
    case EX_CALL: {
        bool maybe_throw = false;
        if (e->call_is_indirect && e->call_cb_type == 0) {
            maybe_throw = true;
        }
        if (!e->call_is_builtin &&
            (size_t)e->call_target < s->prog->nfuncs) {
            FunctionDecl *target = s->prog->funcs[e->call_target];
            if (target != NULL && target->may_throw) {
                maybe_throw = true;
            }
            if (s->effect_calls != NULL) {
                effect_call_add(s->effect_calls, e->call_target);
            }
        }
        if (e->call_is_builtin &&
            (e->call_target == (uint32_t)BI_JOIN ||
             e->call_target == (uint32_t)BI_AWAIT)) {
            maybe_throw = true;
        }
        if (maybe_throw) {
            if (!collect) {
                if (in_cleanup) {
                    diag_set(s->diag, E0369,
                             e->u.call.callee.offset,
                             "cannot call a throwing function from a destructor or defer body");
                    return false;
                }
            } else {
                *saw_throw = true;
            }
        }
        for (i = 0; i < e->u.call.nargs; i++) {
            if (!effect_scan_expr(s, e->u.call.args[i], in_cleanup, collect,
                                  saw_throw)) {
                return false;
            }
        }
        return true;
    }
    case EX_UNARY:
        return effect_scan_expr(s, e->u.unary.operand, in_cleanup, collect,
                                saw_throw);
    case EX_CHAIN:
        if (!effect_scan_expr(s, e->u.chain.first, in_cleanup, collect,
                              saw_throw)) {
            return false;
        }
        for (i = 0; i < e->u.chain.count; i++) {
            if (!effect_scan_expr(s, e->u.chain.rest[i], in_cleanup,
                                  collect, saw_throw)) {
                return false;
            }
        }
        return true;
    case EX_GROUP:
        return effect_scan_expr(s, e->u.group.inner, in_cleanup, collect,
                                saw_throw);
    case EX_FIELD:
        return effect_scan_expr(s, e->u.field.base, in_cleanup, collect,
                                saw_throw);
    case EX_BORROW:
        return effect_scan_expr(s, e->u.borrow.operand, in_cleanup, collect,
                                saw_throw);
    case EX_CAST:
        return effect_scan_expr(s, e->u.cast.operand, in_cleanup, collect,
                                saw_throw);
    case EX_STRUCT_LIT:
        for (i = 0; i < e->u.struct_lit.nfields; i++) {
            if (!effect_scan_expr(s, e->u.struct_lit.fields[i].value,
                                  in_cleanup, collect, saw_throw)) {
                return false;
            }
        }
        return true;
    case EX_VARIANT:
        for (i = 0; i < e->u.variant.nargs; i++) {
            if (!effect_scan_expr(s, e->u.variant.args[i], in_cleanup,
                                  collect, saw_throw)) {
                return false;
            }
        }
        return true;
    case EX_SPAWN:
        if (e->u.spawn.is_scoped) {
            if (!collect) {
                if (in_cleanup) {
                    diag_set(s->diag, E0369, e->u.spawn.kw_offset,
                             "cannot spawn scoped threads from a destructor or defer body");
                    return false;
                }
            } else {
                *saw_throw = true;
            }
        }
        for (i = 0; i < e->u.spawn.nargs; i++) {
            if (!effect_scan_expr(s, e->u.spawn.args[i], in_cleanup,
                                  collect, saw_throw)) {
                return false;
            }
        }
        return true;
    case EX_INDEX:
        return effect_scan_expr(s, e->u.index.base, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_expr(s, e->u.index.index, in_cleanup, collect,
                                saw_throw);
    case EX_ARRAY_LIT:
        for (i = 0; i < e->u.array_lit.count; i++) {
            if (!effect_scan_expr(s, e->u.array_lit.items[i], in_cleanup,
                                  collect, saw_throw)) {
                return false;
            }
        }
        return true;
    case EX_TRY:
        return effect_scan_expr(s, e->u.try_expr.operand, in_cleanup,
                                collect, saw_throw);
    case EX_LAMBDA:
        return true;
    case EX_MATCH:
        return effect_scan_expr(s, e->u.match_e.scrutinee, in_cleanup,
                                collect, saw_throw) &&
               effect_scan_match_arms(s, e->u.match_e.arms,
                                      e->u.match_e.narms, in_cleanup,
                                      collect, saw_throw);
    case EX_METHOD_CALL:
        if (!effect_scan_expr(s, e->u.method_call.receiver, in_cleanup,
                              collect, saw_throw)) {
            return false;
        }
        for (i = 0; i < e->u.method_call.nargs; i++) {
            if (!effect_scan_expr(s, e->u.method_call.args[i], in_cleanup,
                                  collect, saw_throw)) {
                return false;
            }
        }
        return true;
    case EX_SLICE:
        return effect_scan_expr(s, e->u.slice.base, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_expr(s, e->u.slice.lo, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_expr(s, e->u.slice.hi, in_cleanup, collect,
                                saw_throw);
    case EX_INTERP:
        for (i = 0; i < e->u.interp.nparts; i++) {
            if (e->u.interp.parts[i].is_expr &&
                !effect_scan_expr(s, e->u.interp.parts[i].expr, in_cleanup,
                                  collect, saw_throw)) {
                return false;
            }
        }
        return true;
    }
    return true;
}

static bool effect_scan_stmt(Sema *s, const Stmt *st, bool in_cleanup,
                             bool collect, bool *saw_throw) {
    size_t i;
    if (st == NULL) {
        return true;
    }
    switch (st->kind) {
    case ST_BLOCK:
        for (i = 0; i < st->u.block.count; i++) {
            if (!effect_scan_stmt(s, st->u.block.items[i], in_cleanup,
                                  collect, saw_throw)) {
                return false;
            }
        }
        return true;
    case ST_LOCAL:
        return effect_scan_expr(s, st->u.local.init, in_cleanup, collect,
                                saw_throw);
    case ST_IF:
        return effect_scan_expr(s, st->u.if_s.cond, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_stmt(s, st->u.if_s.then_stmt, in_cleanup,
                                collect, saw_throw) &&
               effect_scan_stmt(s, st->u.if_s.else_stmt, in_cleanup,
                                collect, saw_throw);
    case ST_WHILE:
        if (!effect_scan_expr(s, st->u.while_s.cond, in_cleanup, collect,
                              saw_throw)) {
            return false;
        }
        for (i = 0; i < st->u.while_s.nclauses; i++) {
            if (!effect_scan_expr(s, st->u.while_s.clauses[i].expr,
                                  in_cleanup, collect, saw_throw)) {
                return false;
            }
        }
        return effect_scan_stmt(s, st->u.while_s.body, in_cleanup, collect,
                                saw_throw);
    case ST_FOR:
        if (!effect_scan_stmt(s, st->u.for_s.init, in_cleanup, collect,
                              saw_throw) ||
            !effect_scan_expr(s, st->u.for_s.cond, in_cleanup, collect,
                              saw_throw)) {
            return false;
        }
        for (i = 0; i < st->u.for_s.nclauses; i++) {
            if (!effect_scan_expr(s, st->u.for_s.clauses[i].expr,
                                  in_cleanup, collect, saw_throw)) {
                return false;
            }
        }
        return effect_scan_stmt(s, st->u.for_s.step, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_stmt(s, st->u.for_s.body, in_cleanup, collect,
                                saw_throw);
    case ST_LOOP:
        return effect_scan_stmt(s, st->u.loop_s.body, in_cleanup, collect,
                                saw_throw);
    case ST_DO_WHILE:
        return effect_scan_stmt(s, st->u.do_s.body, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_expr(s, st->u.do_s.cond, in_cleanup, collect,
                                saw_throw);
    case ST_RETURN:
        return effect_scan_expr(s, st->u.return_s.value, in_cleanup, collect,
                                saw_throw);
    case ST_BREAK:
    case ST_CONTINUE:
    case ST_EMPTY:
    case ST_GOTO:
        return true;
    case ST_LABEL:
        return effect_scan_stmt(s, st->u.label_s.body, in_cleanup, collect,
                                saw_throw);
    case ST_ASSIGN:
        return effect_scan_expr(s, st->u.assign.target, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_expr(s, st->u.assign.value, in_cleanup, collect,
                                saw_throw);
    case ST_EXPR:
        return effect_scan_expr(s, st->u.expr_s.expr, in_cleanup, collect,
                                saw_throw);
    case ST_MATCH:
        return effect_scan_expr(s, st->u.match_s.scrutinee, in_cleanup,
                                collect, saw_throw) &&
               effect_scan_match_arms(s, st->u.match_s.arms,
                                      st->u.match_s.narms, in_cleanup,
                                      collect, saw_throw);
    case ST_UNCHECKED:
        return effect_scan_stmt(s, st->u.unchecked_s.body, in_cleanup,
                                collect, saw_throw);
    case ST_CONST:
        return st->u.const_stmt.decl == NULL ||
               effect_scan_expr(s, st->u.const_stmt.decl->init, in_cleanup,
                                collect, saw_throw);
    case ST_DEFER:
        return effect_scan_stmt(s, st->u.defer_s.body, true, collect,
                                saw_throw);
    case ST_THROW:
        if (collect) {
            *saw_throw = true;
        } else if (in_cleanup) {
            diag_set(s->diag, E0357, st->u.throw_s.kw_offset,
                     "throw cannot transfer control out of a defer body");
            return false;
        }
        return effect_scan_expr(s, st->u.throw_s.value, in_cleanup, collect,
                                saw_throw);
    case ST_TRY:
        if (!collect && in_cleanup) {
            diag_set(s->diag, E0369, st->u.try_s.kw_offset,
                     "try is not allowed in a destructor or defer body");
            return false;
        }
        return effect_scan_stmt(s, st->u.try_s.body, in_cleanup, collect,
                                saw_throw) &&
               effect_scan_stmt(s, st->u.try_s.catch_body, in_cleanup,
                                collect, saw_throw);
    case ST_SCOPE:
        return effect_scan_stmt(s, st->u.scope_s.body, in_cleanup, collect,
                                saw_throw);
    case ST_SELECT:
        for (i = 0; i < st->u.select_s.narms; i++) {
            SelectArm *arm = &st->u.select_s.arms[i];
            if (!effect_scan_expr(s, arm->action, in_cleanup, collect,
                                  saw_throw) ||
                !effect_scan_stmt(s, arm->body, in_cleanup, collect,
                                  saw_throw)) {
                return false;
            }
        }
        return true;
    }
    return true;
}

/* Mark every function that throws or calls one that does. */
static void effect_propagate(Sema *s) {
    size_t n = s->prog->nfuncs;
    EffectCalls calls;
    size_t *first = (size_t *)calloc(n + 2u, sizeof(size_t));
    size_t *start = (size_t *)calloc(n + 1u, sizeof(size_t));
    uint32_t *callers;
    uint32_t *work = (uint32_t *)malloc((n + 1u) * sizeof(uint32_t));
    size_t depth = 0;
    size_t i;
    size_t k;
    memset(&calls, 0, sizeof(calls));
    if (first == NULL || start == NULL || work == NULL) {
        internal_error_fatal("out of memory scanning exception effects");
    }
    s->effect_calls = &calls;
    for (i = 0; i < n; i++) {
        FunctionDecl *fn = s->prog->funcs[i];
        bool saw = false;
        start[i] = calls.len;
        fn->may_throw = false;
        if (fn->is_template || fn->is_extern || fn->body == NULL) {
            continue;
        }
        (void)effect_scan_stmt(s, fn->body, false, true, &saw);
        if (saw) {
            fn->may_throw = true;
            work[depth++] = (uint32_t)i;
        }
    }
    start[n] = calls.len;
    s->effect_calls = NULL;
    /* callers[first[f] .. first[f + 1]] are the functions that call f. */
    for (k = 0; k < calls.len; k++) {
        first[calls.callees[k] + 2u]++;
    }
    for (i = 2; i < n + 2u; i++) {
        first[i] += first[i - 1u];
    }
    callers = (uint32_t *)malloc((calls.len + 1u) * sizeof(uint32_t));
    if (callers == NULL) {
        internal_error_fatal("out of memory scanning exception effects");
    }
    for (i = 0; i < n; i++) {
        for (k = start[i]; k < start[i + 1u]; k++) {
            callers[first[calls.callees[k] + 1u]++] = (uint32_t)i;
        }
    }
    while (depth > 0) {
        uint32_t f = work[--depth];
        for (k = first[f]; k < first[f + 1u]; k++) {
            FunctionDecl *caller = s->prog->funcs[callers[k]];
            if (!caller->may_throw) {
                caller->may_throw = true;
                work[depth++] = callers[k];
            }
        }
    }
    free(calls.callees);
    free(first);
    free(start);
    free(callers);
    free(work);
}

/* Which throwing destructor to report: the first one a repeated scan of all
 * functions in order finds. */
static bool effect_report_drop(Sema *s) {
    bool changed = true;
    size_t i;
    for (i = 0; i < s->prog->nfuncs; i++) {
        s->prog->funcs[i]->may_throw = false;
    }
    while (changed) {
        changed = false;
        for (i = 0; i < s->prog->nfuncs; i++) {
            FunctionDecl *fn = s->prog->funcs[i];
            bool saw = false;
            if (fn->is_template || fn->is_extern || fn->body == NULL ||
                fn->may_throw) {
                continue;
            }
            (void)effect_scan_stmt(s, fn->body, false, true, &saw);
            if (saw && fn->is_drop) {
                diag_set(s->diag, E0369, fn->name_offset,
                         "destructor body may throw");
                return false;
            }
            if (saw) {
                fn->may_throw = true;
                changed = true;
            }
        }
    }
    return true;
}

static bool exception_effect_pass(Sema *s) {
    size_t i;
    effect_propagate(s);
    for (i = 0; i < s->prog->nfuncs; i++) {
        if (s->prog->funcs[i]->is_drop && s->prog->funcs[i]->may_throw) {
            return effect_report_drop(s);
        }
    }
    for (i = 0; i < s->prog->nfuncs; i++) {
        FunctionDecl *fn = s->prog->funcs[i];
        bool saw = false;
        if (fn->is_template || fn->is_extern || fn->body == NULL) {
            continue;
        }
        if (fn->is_export && fn->may_throw) {
            diag_set(s->diag, E0369, fn->name_offset,
                     "exported FFI function may throw");
            return false;
        }
        if (!effect_scan_stmt(s, fn->body, fn->is_drop, false, &saw)) {
            return false;
        }
    }
    return true;
}

static bool sema_check_program(Program *prog, const SourceFile *src,
                               Arena *arena, Diag *diag, bool require_main,
                               SemaScratch *scratch) {
    Sema s;
    size_t drop_structs = 0;
    size_t drop_enums = 0;
    memset(&s, 0, sizeof(s));
    s.prog = prog;
    s.src = src;
    s.arena = arena;
    s.diag = diag;
    s.scratch = scratch;
    s.allow_global_borrow_init = UINT32_MAX;
    (void)program_scan_spawn(&s, &s.has_spawn);
    prog->has_spawn = s.has_spawn;
    sema_build_index(&s);
    drop_attach_pass(&s);
    if (!trait_impl_structural_pass(&s)) {
        return false;
    }
    if (!check_type_decls(&s)) {
        return false;
    }
    if (!impl_finalize_pass(&s)) {
        return false;
    }
    if (!signature_pass(&s)) {
        return false;
    }
    if (!prototype_match_pass(&s)) {
        return false;
    }
    if (!const_pass(&s)) {
        return false;
    }
    if (!global_type_pass(&s)) {
        return false;
    }
    if (!global_ref_setup(&s)) {
        return false;
    }
    if (!global_init_pass(&s)) {
        return false;
    }
    if (!drop_restrictions_check(&s, &drop_structs, &drop_enums)) {
        return false;
    }
    if (!main_check(&s, require_main)) {
        return false;
    }
    if (!body_pass(&s)) {
        return false;
    }
    if (!drop_restrictions_check(&s, &drop_structs, &drop_enums)) {
        return false;
    }
    if (!global_dependency_pass(&s)) {
        return false;
    }
    sema_append_hidden_functions(&s);
    sema_append_drop_glue(&s);
    return exception_effect_pass(&s);
}

static bool sema_check_impl(Program *prog, const SourceFile *src, Arena *arena,
                            Diag *diag, bool require_main) {
    SemaScratch scratch;
    bool ok;
    memset(&scratch, 0, sizeof(scratch));
    ok = sema_check_program(prog, src, arena, diag, require_main, &scratch);
    scratch_free(&scratch);
    return ok;
}

bool sema_check(Program *prog, const SourceFile *src, Arena *arena, Diag *diag) {
    return sema_check_impl(prog, src, arena, diag, true);
}

bool sema_check_library(Program *prog, const SourceFile *src, Arena *arena,
                        Diag *diag) {
    return sema_check_impl(prog, src, arena, diag, false);
}
