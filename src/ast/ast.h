#ifndef AEGIR_AST_AST_H
#define AEGIR_AST_AST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/format.h"
#include "common/arena.h"
#include "common/source.h"

#define AEGIR_MAX_AGG_FIELDS 16u
#define AEGIR_MAX_AGG_VARIANTS 64u
#define AEGIR_MAX_PARAMS 255u

typedef enum TypeKind {
    TY_VOID = 0,
    TY_BOOL,
    TY_I32,
    TY_I64,
    TY_U32,
    TY_U64,
    TY_F32,
    TY_F64,
    TY_STR,
    TY_CHAN,
    TY_MUTEX,
    TY_ATOMIC,
    TY_THREAD,
    TY_BUF,
    TY_STRUCT,
    TY_ENUM,
    TY_ARRAY,
    TY_REF_SHARED,
    TY_REF_MUT,
    TY_SLICE_SHARED,
    TY_SLICE_MUT,
    TY_PTR,
    TY_PTR_MUT,
    TY_CTOR,
    TY_FN_PTR,
    TY_FN
} TypeKind;

typedef uint32_t TypeId;

#define TID_VOID ((TypeId)TY_VOID)
#define TID_BOOL ((TypeId)TY_BOOL)
#define TID_I32 ((TypeId)TY_I32)
#define TID_I64 ((TypeId)TY_I64)
#define TID_U32 ((TypeId)TY_U32)
#define TID_U64 ((TypeId)TY_U64)
#define TID_F32 ((TypeId)TY_F32)
#define TID_F64 ((TypeId)TY_F64)
#define TID_STR ((TypeId)TY_STR)
#define TID_CHAN ((TypeId)TY_CHAN)
#define TID_MUTEX ((TypeId)TY_MUTEX)
#define TID_ATOMIC ((TypeId)TY_ATOMIC)
#define TID_THREAD ((TypeId)TY_THREAD)
#define TID_BUF ((TypeId)TY_BUF)
#define TID_INVALID UINT32_MAX

#define AEGIR_BUILTIN_TYPE_COUNT 14u
#define AEGIR_MAX_GENERIC_PARAMS 8u
#define AEGIR_MAX_ARRAY_LEN 65536u

static inline bool typekind_is_integer(TypeKind k) {
    return k == TY_I32 || k == TY_I64 || k == TY_U32 || k == TY_U64;
}

/* A mutable reference or slice may be reborrowed as the shared kind. */
static inline bool typekind_is_shared_reborrow(TypeKind from, TypeKind to) {
    return (from == TY_REF_MUT && to == TY_REF_SHARED) ||
           (from == TY_SLICE_MUT && to == TY_SLICE_SHARED);
}

static inline bool typekind_is_float(TypeKind k) {
    return k == TY_F32 || k == TY_F64;
}

static inline bool typekind_is_copy_scalar(TypeKind k) {
    return k == TY_BOOL || typekind_is_integer(k) || typekind_is_float(k) ||
           k == TY_STR;
}

static inline bool typekind_is_copy_value(TypeKind k) {
    return typekind_is_copy_scalar(k) || k == TY_CHAN || k == TY_MUTEX ||
           k == TY_ATOMIC || k == TY_BUF;
}

static inline bool typekind_is_slice(TypeKind k) {
    return k == TY_SLICE_SHARED || k == TY_SLICE_MUT;
}

static inline bool typekind_is_ptr(TypeKind k) {
    return k == TY_PTR || k == TY_PTR_MUT;
}

static inline bool typekind_is_ref_like(TypeKind k) {
    return k == TY_REF_SHARED || k == TY_REF_MUT || typekind_is_slice(k);
}

static inline bool typekind_is_fn_ptr(TypeKind k) {
    return k == TY_FN_PTR;
}

typedef struct Ident {
    const char *data; /* points into source bytes */
    size_t len;
    size_t offset; /* token start offset */
} Ident;

typedef struct ConstDecl ConstDecl;
typedef struct GlobalDecl GlobalDecl;
typedef struct ImplDecl ImplDecl;
typedef struct TraitDecl TraitDecl;
typedef struct TypeRef TypeRef;

typedef struct TraitBoundRef {
    Ident name;
    size_t offset;
    TypeRef *type_args;
    size_t ntype_args;
} TraitBoundRef;

typedef struct GenericParamDecl {
    Ident name;
    TraitBoundRef *bounds;
    size_t nbounds;
    uint8_t kind_arity; /* 0 = value kind *, n >= 1 = constructor arity */
} GenericParamDecl;

struct TypeRef {
    bool is_ref;
    bool ref_mut;
    bool is_slice;
    bool is_ptr;
    bool ptr_mut;
    bool is_named;
    bool is_array;
    bool is_fn;
    uint32_t array_len;
    TypeKind builtin;
    Ident name;
    Span span;      /* start token of the type spelling */
    Span base_span; /* token of the base type name/keyword */
    TypeRef *type_args; /* generic arguments in [] (values) */
    size_t ntype_args;
    TypeRef *fn_params; /* static function parameter types */
    size_t nfn_params;
    TypeRef *fn_ret;     /* static function return type */
    bool is_projection;  /* base::projection associated type */
    Ident projection;
    size_t projection_offset;
    TypeId resolved;
};

typedef enum UnaryOp {
    UNARY_NEG = 0,
    UNARY_NOT,
    UNARY_DEREF,
    UNARY_BITNOT
} UnaryOp;

typedef enum BinOp {
    BIN_OR = 0,
    BIN_AND,
    BIN_EQ,
    BIN_NE,
    BIN_LT,
    BIN_LE,
    BIN_GT,
    BIN_GE,
    BIN_ADD,
    BIN_SUB,
    BIN_MUL,
    BIN_DIV,
    BIN_MOD,
    BIN_BITAND,
    BIN_BITOR,
    BIN_BITXOR,
    BIN_SHL,
    BIN_SHR
} BinOp;

typedef struct Expr Expr;
typedef struct Stmt Stmt;
typedef struct MatchArm MatchArm;
typedef struct Param Param;

typedef struct InterpPart {
    bool is_expr;
    const uint8_t *data; /* literal chunk bytes when !is_expr */
    size_t len;
    Expr *expr;          /* interpolation expression when is_expr */
    FormatSpec fmt;      /* optional format specifier when is_expr */
} InterpPart;

typedef enum ConstKind {
    CONST_INT = 0,
    CONST_BOOL,
    CONST_STR
} ConstKind;

typedef struct ChainOp {
    BinOp op;
    size_t offset; /* operator token start */
} ChainOp;

typedef struct FieldInit {
    Ident name;
    Expr *value;
    uint32_t field_index; /* sema annotation */
    uint32_t temp_slot;   /* sema annotation */
} FieldInit;

typedef enum ExprKind {
    EX_INT = 0,
    EX_FLOAT,
    EX_BOOL,
    EX_STR,
    EX_VAR,
    EX_CALL,
    EX_UNARY,
    EX_CHAIN,
    EX_GROUP,
    EX_FIELD,
    EX_BORROW,
    EX_CAST,
    EX_STRUCT_LIT,
    EX_VARIANT,
    EX_SPAWN,
    EX_INDEX,
    EX_ARRAY_LIT,
    EX_TRY,
    EX_MATCH,
    EX_METHOD_CALL,
    EX_INTERP,
    EX_SLICE,
    EX_LAMBDA
} ExprKind;

/* Nodes are allocated by ast_expr_new() with only the union member of their
 * kind; never copy an Expr or Stmt by value or change its kind to one with a
 * larger member. */
struct Expr {
    ExprKind kind;
    Span span;

    /* Sema annotations, ordered by size to keep nodes compact. */
    uint64_t int_const_mag;
    uint64_t float_const_bits;
    ConstDecl *const_ref;
    const uint8_t *const_str_data;
    size_t const_str_len;
    TypeId resolved_type;
    uint32_t local_slot;
    uint32_t call_target;
    uint32_t field_index;
    uint32_t cast_target;
    uint32_t shared_view; /* call argument: `&mut` view passed as this `&` type */
    uint32_t variant_index;
    uint32_t array_type;
    uint32_t call_type_id;
    uint32_t call_aux_type_id;
    uint32_t call_indirect_slot;
    uint32_t call_indirect_global_index;
    uint32_t try_temp_slot;
    uint32_t try_enum_type;
    uint32_t try_ret_type;
    uint32_t try_ok_variant;
    uint32_t try_err_variant;
    uint32_t try_conv_fn;
    uint32_t fn_ref_target;
    uint32_t cb_ref_target;
    uint32_t call_cb_type;
    uint32_t call_cb_slot;
    uint32_t global_index;
    ConstKind const_kind;
    bool has_int_const;
    bool int_const_neg;
    bool has_float_const;
    bool call_is_builtin;
    bool index_is_str;
    bool index_is_slice;
    bool slice_from_array;
    bool cast_is_null;
    bool call_is_indirect;
    bool call_indirect_global;
    bool try_is_option;
    bool try_ret_err_has_payload;
    bool moved_out;
    bool moved_box;
    bool is_const;
    bool is_global;
    bool is_fn_ref;
    bool is_cb_ref;
    bool const_bool;

    union {
        struct {
            uint64_t value; /* magnitude 0..2^64-1 */
        } int_lit;
        struct {
            const uint8_t *text; /* normalized decimal literal, no underscores */
            size_t len;
        } float_lit;
        struct {
            bool value;
        } bool_lit;
        struct {
            const uint8_t *data;
            size_t len;
        } str_lit;
        struct {
            Ident name;
        } var;
        struct {
            Ident callee;
            Expr **args;
            size_t nargs;
            TypeRef *type_args;
            size_t ntype_args;
        } call;
        struct {
            UnaryOp op;
            size_t op_offset;
            Expr *operand;
        } unary;
        struct {
            Expr *first;
            Expr **rest;    /* operands after first; length == count */
            ChainOp *ops;   /* length == count */
            size_t count;   /* number of binary operators */
        } chain;
        struct {
            Expr *inner;
        } group;
        struct {
            Expr *base;
            Ident field;
            size_t dot_offset;
        } field;
        struct {
            bool is_mut;
            size_t amp_offset;
            Expr *operand;
        } borrow;
        struct {
            Expr *operand;
            TypeRef type;
            size_t as_offset;
        } cast;
        struct {
            Ident type_name;
            size_t name_offset;
            FieldInit *fields;
            size_t nfields;
            TypeRef *type_args;
            size_t ntype_args;
            uint32_t struct_type;
        } struct_lit;
        struct {
            Ident type_name;
            size_t name_offset;
            Ident variant;
            size_t variant_offset;
            Expr **args;
            size_t nargs;
            TypeRef *type_args;
            size_t ntype_args;
            uint32_t variant_index;
        } variant;
        struct {
            Ident callee;
            Expr **args;
            size_t nargs;
            size_t kw_offset;
            bool is_async;
            bool is_scoped;
        } spawn;
        struct {
            Expr *base;
            Expr *index;
            size_t bracket_offset;
        } index;
        struct {
            Expr *base;
            Expr *lo;
            Expr *hi;
            size_t bracket_offset;
            size_t dotdot_offset;
        } slice;
        struct {
            Expr **items;
            size_t count;
            size_t lbracket_offset;
        } array_lit;
        struct {
            Expr *operand;
            size_t q_offset;
        } try_expr;
        struct {
            Expr *scrutinee;
            MatchArm *arms;
            size_t narms;
            size_t kw_offset;
            size_t rbrace_offset;
            uint32_t scrutinee_slot;
            uint32_t scrutinee_flag_slot; /* drop flag when the match owns it */
            bool scrutinee_is_temp;
        } match_e;
        struct {
            Expr *receiver;
            Ident method;
            size_t method_offset;
            size_t dot_offset;
            Expr **args;
            size_t nargs;
            TypeRef *type_args;
            size_t ntype_args;
            uint32_t method_index; /* sema: impl method ordinal */
        } method_call;
        struct {
            InterpPart *parts;
            size_t nparts;
            size_t quote_offset; /* opening quote byte (span.offset is '$') */
        } interp;
        struct {
            Param *params;
            size_t nparams;
            TypeRef ret_type;
            Stmt *body;
            size_t kw_offset;
            uint32_t lambda_fn_index;
            uint32_t fn_type_id;
            Ident *cap_names;
            uint32_t *cap_slots;
            TypeId *cap_types;
            size_t ncap;
        } lambda;
    } u;
};

typedef enum ContractKind {
    CONTRACT_REQUIRES = 0,
    CONTRACT_ENSURES = 1,
    CONTRACT_INVARIANT = 2,
    CONTRACT_DECREASES = 3
} ContractKind;

typedef struct ContractClause {
    ContractKind kind;
    Expr *expr;
    Span span;
    size_t kw_offset;
    size_t expr_offset;
    uint32_t slot;      /* sema: hidden previous-value slot for decreases */
    uint32_t temp_slot; /* sema: hidden temporary slot for decreases */
    uint32_t index;     /* kind-local source ordinal */
} ContractClause;

typedef enum StmtKind {
    ST_BLOCK = 0,
    ST_LOCAL,
    ST_IF,
    ST_WHILE,
    ST_RETURN,
    ST_BREAK,
    ST_CONTINUE,
    ST_ASSIGN,
    ST_EXPR,
    ST_EMPTY,
    ST_MATCH,
    ST_FOR,
    ST_UNCHECKED,
    ST_CONST,
    ST_LOOP,
    ST_DO_WHILE,
    ST_DEFER,
    ST_LABEL,
    ST_GOTO,
    ST_THROW,
    ST_TRY,
    ST_SCOPE,
    ST_SELECT
} StmtKind;

typedef enum PatternKind {
    PAT_ENUM = 0,
    PAT_WILDCARD,
    PAT_BOOL,
    PAT_INT
} PatternKind;

typedef struct MatchArm {
    PatternKind pat_kind;
    Span pattern_span;
    Ident enum_name;
    Span enum_span;
    Ident variant;
    TypeRef *type_args;
    size_t ntype_args;
    Span variant_span;
    Ident *binds;
    size_t nbinds;
    size_t rparen_offset;
    bool bool_value;
    bool int_neg;
    uint64_t int_mag;
    Expr *guard;
    size_t guard_if_offset;
    Stmt *body;
    Expr *value;
    /* Sema annotations. */
    uint32_t variant_index;
    uint32_t *bind_slots;
    uint32_t *bind_flag_slots; /* drop flags of owned payload bindings */
} MatchArm;

typedef enum SelectArmKind {
    SELECT_RECV = 0,
    SELECT_SEND,
    SELECT_CLOSED,
    SELECT_DEFAULT
} SelectArmKind;

typedef struct SelectArm {
    SelectArmKind kind;
    Span span;
    Expr *action; /* chan_recv(c,&mut v), chan_send(c,v), chan_closed(c), default */
    Stmt *body;
    /* Sema annotations. */
    TypeId chan_type;
    TypeId payload_type;
} SelectArm;

struct Stmt {
    StmtKind kind;
    Span span;

    union {
        struct {
            Stmt **items;
            size_t count;
            size_t rbrace_offset;
        } block;
        struct {
            TypeRef type;
            Ident name;
            Expr *init;
            uint32_t slot;
            uint32_t drop_flag_slot;
        } local;
        struct {
            Expr *cond;
            Stmt *then_stmt;
            Stmt *else_stmt;
        } if_s;
        struct {
            Expr *cond;
            Stmt *body;
            ContractClause *clauses;
            size_t nclauses;
            Ident label;
            bool has_label;
            uint32_t loop_id;
            uint32_t label_id;
            bool has_backward_goto;
        } while_s;
        struct {
            Expr *value; /* may be NULL */
            size_t kw_offset;
        } return_s;
        struct {
            size_t kw_offset;
            bool has_label;
            Ident label;
            uint32_t target_loop_id;
        } jump;
        struct {
            Expr *target;
            Expr *value;
            BinOp op;
            size_t op_offset;
            bool is_compound;
            uint32_t temp_slot;
            uint32_t temp_slot2;
            uint32_t temp_slot3;
            uint32_t base_temp_slot;
        } assign;
        struct {
            Expr *expr;
        } expr_s;
        struct {
            Expr *scrutinee;
            MatchArm *arms;
            size_t narms;
            size_t kw_offset;
            size_t rbrace_offset;
            uint32_t scrutinee_slot;
            uint32_t scrutinee_flag_slot; /* drop flag when the match owns it */
            bool scrutinee_is_temp;
        } match_s;
        struct {
            Stmt *init;
            Expr *cond;
            Stmt *step;
            Stmt *body;
            ContractClause *clauses;
            size_t nclauses;
            size_t kw_offset;
            Ident label;
            bool has_label;
            uint32_t loop_id;
            uint32_t label_id;
            bool has_backward_goto;
        } for_s;
        struct {
            const uint8_t *proof;
            size_t proof_len;
            size_t kw_offset;
            size_t proof_offset;
            Stmt *body;
        } unchecked_s;
        struct {
            ConstDecl *decl;
        } const_stmt;
        struct {
            Stmt *body;
            Ident label;
            bool has_label;
            uint32_t loop_id;
            uint32_t label_id;
            bool has_backward_goto;
        } loop_s;
        struct {
            Stmt *body;
            Expr *cond;
            Ident label;
            bool has_label;
            uint32_t loop_id;
            uint32_t label_id;
            bool has_backward_goto;
        } do_s;
        struct {
            Stmt *body;
        } defer_s;
        struct {
            Ident label;
            Stmt *body;
            uint32_t label_id;
            bool has_backward_goto;
        } label_s;
        struct {
            Ident label;
            size_t kw_offset;
            uint32_t label_id;
        } goto_s;
        struct {
            Expr *value;
            size_t kw_offset;
        } throw_s;
        struct {
            Stmt *body;
            Ident catch_name;
            Stmt *catch_body;
            size_t kw_offset;
            size_t catch_name_offset;
            uint32_t catch_slot;
        } try_s;
        struct {
            Stmt *body;
        } scope_s;
        struct {
            SelectArm *arms;
            size_t narms;
            size_t kw_offset;
            size_t rbrace_offset;
            uint32_t index_slot;
        } select_s;
    } u;
};

struct Param {
    TypeRef type;
    Ident name;
    bool is_fn_param;
    struct FunctionDecl *fn_target;
};

typedef struct FieldDecl {
    TypeRef type;
    Ident name;
    bool is_pub; /* readable outside the module of a sealed struct */
} FieldDecl;

typedef struct VariantDecl {
    Ident name;
    TypeRef *payload;
    size_t npayload;
} VariantDecl;

typedef struct StructDecl StructDecl;
typedef struct EnumDecl EnumDecl;
struct FunctionDecl;

struct StructDecl {
    Ident name;
    size_t name_offset;
    FieldDecl *fields;
    size_t nfields;
    TypeId type_id;
    GenericParamDecl *type_params;
    size_t ntype_params;
    TypeId *type_arg_ids;
    size_t ntype_args;
    StructDecl *origin; /* template declaration for instances */
    struct FunctionDecl *drop_fn;
    bool repr_c;         /* @repr(c) explicit C layout attribute */
    bool is_pub;         /* exported from its defining module */
    bool is_sealed;      /* some field is `pub`: opaque to other modules */
};

struct EnumDecl {
    Ident name;
    size_t name_offset;
    VariantDecl *variants;
    size_t nvariants;
    TypeId type_id;
    GenericParamDecl *type_params;
    size_t ntype_params;
    TypeId *type_arg_ids;
    size_t ntype_args;
    EnumDecl *origin;
    bool is_pub;
};

typedef struct TypeDef {
    TypeKind kind;
    TypeId base; /* for reference types, array element, or fn return type */
    uint32_t array_len;
    StructDecl *st;
    EnumDecl *en;
    uint8_t ctor_arity;  /* TY_CTOR constructor arity */
    uint32_t ctor_hash;  /* stable template name hash for TY_CTOR keys */
    Ident ctor_name;
    TypeId fn_ret;
    TypeId *fn_params; /* TY_FN / TY_FN_PTR parameter types */
    uint32_t nfn_params;
    struct FunctionDecl *drop_glue; /* hidden destructor for aggregates that
                                     * contain drop-managed values but declare
                                     * no `drop` themselves */
    struct FunctionDecl *retain_glue; /* hidden retain helper for Copy
                                       * aggregates containing `str` */
} TypeDef;

typedef struct FunctionDecl {
    TypeRef ret_type;
    Ident name;
    Ident orig_name; /* source name preserved across impl method renaming */
    Param *params;
    size_t nparams;
    Stmt *body; /* ST_BLOCK for defined functions; NULL for extern declarations */
    size_t name_offset;
    bool is_extern;
    const uint8_t *abi_data;
    size_t abi_len;
    size_t abi_offset;

    ContractClause *clauses;
    size_t nclauses;

    GenericParamDecl *type_params;
    size_t ntype_params;

    /* Sema annotations. */
    uint32_t index;
    TypeId ret_type_id;
    uint32_t local_count;
    TypeId *local_types; /* length == local_count, indexed by slot */
    uint32_t result_slot; /* hidden slot for ensures `result` or UINT32_MAX */
    uint32_t *old_slots;  /* nparams hidden old() slots or NULL */
    bool uses_result;
    TypeId *type_arg_ids;    /* concrete type args for generic instances */
    size_t ntype_args;
    struct FunctionDecl *origin; /* template function for generic instances */
    bool is_template;        /* true for generic source templates */
    bool emitted;            /* sema has typechecked this function */
    bool is_drop;            /* drop Type { ... } destructor */
    bool is_export;          /* extern "C" definition exported to C */
    bool is_prototype;       /* non-extern bodyless prototype declaration */
    bool is_impl_method;     /* impl method template/instance (internal name) */
    ImplDecl *impl_decl;     /* owning impl for method templates/instances */
    struct FunctionDecl *trait_method; /* matched trait signature for impl methods */
    bool is_init;            /* hidden runtime-global initializer */
    bool is_fini;            /* hidden runtime-global cleanup */
    bool is_drop_glue;       /* hidden compositional destructor */
    bool is_retain_glue;     /* hidden compositional str retain helper */
    Ident drop_type_name;
    size_t drop_type_offset;
    bool is_pub;            /* exported from its defining module */
    uint32_t *param_drop_flags; /* hidden drop flag slots per param */
    bool may_throw;             /* may propagate a catchable exception */
} FunctionDecl;

typedef struct AssocTypeDecl {
    Ident name;
    size_t name_offset;
} AssocTypeDecl;

typedef struct AssocTypeBinding {
    Ident name;
    size_t name_offset;
    TypeRef type;
} AssocTypeBinding;

struct TraitDecl {
    Ident name;
    size_t name_offset;
    size_t kw_offset;
    Span span;
    GenericParamDecl *type_params;
    size_t ntype_params;
    TraitBoundRef *supertraits;
    size_t nsupertraits;
    AssocTypeDecl *assoc_types;
    size_t nassoc_types;
    FunctionDecl **methods;
    size_t nmethods;
    uint32_t index;
    bool is_pub;
};

struct ImplDecl {
    Ident trait_name;
    size_t trait_offset;
    size_t bang_offset;
    bool is_negative;
    size_t kw_offset;
    size_t kw_len;
    Span span;
    TypeRef *trait_args;
    size_t ntrait_args;
    GenericParamDecl *type_params;
    size_t ntype_params;
    TypeRef target;
    AssocTypeBinding *assoc_bindings;
    size_t nassoc_bindings;
    FunctionDecl **methods;
    size_t nmethods;
    uint32_t index;
    bool is_inherent;
    /* Sema annotations. */
    TraitDecl *trait;
    TypeId self_type_id;
    bool target_resolved;
    bool is_pub;
};

typedef struct ImportDecl {
    Ident parts[AEGIR_MAX_GENERIC_PARAMS];
    size_t nparts;
    size_t kw_offset;
    size_t end_offset;
} ImportDecl;

struct ConstDecl {
    Ident name;
    size_t name_offset;
    size_t kw_offset;
    Span span;
    bool is_pub;
    TypeRef type;
    Expr *init;
    uint32_t index;
    /* Sema annotations. */
    TypeId type_id;
    ConstKind value_kind;
    bool int_neg;
    uint64_t int_mag;
    bool bool_value;
    const uint8_t *str_data;
    size_t str_len;
    uint8_t eval_state; /* 0 unvisited, 1 visiting, 2 evaluated */
};

struct GlobalDecl {
    Ident name;
    size_t name_offset;
    size_t kw_offset;
    Span span;
    bool is_pub;
    TypeRef type;
    Expr *init;
    uint32_t index;
    /* Sema annotations. */
    TypeId type_id;
    ConstKind value_kind;      /* static bool/integer initializer */
    bool bool_value;
    bool int_neg;
    uint64_t int_mag;
    bool is_runtime_init;      /* initializer runs before main */
    bool needs_fini;           /* destructor runs after main returns */
    bool has_ref_target;       /* static reference global aliases another global */
    uint32_t ref_target_index;
    bool ref_is_mut;
    bool thread_local;         /* @thread_local per-thread scalar storage */
    bool ref_borrowed;         /* target of a reference global */
    bool ref_borrowed_mut;     /* target of a &mut reference global */
};

typedef enum TopItemKind {
    TOP_FUNCTION = 0,
    TOP_STRUCT,
    TOP_ENUM,
    TOP_CONST,
    TOP_GLOBAL,
    TOP_PROTOTYPE
} TopItemKind;

typedef struct TopItem {
    TopItemKind kind;
    void *ptr;
} TopItem;

typedef struct Program {
    FunctionDecl **funcs;
    size_t nfuncs;
    size_t funcs_cap;
    StructDecl **structs;
    size_t nstructs;
    size_t structs_cap;
    EnumDecl **enums;
    size_t nenums;
    size_t enums_cap;
    ConstDecl **consts;
    size_t nconsts;
    size_t consts_cap;
    GlobalDecl **globals;
    size_t nglobals;
    size_t globals_cap;
    FunctionDecl **protos;
    size_t nprotos;
    size_t protos_cap;
    TraitDecl **traits;
    size_t ntraits;
    size_t traits_cap;
    ImplDecl **impls;
    size_t nimpls;
    size_t impls_cap;
    TopItem *items;
    size_t nitems;
    size_t items_cap;
    TypeDef *types;
    size_t ntypes;
    size_t types_cap;
    uint32_t main_index;
    ImportDecl *imports;
    size_t nimports;
    size_t imports_cap;
    const struct SourceMap *srcmap;
    const SourceFile *entry_src;
    uint32_t *init_order;    /* runtime global indices in init order */
    size_t ninit_order;
    FunctionDecl *init_fn;   /* hidden initializer (NULL if none) */
    FunctionDecl *fini_fn;   /* hidden cleanup (NULL if none) */
    bool has_spawn;          /* program contains any spawn expression */
} Program;

/* Zeroed nodes of the given kind. */
Expr *ast_expr_new(Arena *arena, ExprKind kind);
Stmt *ast_stmt_new(Arena *arena, StmtKind kind);

#endif
