#ifndef AEGIR_AST_AST_H
#define AEGIR_AST_AST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "common/source.h"

typedef enum Type {
    TY_UNKNOWN = 0,
    TY_VOID,
    TY_BOOL,
    TY_I32,
    TY_I64,
    TY_U32,
    TY_U64,
    TY_STR
} Type;

static inline bool type_is_integer(Type t) {
    return t == TY_I32 || t == TY_I64 || t == TY_U32 || t == TY_U64;
}

typedef struct TypeRef {
    Type type;
    Span span; /* token span of the type spelling */
} TypeRef;

typedef struct Ident {
    const char *data; /* points into source bytes */
    size_t len;
    size_t offset; /* token start offset */
} Ident;

typedef enum UnaryOp {
    UNARY_NEG = 0,
    UNARY_NOT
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
    BIN_MOD
} BinOp;

typedef struct Expr Expr;

typedef struct ChainOp {
    BinOp op;
    size_t offset; /* operator token start */
} ChainOp;

typedef enum ExprKind {
    EX_INT = 0,
    EX_BOOL,
    EX_STR,
    EX_VAR,
    EX_CALL,
    EX_UNARY,
    EX_CHAIN,
    EX_GROUP
} ExprKind;

struct Expr {
    ExprKind kind;
    Span span;

    /* Sema annotations. */
    Type resolved_type;
    bool has_int_const;
    bool int_const_neg;
    uint64_t int_const_mag;
    uint32_t local_slot;
    bool call_is_builtin;
    uint32_t call_target;

    union {
        struct {
            uint64_t value; /* magnitude 0..2^64-1 */
        } int_lit;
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
    } u;
};

typedef struct Stmt Stmt;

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
    ST_EMPTY
} StmtKind;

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
        } local;
        struct {
            Expr *cond;
            Stmt *then_stmt;
            Stmt *else_stmt;
        } if_s;
        struct {
            Expr *cond;
            Stmt *body;
        } while_s;
        struct {
            Expr *value; /* may be NULL */
            size_t kw_offset;
        } return_s;
        struct {
            size_t kw_offset;
        } jump;
        struct {
            Ident target;
            Expr *value;
            uint32_t slot;
        } assign;
        struct {
            Expr *expr;
        } expr_s;
    } u;
};

typedef struct Param {
    TypeRef type;
    Ident name;
} Param;

typedef struct FunctionDecl {
    TypeRef ret_type;
    Ident name;
    Param *params;
    size_t nparams;
    Stmt *body; /* always a ST_BLOCK */

    /* Sema annotations. */
    uint32_t index;
    uint32_t local_count;
    Type *local_types; /* length == local_count, indexed by slot */
} FunctionDecl;

typedef struct Program {
    FunctionDecl **funcs;
    size_t nfuncs;
    size_t funcs_cap;
    uint32_t main_index;
} Program;

#endif
