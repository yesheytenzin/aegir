#include "codegen/emit_native.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "codegen/native_arm64.h"
#include "codegen/nir_emit.h"
#include "ir/layout.h"
#include "runtime/rt.h"
#include "sema/sema.h"

/* Direct machine-code backend: module setup, the choice of what to emit, and
 * the public entry points. Functions go through NIR, see nir.h. */

typedef struct NativeCtx {
    NirModule m;
    NirFn f;
    NirEmit e;
    uint32_t main_sym;
    uint32_t *str_syms;
    uint32_t *global_syms;
    /* By function index. */
    uint32_t *func_labels;
    uint32_t *func_syms;
    uint32_t *funcname_syms;
    uint32_t *tramp_labels;
    uint32_t *closure_labels;
    uint32_t *closure_ncap;
    uint32_t *closure_ftype;
    bool *c_abi;
    bool *live;
    uint32_t *work;
    uint32_t rt_syms[NRT_COUNT];
} NativeCtx;

static void ctx_free(NativeCtx *n) {
    nir_emit_free(&n->e);
    nir_fn_free(&n->f);
    free(n->m.types);
    free(n->str_syms);
    free(n->global_syms);
    free(n->func_labels);
    free(n->func_syms);
    free(n->funcname_syms);
    free(n->tramp_labels);
    free(n->closure_labels);
    free(n->closure_ncap);
    free(n->closure_ftype);
    free(n->c_abi);
    free(n->live);
    free(n->work);
}

/* n elements with every byte set to fill. */
static void *table(uint32_t n, size_t size, int fill) {
    size_t bytes = ((size_t)n + 1u) * size;
    void *p = malloc(bytes);
    if (p != NULL) {
        memset(p, fill, bytes);
    }
    return p;
}

static bool ctx_init(NativeCtx *n, const BcModule *mod) {
    uint32_t nf = mod->nfuncs;
    memset(n->rt_syms, 0xFF, sizeof(n->rt_syms));
    n->str_syms = (uint32_t *)table(mod->nstrings, sizeof(uint32_t), 0xFF);
    n->global_syms = (uint32_t *)table(mod->nglobals, sizeof(uint32_t), 0xFF);
    n->func_labels = (uint32_t *)table(nf, sizeof(uint32_t), 0xFF);
    n->func_syms = (uint32_t *)table(nf, sizeof(uint32_t), 0xFF);
    n->funcname_syms = (uint32_t *)table(nf, sizeof(uint32_t), 0xFF);
    n->tramp_labels = (uint32_t *)table(nf, sizeof(uint32_t), 0xFF);
    n->closure_labels = (uint32_t *)table(nf, sizeof(uint32_t), 0xFF);
    n->closure_ncap = (uint32_t *)table(nf, sizeof(uint32_t), 0);
    n->closure_ftype = (uint32_t *)table(nf, sizeof(uint32_t), 0);
    n->c_abi = (bool *)table(nf, sizeof(bool), 0);
    n->live = (bool *)table(nf, sizeof(bool), 0);
    n->work = (uint32_t *)table(nf, sizeof(uint32_t), 0);
    n->m.types = nir_types_new(mod->ntypes);
    return n->str_syms != NULL && n->global_syms != NULL &&
           n->func_labels != NULL && n->func_syms != NULL &&
           n->funcname_syms != NULL && n->tramp_labels != NULL &&
           n->closure_labels != NULL && n->closure_ncap != NULL &&
           n->closure_ftype != NULL && n->c_abi != NULL && n->live != NULL &&
           n->work != NULL && n->m.types != NULL;
}

static bool module_has_throw(const BcModule *mod) {
    uint32_t fi;
    uint32_t ci;
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        for (ci = 0; ci < fn->code_len; ci++) {
            if ((BcOp)fn->code[ci].op == BC_THROW) {
                return true;
            }
        }
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Data and symbols                                                     */
/* ------------------------------------------------------------------ */

/* The initial bytes of a scalar global whose value is known. */
static void initial_bytes(const BcGlobal *g, TypeKind kind, uint8_t out[16]) {
    uint64_t v = g->init_bits;
    uint32_t n = 0;
    uint32_t i;
    memset(out, 0, 16u);
    if ((g->flags & BC_GLOBAL_STATIC) == 0) {
        return;
    }
    if (kind == TY_BOOL) {
        out[0] = v != 0u ? 1u : 0u;
    } else if (kind == TY_I32 || kind == TY_U32) {
        n = 4u;
    } else if (kind == TY_I64 || kind == TY_U64) {
        n = 8u;
    }
    for (i = 0; i < n; i++) {
        out[i] = (uint8_t)((v >> (8u * i)) & 0xFFu);
    }
}

static const char *define_globals(NativeCtx *n) {
    const BcModule *mod = n->m.mod;
    X64Asm *a = n->m.as;
    uint32_t i;
    for (i = 0; i < mod->nglobals; i++) {
        const BcGlobal *g = &mod->globals[i];
        TypeKind kind = (TypeKind)mod->types[g->type].kind;
        TypeLayout tl;
        uint8_t bytes[16];
        char name[48];
        uint32_t align;
        snprintf(name, sizeof(name), "ag_g_%u", (unsigned)i);
        if (!layout_type(mod, g->type, &tl)) {
            return "invalid global type layout in native backend";
        }
        align = tl.align == 0u ? 1u : tl.align;
        initial_bytes(g, kind, bytes);
        if ((g->flags & BC_GLOBAL_TLS) != 0) {
            if (tl.size > sizeof(bytes)) {
                return "invalid thread-local global layout in native backend";
            }
            n->global_syms[i] = x64_tls_sym(a, name, bytes, tl.size, align);
        } else if ((g->flags & BC_GLOBAL_STATIC) != 0 && tl.size <= 8u &&
                   (kind == TY_BOOL || kind == TY_I32 || kind == TY_I64 ||
                    kind == TY_U32 || kind == TY_U64)) {
            n->global_syms[i] = x64_data_sym(a, name, bytes, tl.size, align);
        } else {
            n->global_syms[i] = x64_bss_sym(a, name, tl.size, align);
        }
    }
    return NULL;
}

/* Every closure over a function has the same type and captures, so one entry
 * point can unpack them. */
static const char *collect_closures(NativeCtx *n) {
    const BcModule *mod = n->m.mod;
    uint32_t i;
    uint32_t pc;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        for (pc = 0; n->live[i] && pc < fn->code_len; pc++) {
            const BcInstr *ins = &fn->code[pc];
            uint32_t to = ins->operand;
            uint32_t ncap = BC_CLOSURE_IMM_NCAP(ins->imm);
            uint32_t type = (uint32_t)BC_CLOSURE_IMM_TYPE(ins->imm);
            if ((BcOp)ins->op != BC_MAKE_CLOSURE) {
                continue;
            }
            if (to >= mod->nfuncs || !n->live[to] || type >= mod->ntypes ||
                mod->types[type].kind != (uint32_t)TY_FN) {
                return "invalid closure target in native backend";
            }
            if (n->closure_labels[to] == UINT32_MAX) {
                n->closure_labels[to] = x64_new_label(n->m.as);
                n->closure_ncap[to] = ncap;
                n->closure_ftype[to] = type;
            } else if (n->closure_ncap[to] != ncap ||
                       n->closure_ftype[to] != type) {
                return "conflicting closure target in native backend";
            }
        }
    }
    return NULL;
}

static const char *define_functions(NativeCtx *n) {
    const BcModule *mod = n->m.mod;
    X64Asm *a = n->m.as;
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        const BcFunction *fn = &mod->funcs[i];
        bool exported = (fn->flags & BC_FUNC_EXPORT) != 0;
        char name[260];
        char tag[48];
        if (!n->live[i]) {
            continue;
        }
        if (fn->name_len >= sizeof(name)) {
            return "function name too long in native backend";
        }
        if (fn->name_len > 0u) {
            memcpy(name, fn->name, fn->name_len);
        }
        name[fn->name_len] = '\0';
        snprintf(tag, sizeof(tag), "ag_fn_%u", (unsigned)i);
        n->func_labels[i] = x64_new_label(a);
        n->func_syms[i] = x64_new_func_sym(a, exported ? name : tag,
                                           exported ? XSYM_GLOBAL
                                                    : XSYM_LOCAL);
        if (n->m.track_frames) {
            snprintf(tag, sizeof(tag), "ag_fn_name_%u", (unsigned)i);
            n->funcname_syms[i] =
                x64_rodata_sym(a, tag, name, fn->name_len + 1u, 1u);
        }
    }
    return NULL;
}

/* Functions whose address leaves the module's own calls follow the C calling
 * convention. Unreferenced functions need no code. */
static void plan_functions(NativeCtx *n) {
    const BcModule *mod = n->m.mod;
    uint32_t top = 0;
    uint32_t i;
#define NEED(fn)                                                     \
    do {                                                             \
        uint32_t fn_ = (fn);                                         \
        if (fn_ < mod->nfuncs && !n->live[fn_] &&                    \
            (mod->funcs[fn_].flags & BC_FUNC_EXTERN) == 0) {         \
            n->live[fn_] = true;                                     \
            n->work[top++] = fn_;                                    \
        }                                                            \
    } while (0)
    NEED(mod->main_index);
    NEED(mod->init_index);
    NEED(mod->fini_index);
    for (i = 0; i < mod->nfuncs; i++) {
        if ((mod->funcs[i].flags & BC_FUNC_EXPORT) != 0) {
            n->c_abi[i] = true;
            NEED(i);
        }
    }
    while (top > 0u) {
        const BcFunction *fn = &mod->funcs[n->work[--top]];
        for (i = 0; i < fn->code_len; i++) {
            const BcInstr *ins = &fn->code[i];
            switch ((BcOp)ins->op) {
            case BC_PUSH_FN:
                if (ins->operand < mod->nfuncs) {
                    n->c_abi[ins->operand] = true;
                }
                NEED(ins->operand);
                break;
            case BC_CALL: case BC_SPAWN: case BC_MAKE_CLOSURE:
                NEED(ins->operand);
                break;
            default:
                break;
            }
        }
    }
#undef NEED
}

/* ------------------------------------------------------------------ */
/* Code                                                                 */
/* ------------------------------------------------------------------ */

static bool emit_current(NativeCtx *n, uint32_t label, uint32_t sym,
                         bool dump) {
    if (n->f.err == NULL && nir_optimize(&n->f)) {
        if (dump) {
            nir_dump(&n->f);
        }
        if (nir_allocate(&n->f)) {
            (void)nir_emit_function(&n->e, label, sym);
        }
    }
    return n->f.err == NULL;
}

static const char *emit_functions(NativeCtx *n, bool trap_frames) {
    const BcModule *mod = n->m.mod;
    bool dump = getenv("AEGIR_DUMP_NIR") != NULL;
    uint32_t i;
    for (i = 0; i < mod->nfuncs; i++) {
        if (!n->live[i]) {
            continue;
        }
        (void)nir_build_function(&n->f, i);
        if (!emit_current(n, n->func_labels[i], n->func_syms[i], dump)) {
            return n->f.err;
        }
    }
    for (i = 0; i < mod->nfuncs; i++) {
        if (n->tramp_labels[i] != UINT32_MAX) {
            (void)nir_build_spawn_entry(&n->f, i);
            if (!emit_current(n, n->tramp_labels[i], UINT32_MAX, dump)) {
                return n->f.err;
            }
        }
        if (n->closure_labels[i] != UINT32_MAX) {
            (void)nir_build_closure_entry(&n->f, i,
                                          (TypeId)n->closure_ftype[i],
                                          n->closure_ncap[i]);
            if (!emit_current(n, n->closure_labels[i], UINT32_MAX, dump)) {
                return n->f.err;
            }
        }
    }
    (void)nir_build_main(&n->f, mod->main_index, mod->init_index,
                         mod->fini_index, trap_frames);
    if (!emit_current(n, x64_new_label(n->m.as), n->main_sym, dump)) {
        return n->f.err;
    }
    return NULL;
}

static const char *generate_module(NativeCtx *n, X64Asm *a,
                                   const BcModule *mod,
                                   const NativeEmitOptions *opts) {
    bool trap_frames = opts != NULL && opts->trap_frames;
    const char *source_path = opts != NULL && opts->source_path != NULL
                                  ? opts->source_path
                                  : "<unknown>";
    const char *err;
    uint32_t dso;
    uint32_t i;
    if (!ctx_init(n, mod)) {
        return "out of memory emitting native module";
    }
    n->m.mod = mod;
    n->m.target = nir_target(a->machine == X64_MACHINE_AARCH64);
    n->m.as = a;
    n->m.track_frames = trap_frames || module_has_throw(mod);
    n->m.func_labels = n->func_labels;
    n->m.func_syms = n->func_syms;
    n->m.str_syms = n->str_syms;
    n->m.global_syms = n->global_syms;
    n->m.funcname_syms = n->funcname_syms;
    n->m.c_abi = n->c_abi;
    n->m.tramp_labels = n->tramp_labels;
    n->m.closure_labels = n->closure_labels;
    n->m.rt_syms = n->rt_syms;
    x64_set_debug_file(a, source_path);
    n->m.srcpath_sym = x64_rodata_sym(a, "ag_source_path", source_path,
                                      strlen(source_path) + 1u, 1u);
    n->m.nl_sym = x64_rodata_sym(a, "ag_nl_lit", "\n", 1u, 1u);
    for (i = 0; i < mod->nstrings; i++) {
        char name[48];
        snprintf(name, sizeof(name), "ag_strtab_%u", (unsigned)i);
        n->str_syms[i] = x64_rodata_sym(a, name, mod->strings[i].data,
                                        mod->strings[i].len, 1u);
    }
    err = define_globals(n);
    if (err != NULL) {
        return err;
    }
    dso = x64_bss_sym(a, "__dso_handle", 8u, 8u);
    if (!a->failed) {
        a->syms[dso].bind = XSYM_WEAK;
        a->syms[dso].vis = XSYM_VIS_HIDDEN;
    }
    plan_functions(n);
    if (mod->main_index >= mod->nfuncs || !n->live[mod->main_index]) {
        return "native backend missing defined main function";
    }
    err = define_functions(n);
    if (err == NULL) {
        err = collect_closures(n);
    }
    if (err != NULL) {
        return err;
    }
    n->main_sym = x64_new_func_sym(a, "main", XSYM_GLOBAL);
    if (a->failed) {
        return "out of memory generating native symbol tables";
    }
    nir_fn_init(&n->f, &n->m);
    nir_emit_init(&n->e, &n->f);
    err = emit_functions(n, trap_frames);
    return err == NULL && a->failed ? "native module generation failed" : err;
}

NativeTarget native_host_target(void) {
#if defined(__x86_64__) && defined(__linux__)
    return NATIVE_TARGET_X86_64_LINUX;
#elif defined(__aarch64__) && defined(__linux__)
    return NATIVE_TARGET_AARCH64_LINUX;
#else
    return NATIVE_TARGET_HOST;
#endif
}

/* Resolve the requested target; NATIVE_TARGET_HOST with *err set when this
 * host has no direct backend. */
static NativeTarget resolve_target(const NativeEmitOptions *opts,
                                   const char **err) {
    NativeTarget t = opts != NULL ? opts->target : NATIVE_TARGET_HOST;
    if (t == NATIVE_TARGET_HOST) {
        t = native_host_target();
    }
    if (t == NATIVE_TARGET_HOST && err != NULL) {
        *err = "native machine-code backend requires an x86-64 or AArch64 "
               "Linux host";
    }
    return t;
}

/* On success the caller frees *a. */
static bool generate(X64Asm *a, const BcModule *mod,
                     const NativeEmitOptions *opts, const char **err) {
    NativeTarget target = resolve_target(opts, err);
    NativeCtx n;
    const char *e;
    if (target == NATIVE_TARGET_HOST) {
        return false;
    }
    if (mod == NULL || mod->ntypes < AEGIR_BUILTIN_TYPE_COUNT) {
        *err = "module missing builtin type table";
        return false;
    }
    memset(&n, 0, sizeof(n));
    if (target == NATIVE_TARGET_AARCH64_LINUX) {
        a64_init(a);
    } else {
        x64_init(a);
    }
    e = generate_module(&n, a, mod, opts);
    ctx_free(&n);
    if (e != NULL) {
        *err = e;
        x64_free(a);
    }
    return e == NULL;
}

bool emit_native_object(const BcModule *mod, const NativeEmitOptions *opts,
                        uint8_t **out_data, size_t *out_len, const char **err) {
    X64Asm a;
    const char *local_err = NULL;
    bool ok;
    if (out_data == NULL || out_len == NULL) {
        return false;
    }
    *out_data = NULL;
    *out_len = 0;
    if (err == NULL) {
        err = &local_err;
    }
    if (!generate(&a, mod, opts, err)) {
        return false;
    }
    ok = x64_finish_object(&a, out_data, out_len, err);
    x64_free(&a);
    return ok;
}

bool emit_native_asm(const BcModule *mod, const NativeEmitOptions *opts,
                     char **out_text, size_t *out_len, const char **err) {
    X64Asm a;
    char *buf = NULL;
    size_t len = 0;
    size_t cap = 0;
    size_t i;
    const char *local_err = NULL;
#define AASM(str) do { \
    const char *s_ = (str); size_t n_ = strlen(s_); \
    if (len + n_ + 1u > cap) { \
        size_t nc_ = cap == 0 ? 1024u : cap * 2u; \
        while (nc_ < len + n_ + 1u) { nc_ *= 2u; } \
        { char *tmp_ = (char *)realloc(buf, nc_); \
          if (tmp_ == NULL) { free(buf); x64_free(&a); *err = "out of memory"; return false; } \
          buf = tmp_; cap = nc_; } \
    } \
    memcpy(buf + len, s_, n_); len += n_; buf[len] = '\0'; \
} while (0)
    if (out_text == NULL || out_len == NULL) {
        return false;
    }
    *out_text = NULL;
    *out_len = 0;
    if (err == NULL) {
        err = &local_err;
    }
    if (!generate(&a, mod, opts, err)) {
        return false;
    }
    AASM(a.machine == X64_MACHINE_AARCH64
             ? "# Aegir native backend (AArch64 Linux) deterministic assembly "
               "listing\n"
             : "# Aegir native backend (x86-64 Linux) deterministic assembly "
               "listing\n");
    {
        char line[256];
        snprintf(line, sizeof(line), "# version %s abi %u ir %u\n",
                 AEGIR_VERSION, (unsigned)AEGIR_RT_ABI_VERSION,
                 (unsigned)BC_VERSION);
        AASM(line);
    }
    AASM(".text\n");
    for (i = 0; i < a.text_len; i += 16u) {
        size_t k;
        char line[128];
        size_t pos = (size_t)snprintf(line, sizeof(line), "  %06zx:", i);
        for (k = 0; k < 16u && i + k < a.text_len; k++) {
            pos += (size_t)snprintf(line + pos, sizeof(line) - pos, " %02x",
                                    (unsigned)a.text[i + k]);
        }
        snprintf(line + pos, sizeof(line) - pos, "\n");
        AASM(line);
    }
    AASM(".symbols\n");
    for (i = 0; i < a.nsyms; i++) {
        const X64Sym *s = &a.syms[i];
        char line[512];
        snprintf(line, sizeof(line),
                 "  %s section=%u offset=%llu size=%llu bind=%u type=%u\n",
                 s->name, (unsigned)s->section,
                 (unsigned long long)s->offset,
                 (unsigned long long)s->size, (unsigned)s->bind,
                 (unsigned)s->type);
        AASM(line);
    }
    AASM(".relocations\n");
    for (i = 0; i < a.nrelocs; i++) {
        const X64Reloc *r = &a.relocs[i];
        char line[256];
        snprintf(line, sizeof(line), "  text+%zu sym=%u type=%u addend=%lld\n",
                 r->offset, (unsigned)r->sym, (unsigned)r->type,
                 (long long)r->addend);
        AASM(line);
    }
    x64_free(&a);
    *out_text = buf;
    *out_len = len;
    return true;
#undef AASM
}
