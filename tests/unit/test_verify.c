#include <dirent.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#include "codegen/emit_c.h"
#include "common/arena.h"
#include "common/source.h"
#include "common/util.h"
#include "ir/bytecode.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "runtime/rt.h"
#include "sema/sema.h"
#include "verify/verify.h"
#include "vm/vm.h"

int test_m3_verify_and_spans(void);

static int failures = 0;
static int checks = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                      \
        }                                                                    \
    } while (0)

static uint64_t bits(int64_t v) {
    uint64_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static void set_ins(BcInstr *ins, BcOp op, uint32_t operand, uint64_t imm,
                    uint32_t line, uint32_t col) {
    memset(ins, 0, sizeof(*ins));
    ins->op = (uint8_t)op;
    ins->operand = operand;
    ins->imm = imm;
    ins->line = line;
    ins->col = col;
}

static void init_types(BcModule *m) {
    uint32_t i;
    m->ntypes = AEGIR_BUILTIN_TYPE_COUNT;
    m->types = (BcTypeDef *)calloc(AEGIR_BUILTIN_TYPE_COUNT,
                                   sizeof(BcTypeDef));
    CHECK(m->types != NULL);
    for (i = 0; i < AEGIR_BUILTIN_TYPE_COUNT; i++) {
        m->types[i].kind = i;
    }
}

static BcModule make_mod(uint32_t codelen, uint32_t local_count,
                         TypeId *ltypes) {
    BcModule m;
    BcFunction *fn;
    bc_module_init(&m);
    init_types(&m);
    m.main_index = 0;
    m.nfuncs = 1;
    m.funcs = (BcFunction *)calloc(1, sizeof(BcFunction));
    fn = &m.funcs[0];
    fn->name = (uint8_t *)malloc(4);
    memcpy(fn->name, "main", 4);
    fn->name_len = 4;
    fn->local_count = local_count;
    fn->local_types = ltypes;
    fn->ret_type = TID_I32;
    fn->code_len = codelen;
    fn->code = (BcInstr *)calloc(codelen, sizeof(BcInstr));
    CHECK(fn->code != NULL);
    return m;
}

static long capture_vm_trap(BcModule *m, const char *path, char *buf,
                            size_t cap, TrapCode *out_trap) {
    int pipefd[2];
    int saved;
    long total = 0;
    ssize_t n;
    VmResult vr;
    CHECK(pipe(pipefd) == 0);
    (void)fflush(stderr);
    saved = dup(2);
    CHECK(saved >= 0);
    CHECK(dup2(pipefd[1], 2) >= 0);
    (void)close(pipefd[1]);
    vr = vm_run_ex(m, path);
    (void)fflush(stderr);
    CHECK(dup2(saved, 2) >= 0);
    (void)close(saved);
    while (total < (long)cap - 1 &&
           (n = read(pipefd[0], buf + total, cap - 1u - (size_t)total)) > 0) {
        total += n;
    }
    (void)close(pipefd[0]);
    buf[total] = '\0';
    if (out_trap != NULL) {
        *out_trap = vr.trapped ? (TrapCode)vr.trap : VM_TRAP_NONE;
    }
    return total;
}

typedef struct MemProgram {
    SourceFile src;
    Arena arena;
    TokenList toks;
    Program *prog;
    bool ok;
} MemProgram;

static void mem_program_free(MemProgram *mp) {
    token_list_free(&mp->toks);
    arena_destroy(&mp->arena);
    source_destroy(&mp->src);
    memset(mp, 0, sizeof(*mp));
}

static MemProgram compile_mem(const char *text) {
    MemProgram mp;
    Diag diag;
    size_t len = strlen(text);
    uint8_t *bytes = (uint8_t *)malloc(len + 1u);
    memset(&mp, 0, sizeof(mp));
    CHECK(bytes != NULL);
    memcpy(bytes, text, len);
    bytes[len] = '\0';
    source_init_take(&mp.src, bytes, len);
    arena_init(&mp.arena);
    diag_clear(&diag);
    mp.ok = true;
    if (!lex_source(&mp.src, &mp.arena, &mp.toks, &diag)) {
        mp.ok = false;
    } else if (!parse_source(&mp.src, &mp.toks, &mp.arena, &diag,
                             &mp.prog)) {
        mp.ok = false;
    } else if (!sema_check(mp.prog, &mp.src, &mp.arena, &diag)) {
        mp.ok = false;
    }
    if (!mp.ok) {
        fprintf(stderr, "internal unit test compile failed: %s %s\n",
                diag_code_str(diag.code),
                diag.detail);
    }
    return mp;
}

static void rm_tree(const char *dir) {
    DIR *d = opendir(dir);
    struct dirent *ent;
    char path[1024];
    if (d == NULL) {
        return;
    }
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 ||
            strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name);
        if (unlink(path) != 0) {
            rm_tree(path);
        }
    }
    (void)closedir(d);
    (void)rmdir(dir);
}

static const char *find_ob(const VerifyReport *rep, const char *id) {
    size_t i;
    for (i = 0; i < rep->nobligations; i++) {
        if (strcmp(rep->obligations[i].id, id) == 0) {
            return rep->obligations[i].hash;
        }
    }
    return NULL;
}

static VerifyStatus find_status(const VerifyReport *rep, const char *id) {
    size_t i;
    for (i = 0; i < rep->nobligations; i++) {
        if (strcmp(rep->obligations[i].id, id) == 0) {
            return rep->obligations[i].status;
        }
    }
    return VERIFY_UNKNOWN;
}

static void test_trap_reports_and_bytecode_v4(void) {
    BcModule m;
    BcFunction *fn;
    char buf[2048];
    TrapCode trap = VM_TRAP_NONE;
    BcBuffer enc;
    BcModule dec;
    const char *err = NULL;

    /* Division-by-zero location: operator column is reported. */
    m = make_mod(4, 0, NULL);
    fn = &m.funcs[0];
    set_ins(&fn->code[0], BC_PUSH_I32, 0, bits(1), 3, 13);
    set_ins(&fn->code[1], BC_PUSH_I32, 0, bits(0), 3, 17);
    set_ins(&fn->code[2], BC_DIV_I32, 0, 0, 3, 15);
    set_ins(&fn->code[3], BC_RETURN_VALUE, 0, 0, 3, 15);
    CHECK(bc_verify(&m, &err));
    (void)capture_vm_trap(&m, "span.agr", buf, sizeof(buf), &trap);
    CHECK(trap == VM_TRAP_R0001_DIV);
    CHECK(strstr(buf, "runtime error[R0001]: division by zero\n") != NULL);
    CHECK(strstr(buf, "  at span.agr:3:15 in main\n") != NULL);
    /* Bytecode v4 roundtrip preserves line/col. */
    CHECK(bc_encode(&m, &enc, &err));
    CHECK(bc_decode(enc.data, enc.len, &dec, &err));
    CHECK(dec.funcs[0].code[2].line == 3 && dec.funcs[0].code[2].col == 15);
    CHECK(dec.funcs[0].code[0].line == 3 && dec.funcs[0].code[0].col == 13);
    bc_buffer_free(&enc);
    bc_module_destroy(&dec);
    bc_module_destroy(&m);

    /* Contract check trap with line/column and R0006. */
    m = make_mod(3, 0, NULL);
    fn = &m.funcs[0];
    set_ins(&fn->code[0], BC_PUSH_BOOL, 0, 0, 4, 5);
    set_ins(&fn->code[1], BC_CONTRACT_CHECK, 0, 0, 4, 5);
    set_ins(&fn->code[2], BC_PUSH_I32, 0, bits(0), 5, 1);
    /* need return terminator and value on stack: adjust */
    free(fn->code);
    fn->code = (BcInstr *)calloc(4, sizeof(BcInstr));
    fn->code_len = 4;
    set_ins(&fn->code[0], BC_PUSH_BOOL, 0, 0, 4, 5);
    set_ins(&fn->code[1], BC_CONTRACT_CHECK, 0, 0, 4, 5);
    set_ins(&fn->code[2], BC_PUSH_I32, 0, bits(0), 5, 1);
    set_ins(&fn->code[3], BC_RETURN_VALUE, 0, 0, 5, 1);
    CHECK(bc_verify(&m, &err));
    (void)capture_vm_trap(&m, "contract.agr", buf, sizeof(buf), &trap);
    CHECK(trap == VM_TRAP_R0006);
    CHECK(strstr(buf, "runtime error[R0006]: precondition failed\n") != NULL);
    CHECK(strstr(buf, "  at contract.agr:4:5 in main\n") != NULL);
    /* Invalid contract kind is rejected by the verifier. */
    fn->code[1].operand = 4;
    CHECK(!bc_verify(&m, &err));
    bc_module_destroy(&m);

    /* Contract check stack depth is validated. */
    m = make_mod(2, 0, NULL);
    fn = &m.funcs[0];
    set_ins(&fn->code[0], BC_CONTRACT_CHECK, 0, 0, 1, 1);
    set_ins(&fn->code[1], BC_RETURN_VOID, 0, 0, 1, 1);
    CHECK(!bc_verify(&m, &err));
    bc_module_destroy(&m);
}

static void test_waivers(void) {
    Program prog;
    FunctionDecl good;
    FunctionDecl bad;
    memset(&prog, 0, sizeof(prog));
    memset(&good, 0, sizeof(good));
    memset(&bad, 0, sizeof(bad));
    prog.ntypes = AEGIR_BUILTIN_TYPE_COUNT;
    prog.types = (TypeDef *)calloc(AEGIR_BUILTIN_TYPE_COUNT, sizeof(TypeDef));
    {
        uint32_t i;
        for (i = 0; i < AEGIR_BUILTIN_TYPE_COUNT; i++) {
            prog.types[i].kind = (TypeKind)i;
        }
    }
    good.is_extern = true;
    good.abi_data = (const uint8_t *)"C";
    good.abi_len = 1;
    good.ret_type_id = TID_I32;
    good.nparams = 1;
    {
        static Param gp;
        memset(&gp, 0, sizeof(gp));
        gp.type.resolved = TID_I32;
        good.params = &gp;
        bad = good;
        CHECK(verify_extern_waiver_justified(&prog, &good));
        bad.abi_data = (const uint8_t *)"Rust";
        bad.abi_len = 4;
        CHECK(!verify_extern_waiver_justified(&prog, &bad));
        bad = good;
        gp.type.resolved = TID_CHAN;
        CHECK(!verify_extern_waiver_justified(&prog, &bad));
        bad = good;
        gp.type.resolved = TID_STR;
        CHECK(verify_extern_waiver_justified(&prog, &bad));
    }
    free(prog.types);
}

static void test_verify_pipeline(void) {
    char tmpdir[] = "/tmp/aegir-unit-verify-XXXXXX";
    char build[256];
    VerifyOptions opts;
    VerifyReport *rep = NULL;
    MemProgram mp;
    int rc;
    const char *src_ok =
        "i32 f(i32 x) requires x >= 0; ensures result == x;\n"
        "{ if (x > 10) { return x; } return x; }\n"
        "i32 main() { return f(3); }\n";
    const char *src_bad =
        "i32 f(i32 x) requires x >= 0; ensures result > x;\n"
        "{ return x; }\n"
        "i32 main() { return f(3); }\n";
    const char *src_unknown =
        "i32 f(i32 x, i32 y) ensures result == x * y;\n"
        "{ return x * y; }\n"
        "i32 main() { return f(2, 3); }\n";
    const char *src_mut =
        "i32 f(i32 x) requires x >= 10; ensures result == x;\n"
        "{ if (x > 10) { return x; } return x; }\n"
        "i32 main() { return f(3); }\n";
    char hash_old[32];
    char hash_new[32];

    CHECK(mkdtemp(tmpdir) != NULL);
    snprintf(build, sizeof(build), "%s/out", tmpdir);
    memset(&opts, 0, sizeof(opts));
    opts.timeout_ms = 1000;
    opts.build_dir = build;

    mp = compile_mem(src_ok);
    CHECK(mp.ok);
    rc = verify_run(mp.prog, &mp.src, "unit_ok.agr", &opts, &rep);
    CHECK(rc == 0 && rep != NULL && rep->proved == 2 && rep->failed == 0);
    if (rep != NULL && find_ob(rep, "Vunit_ok.f.ensures.0") != NULL) {
        snprintf(hash_old, sizeof(hash_old), "%s",
                 find_ob(rep, "Vunit_ok.f.ensures.0"));
    } else {
        hash_old[0] = '\0';
    }
    verify_report_free(rep);
    rep = NULL;
    mem_program_free(&mp);
    {
        char ob[512];
        char wa[512];
        char cache[512];
        char cachefile[1024];
        DIR *d;
        struct dirent *ent;
        snprintf(ob, sizeof(ob), "%s/obligations.json", build);
        snprintf(wa, sizeof(wa), "%s/waivers.json", build);
        CHECK(access(ob, R_OK) == 0 && access(wa, R_OK) == 0);
        snprintf(cache, sizeof(cache), "%s/cache", build);
        d = opendir(cache);
        CHECK(d != NULL);
        if (d != NULL) {
            while ((ent = readdir(d)) != NULL) {
                if (strcmp(ent->d_name, ".") != 0 &&
                    strcmp(ent->d_name, "..") != 0) {
                    int fd;
                    snprintf(cachefile, sizeof(cachefile), "%s/%s", cache,
                             ent->d_name);
                    fd = open(cachefile, O_WRONLY | O_TRUNC);
                    if (fd >= 0) {
                        CHECK(write(fd, "garbage\n", 8) == 8);
                        (void)close(fd);
                    }
                }
            }
            (void)closedir(d);
        }
    }
    /* Cache corruption is ignored; result remains proved. */
    mp = compile_mem(src_ok);
    CHECK(mp.ok);
    rc = verify_run(mp.prog, &mp.src, "unit_ok.agr", &opts, &rep);
    CHECK(rc == 0 && rep != NULL && rep->proved == 2);
    verify_report_free(rep);
    rep = NULL;
    mem_program_free(&mp);

    /* Failed ensures + counterexample model. */
    mp = compile_mem(src_bad);
    CHECK(mp.ok);
    rc = verify_run(mp.prog, &mp.src, "unit_bad.agr", &opts, &rep);
    CHECK(rc == 1 && rep != NULL && rep->failed == 1);
    if (rep != NULL) {
        size_t i;
        bool found = false;
        for (i = 0; i < rep->nobligations; i++) {
            if (rep->obligations[i].status == VERIFY_FAILED) {
                found = true;
                CHECK(rep->obligations[i].nmodel > 0);
            }
        }
        CHECK(found);
    }
    verify_report_free(rep);
    rep = NULL;
    mem_program_free(&mp);

    /* Nonlinear clause -> unknown (not proved); allow-runtime -> runtime. */
    mp = compile_mem(src_unknown);
    CHECK(mp.ok);
    rc = verify_run(mp.prog, &mp.src, "unit_unknown.agr", &opts, &rep);
    CHECK(rc == 1 && rep != NULL && rep->unknown == 1);
    verify_report_free(rep);
    rep = NULL;
    opts.no_cache = true;
    rc = verify_run(mp.prog, &mp.src, "unit_unknown.agr", &opts, &rep);
    CHECK(rc == 1 && rep != NULL && rep->unknown == 1);
    verify_report_free(rep);
    rep = NULL;
    opts.allow_runtime = true;
    rc = verify_run(mp.prog, &mp.src, "unit_unknown.agr", &opts, &rep);
    CHECK(rc == 0 && rep != NULL && rep->runtime == 1);
    verify_report_free(rep);
    rep = NULL;
    opts.allow_runtime = false;
    opts.no_cache = false;
    mem_program_free(&mp);

    /* Mutation changes obligation hash and is not proved. */
    mp = compile_mem(src_mut);
    CHECK(mp.ok);
    rc = verify_run(mp.prog, &mp.src, "unit_ok.agr", &opts, &rep);
    CHECK(rc == 1 && rep != NULL);
    if (rep != NULL && find_ob(rep, "Vunit_ok.main.requires.0") != NULL) {
        snprintf(hash_new, sizeof(hash_new), "%s",
                 find_ob(rep, "Vunit_ok.main.requires.0"));
        CHECK(strcmp(hash_old, hash_new) != 0);
        CHECK(find_status(rep, "Vunit_ok.main.requires.0") == VERIFY_FAILED);
    }
    verify_report_free(rep);
    rep = NULL;
    mem_program_free(&mp);

    /* External solver protocol: fake script prints unsat/sat/unknown/sleep. */
    {
        char script[1024];
        char smtfile[1024];
        char content[2048];
        FILE *f;
        int fd;
        VerifyOptions xo;
        snprintf(script, sizeof(script), "%s/fake_solver.sh", tmpdir);
        snprintf(smtfile, sizeof(smtfile), "%s/solver_smt.txt", tmpdir);
        snprintf(content, sizeof(content),
                 "#!/bin/sh\ncat > '%s'\necho unsat\n", smtfile);
        f = fopen(script, "w");
        CHECK(f != NULL);
        if (f != NULL) {
            fputs(content, f);
            fclose(f);
        }
        CHECK(chmod(script, 0755) == 0);
        memset(&xo, 0, sizeof(xo));
        xo.timeout_ms = 500;
        xo.build_dir = build;
        xo.solver = script;
        xo.no_cache = true;
        mp = compile_mem(src_ok);
        CHECK(mp.ok);
        rc = verify_run(mp.prog, &mp.src, "unit_ext.agr", &xo, &rep);
        CHECK(rc == 0 && rep != NULL && rep->proved == 2);
        verify_report_free(rep);
        rep = NULL;
        mem_program_free(&mp);
        {
            char *data = NULL;
            fd = open(smtfile, O_RDONLY);
            if (fd >= 0) {
                char b[8192];
                ssize_t n = read(fd, b, sizeof(b) - 1u);
                (void)close(fd);
                if (n > 0) {
                    b[n] = '\0';
                    data = strdup(b);
                }
            }
            CHECK(data != NULL && strstr(data, "(set-logic QF_LIA)") != NULL &&
                  strstr(data, "(check-sat)") != NULL);
            free(data);
        }
        /* sat -> failed; unknown -> unknown; timeout -> unknown. */
        snprintf(content, sizeof(content), "#!/bin/sh\ncat > /dev/null\necho sat\n");
        f = fopen(script, "w");
        if (f != NULL) { fputs(content, f); fclose(f); }
        mp = compile_mem(src_bad);
        CHECK(mp.ok);
        rc = verify_run(mp.prog, &mp.src, "unit_ext_bad.agr", &xo, &rep);
        CHECK(rc == 1 && rep != NULL && rep->failed == 2);
        verify_report_free(rep);
        rep = NULL;
        mem_program_free(&mp);
        snprintf(content, sizeof(content), "#!/bin/sh\ncat > /dev/null\necho unknown\n");
        f = fopen(script, "w");
        if (f != NULL) { fputs(content, f); fclose(f); }
        mp = compile_mem(src_ok);
        CHECK(mp.ok);
        rc = verify_run(mp.prog, &mp.src, "unit_ext_unk.agr", &xo, &rep);
        CHECK(rc == 1 && rep != NULL && rep->unknown == 2);
        verify_report_free(rep);
        rep = NULL;
        mem_program_free(&mp);
        snprintf(content, sizeof(content), "#!/bin/sh\ncat > /dev/null\nsleep 3\n");
        f = fopen(script, "w");
        if (f != NULL) { fputs(content, f); fclose(f); }
        xo.timeout_ms = 80;
        mp = compile_mem(src_ok);
        CHECK(mp.ok);
        rc = verify_run(mp.prog, &mp.src, "unit_ext_to.agr", &xo, &rep);
        CHECK(rc == 1 && rep != NULL && rep->unknown == 2);
        verify_report_free(rep);
        rep = NULL;
        mem_program_free(&mp);
    }
    rm_tree(tmpdir);
}

int test_m3_verify_and_spans(void) {
    test_trap_reports_and_bytecode_v4();
    test_waivers();
    test_verify_pipeline();
    if (failures != 0) {
        fprintf(stderr, "M3 unit checks failed: %d/%d\n", failures, checks);
    } else {
        fprintf(stderr, "%d M3 verify/span unit checks passed\n", checks);
    }
    return failures;
}
