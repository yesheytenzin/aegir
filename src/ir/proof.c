#include "ir/proof.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/sha256.h"
#include "common/util.h"
#include "ir/analyze.h"

typedef struct CertBuf {
    char *data;
    size_t len;
    size_t cap;
    bool failed;
} CertBuf;

static void cb_init(CertBuf *b) {
    memset(b, 0, sizeof(*b));
}

static void cb_free(CertBuf *b) {
    free(b->data);
    memset(b, 0, sizeof(*b));
}

static void cb_reserve(CertBuf *b, size_t extra) {
    size_t need;
    size_t new_cap;
    char *tmp;
    if (b->failed) {
        return;
    }
    if (util_add_overflow(b->len, extra, &need) ||
        util_add_overflow(need, 1u, &need)) {
        b->failed = true;
        return;
    }
    if (need <= b->cap) {
        return;
    }
    new_cap = b->cap == 0 ? 1024u : b->cap;
    while (new_cap < need) {
        if (new_cap > SIZE_MAX / 2u) {
            new_cap = need;
            break;
        }
        new_cap *= 2u;
    }
    tmp = (char *)realloc(b->data, new_cap);
    if (tmp == NULL) {
        b->failed = true;
        return;
    }
    b->data = tmp;
    b->cap = new_cap;
}

static void cb_bytes(CertBuf *b, const void *data, size_t len) {
    if (len == 0 || b->failed) {
        return;
    }
    cb_reserve(b, len);
    if (b->failed) {
        return;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
}

static void cb_str(CertBuf *b, const char *s) {
    cb_bytes(b, s, strlen(s));
}

static void cb_fmt(CertBuf *b, const char *fmt, ...) AEGIR_PRINTF_FMT(2, 3);
static void cb_fmt(CertBuf *b, const char *fmt, ...) {
    va_list ap;
    va_list copy;
    int n;
    if (b->failed) {
        return;
    }
    va_start(ap, fmt);
    va_copy(copy, ap);
    n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(copy);
        b->failed = true;
        return;
    }
    cb_reserve(b, (size_t)n);
    if (!b->failed) {
        (void)vsnprintf(b->data + b->len, (size_t)n + 1u, fmt, copy);
        b->len += (size_t)n;
    }
    va_end(copy);
}

static void cb_json_bstring(CertBuf *b, const uint8_t *data, size_t len) {
    size_t i;
    cb_str(b, "\"");
    for (i = 0; i < len; i++) {
        unsigned char c = data[i];
        if (c == '"' || c == '\\') {
            char esc[2];
            esc[0] = '\\';
            esc[1] = (char)c;
            cb_bytes(b, esc, sizeof(esc));
        } else if (c == '\n') {
            cb_str(b, "\\n");
        } else if (c == '\r') {
            cb_str(b, "\\r");
        } else if (c == '\t') {
            cb_str(b, "\\t");
        } else if (c < 0x20u || c == 0x7Fu) {
            char esc[8];
            int n = snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)c);
            if (n > 0 && (size_t)n < sizeof(esc)) {
                cb_bytes(b, esc, (size_t)n);
            }
        } else {
            cb_bytes(b, &c, 1u);
        }
    }
    cb_str(b, "\"");
}

static void cb_json_str(CertBuf *b, const char *s) {
    const char *p = s != NULL ? s : "";
    cb_json_bstring(b, (const uint8_t *)p, strlen(p));
}

/* Match the verifier/optimizer proof-gated opcode sets. */
static bool op_is_overflow_proof(BcOp op) {
    switch (op) {
    case BC_NEG_I32: case BC_NEG_I64:
    case BC_ADD_I32: case BC_SUB_I32: case BC_MUL_I32:
    case BC_ADD_I64: case BC_SUB_I64: case BC_MUL_I64:
        return true;
    default:
        return false;
    }
}

static bool op_is_div_proof(BcOp op) {
    switch (op) {
    case BC_DIV_I32: case BC_MOD_I32:
    case BC_DIV_I64: case BC_MOD_I64:
    case BC_DIV_U32: case BC_MOD_U32:
    case BC_DIV_U64: case BC_MOD_U64:
        return true;
    default:
        return false;
    }
}

typedef struct SiteCert {
    uint32_t pc;
    uint32_t operand;
    uint32_t line;
    uint32_t col;
    BcOp opcode;
    BcOp checked_opcode;
    uint8_t proof;
    const char *elision;
} SiteCert;

typedef struct FnCert {
    SiteCert *sites;
    uint32_t nsites;
    uint32_t cap;
} FnCert;

/* Returns true when the instruction is an elided check, filling proof class,
 * original checked opcode, and elision mechanism. Only arithmetic ops with the
 * no-check flag or the dedicated *_NC array opcodes are classified; operand
 * bits of other opcodes (for example array TypeIds) are not flags. */
static bool classify_elided(const BcInstr *ins, uint8_t *out_proof,
                            BcOp *out_checked, const char **out_mode) {
    BcOp op = (BcOp)ins->op;
    *out_proof = 0u;
    *out_checked = op;
    *out_mode = NULL;
    if (op == BC_ARRAY_GET_NC) {
        *out_proof = BC_PROOF_BOUNDS;
        *out_checked = BC_ARRAY_GET;
        *out_mode = "unchecked_opcode";
        return true;
    }
    if (op == BC_ARRAY_SET_LOCAL_NC) {
        *out_proof = BC_PROOF_BOUNDS;
        *out_checked = BC_ARRAY_SET_LOCAL;
        *out_mode = "unchecked_opcode";
        return true;
    }
    if ((ins->operand & BC_OPF_NOCHECK) != 0 && op_is_overflow_proof(op)) {
        *out_proof = BC_PROOF_OVERFLOW;
        *out_mode = "no_check_flag";
        return true;
    }
    if ((ins->operand & BC_OPF_NOCHECK) != 0 && op_is_div_proof(op)) {
        *out_proof = BC_PROOF_DIV;
        *out_mode = "no_check_flag";
        return true;
    }
    return false;
}

static const char *proof_class_name(uint8_t proof) {
    switch (proof) {
    case BC_PROOF_OVERFLOW: return "overflow";
    case BC_PROOF_DIV: return "div";
    case BC_PROOF_BOUNDS: return "bounds";
    default: return "unknown";
    }
}

static bool fn_add_site(FnCert *fc, const SiteCert *site) {
    if (fc->nsites == fc->cap) {
        uint32_t new_cap;
        size_t bytes = 0;
        SiteCert *tmp;
        if (fc->cap == 0u) {
            new_cap = 16u;
        } else if (fc->cap > UINT32_MAX / 2u) {
            return false;
        } else {
            new_cap = fc->cap * 2u;
        }
        if (util_mul_overflow((size_t)new_cap, sizeof(SiteCert), &bytes)) {
            return false;
        }
        tmp = (SiteCert *)realloc(fc->sites, bytes);
        if (tmp == NULL) {
            return false;
        }
        fc->sites = tmp;
        fc->cap = new_cap;
    }
    fc->sites[fc->nsites++] = *site;
    return true;
}

static void fn_cert_free_all(FnCert *certs, uint32_t nfuncs) {
    uint32_t i;
    if (certs == NULL) {
        return;
    }
    for (i = 0; i < nfuncs; i++) {
        free(certs[i].sites);
    }
    free(certs);
}

static bool collect_sites(const BcModule *mod, FnCert *certs,
                          uint32_t *out_functions_with_sites,
                          uint64_t *out_overflow, uint64_t *out_div,
                          uint64_t *out_bounds, const char **err) {
    uint32_t fi;
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        uint8_t *flags = NULL;
        uint32_t pc;
        if ((fn->flags & BC_FUNC_EXTERN) != 0) {
            continue;
        }
        if (!bc_analyze_checks(mod, fn, &flags, err)) {
            return false;
        }
        for (pc = 0; pc < fn->code_len; pc++) {
            const BcInstr *ins = &fn->code[pc];
            uint8_t proof = 0u;
            BcOp checked = BC_NOP;
            const char *mode = NULL;
            SiteCert site;
            if (!classify_elided(ins, &proof, &checked, &mode)) {
                continue;
            }
            if (flags == NULL || (flags[pc] & proof) == 0u) {
                free(flags);
                *err = "unproven check elision";
                return false;
            }
            memset(&site, 0, sizeof(site));
            site.pc = pc;
            site.operand = ins->operand;
            site.line = ins->line;
            site.col = ins->col;
            site.opcode = (BcOp)ins->op;
            site.checked_opcode = checked;
            site.proof = proof;
            site.elision = mode;
            if (!fn_add_site(&certs[fi], &site)) {
                free(flags);
                *err = "out of memory in proof certificate";
                return false;
            }
            if (certs[fi].nsites == 1u) {
                (*out_functions_with_sites)++;
            }
            if (proof == BC_PROOF_OVERFLOW) {
                (*out_overflow)++;
            } else if (proof == BC_PROOF_DIV) {
                (*out_div)++;
            } else if (proof == BC_PROOF_BOUNDS) {
                (*out_bounds)++;
            }
        }
        free(flags);
    }
    return true;
}

static bool compute_ir_sha256(const BcModule *mod, char out[65],
                              const char **err) {
    BcBuffer bytes;
    Sha256 sha;
    uint8_t digest[32];
    memset(&bytes, 0, sizeof(bytes));
    if (!bc_encode(mod, &bytes, err)) {
        bc_buffer_free(&bytes);
        return false;
    }
    sha256_init(&sha);
    if (bytes.len > 0) {
        sha256_update(&sha, bytes.data, bytes.len);
    }
    sha256_final(&sha, digest);
    sha256_hex(digest, out);
    bc_buffer_free(&bytes);
    return true;
}

bool bc_format_proof_certificate(const BcModule *mod,
                                 const ProofCertificateOptions *opts,
                                 char **out_data, size_t *out_len,
                                 const char **err) {
    CertBuf b;
    FnCert *certs = NULL;
    char sha_hex[65];
    uint32_t fi;
    uint32_t functions_with_sites = 0;
    uint64_t overflow_count = 0;
    uint64_t div_count = 0;
    uint64_t bounds_count = 0;
    uint64_t total_sites;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *out_data = NULL;
    *out_len = 0;
    *err = NULL;
    if (mod == NULL) {
        *err = "null module";
        return false;
    }
    if (opts == NULL) {
        *err = "missing proof certificate options";
        return false;
    }
    if (!compute_ir_sha256(mod, sha_hex, err)) {
        return false;
    }
    if (mod->nfuncs > 0) {
        certs = (FnCert *)calloc((size_t)mod->nfuncs, sizeof(FnCert));
        if (certs == NULL) {
            *err = "out of memory in proof certificate";
            return false;
        }
    }
    if (!collect_sites(mod, certs, &functions_with_sites, &overflow_count,
                       &div_count, &bounds_count, err)) {
        fn_cert_free_all(certs, mod->nfuncs);
        return false;
    }
    total_sites = overflow_count + div_count + bounds_count;
    cb_init(&b);
    cb_str(&b, "{\"schema_version\":1,\"format\":\"aegir-proof-certificate\",");
    cb_str(&b, "\"compiler_version\":");
    cb_json_str(&b, opts->compiler_version);
    cb_fmt(&b, ",\"ir_version\":%u", (unsigned)BC_VERSION);
    cb_fmt(&b, ",\"ir_sha256\":\"%s\"", sha_hex);
    cb_fmt(&b, ",\"module\":{\"functions\":%u,\"main_index\":%u}",
           (unsigned)mod->nfuncs, (unsigned)mod->main_index);
    cb_fmt(&b, ",\"optimization\":{\"opt_level\":%d,\"check_elision\":%s}",
           opts->opt_level, opts->check_elision ? "true" : "false");
    cb_str(&b, ",\"verified\":true");
    cb_fmt(&b, ",\"summary\":{\"functions_with_elisions\":%u,"
               "\"elided_sites\":%" PRIu64 ",\"overflow\":%" PRIu64
               ",\"div\":%" PRIu64 ",\"bounds\":%" PRIu64 "}",
           (unsigned)functions_with_sites, total_sites, overflow_count,
           div_count, bounds_count);
    cb_str(&b, ",\"functions\":[");
    {
        bool first_fn = true;
        for (fi = 0; fi < mod->nfuncs; fi++) {
            const BcFunction *fn = &mod->funcs[fi];
            const FnCert *fc = &certs[fi];
            uint32_t si;
            if (fc->nsites == 0u) {
                continue;
            }
            if (!first_fn) {
                cb_str(&b, ",");
            }
            first_fn = false;
            cb_str(&b, "{\"name\":");
            cb_json_bstring(&b, fn->name != NULL ? fn->name
                                                 : (const uint8_t *)"",
                            fn->name != NULL ? (size_t)fn->name_len : 0u);
            cb_fmt(&b, ",\"index\":%u,\"elided_sites\":[", (unsigned)fi);
            for (si = 0; si < fc->nsites; si++) {
                const SiteCert *site = &fc->sites[si];
                if (si > 0u) {
                    cb_str(&b, ",");
                }
                cb_fmt(&b, "{\"pc\":%u,\"opcode\":\"%s\","
                           "\"checked_opcode\":\"%s\",\"proof\":\"%s\","
                           "\"elision\":\"%s\",\"operand\":%u,",
                       (unsigned)site->pc, bc_op_name(site->opcode),
                       bc_op_name(site->checked_opcode),
                       proof_class_name(site->proof), site->elision,
                       (unsigned)site->operand);
                if (site->line != 0u || site->col != 0u) {
                    cb_fmt(&b, "\"line\":%u,\"col\":%u}",
                           (unsigned)site->line, (unsigned)site->col);
                } else {
                    cb_str(&b, "\"line\":null,\"col\":null}");
                }
            }
            cb_str(&b, "]}");
        }
    }
    cb_str(&b, "]}\n");
    fn_cert_free_all(certs, mod->nfuncs);
    if (b.failed) {
        cb_free(&b);
        *err = "out of memory formatting proof certificate";
        return false;
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}

static size_t trim_trailing_ws(const char *s, size_t len) {
    while (len > 0u) {
        char c = s[len - 1u];
        if (c == '\n' || c == '\r' || c == ' ' || c == '\t') {
            len--;
        } else {
            break;
        }
    }
    return len;
}

static bool cert_contains_field(const char *json, size_t len,
                                const char *needle) {
    size_t nlen = strlen(needle);
    size_t i;
    if (nlen == 0u || nlen > len) {
        return false;
    }
    for (i = 0u; i + nlen <= len; i++) {
        if (memcmp(json + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

bool bc_verify_proof_certificate(const BcModule *mod,
                                 const ProofCertificateOptions *opts,
                                 const char *cert_json, size_t cert_len,
                                 const char **err) {
    char sha_hex[65];
    char ir_ver_field[64];
    char sha_field[96];
    char *expected = NULL;
    size_t exp_len = 0;
    size_t trimmed_cert;
    size_t trimmed_exp;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *err = NULL;
    if (mod == NULL || opts == NULL || cert_json == NULL) {
        *err = "invalid proof certificate verification arguments";
        return false;
    }
    if (!bc_verify(mod, err)) {
        return false;
    }
    trimmed_cert = trim_trailing_ws(cert_json, cert_len);
    if (trimmed_cert < 2u || cert_json[0] != '{' ||
        cert_json[trimmed_cert - 1u] != '}') {
        *err = "invalid proof certificate format";
        return false;
    }
    if (!cert_contains_field(cert_json, trimmed_cert,
                             "\"format\":\"aegir-proof-certificate\"") ||
        !cert_contains_field(cert_json, trimmed_cert,
                             "\"schema_version\":1")) {
        *err = "invalid proof certificate format";
        return false;
    }
    snprintf(ir_ver_field, sizeof(ir_ver_field), "\"ir_version\":%u",
             (unsigned)BC_VERSION);
    if (!cert_contains_field(cert_json, trimmed_cert, ir_ver_field)) {
        *err = "proof certificate ir_version mismatch";
        return false;
    }
    if (!cert_contains_field(cert_json, trimmed_cert, "\"verified\":true")) {
        *err = "proof certificate is not marked verified";
        return false;
    }
    if (!compute_ir_sha256(mod, sha_hex, err)) {
        return false;
    }
    snprintf(sha_field, sizeof(sha_field), "\"ir_sha256\":\"%s\"", sha_hex);
    if (!cert_contains_field(cert_json, trimmed_cert, sha_field)) {
        *err = "proof certificate ir_sha256 mismatch";
        return false;
    }
    if (!bc_format_proof_certificate(mod, opts, &expected, &exp_len, err)) {
        return false;
    }
    trimmed_exp = trim_trailing_ws(expected, exp_len);
    if (trimmed_cert != trimmed_exp ||
        memcmp(cert_json, expected, trimmed_exp) != 0) {
        free(expected);
        *err = "proof certificate content/site mismatch";
        return false;
    }
    free(expected);
    return true;
}

static void cb_lean_bstring(CertBuf *b, const uint8_t *data, size_t len) {
    size_t i;
    cb_str(b, "\"");
    for (i = 0; i < len; i++) {
        unsigned char c = data[i];
        if (c == '"' || c == '\\') {
            char esc[2];
            esc[0] = '\\';
            esc[1] = (char)c;
            cb_bytes(b, esc, sizeof(esc));
        } else if (c == '\n') {
            cb_str(b, "\\n");
        } else if (c == '\r') {
            cb_str(b, "\\r");
        } else if (c == '\t') {
            cb_str(b, "\\t");
        } else if (c < 0x20u || c == 0x7Fu) {
            char esc[8];
            int n = snprintf(esc, sizeof(esc), "\\x%02x", (unsigned)c);
            if (n > 0 && (size_t)n < sizeof(esc)) {
                cb_bytes(b, esc, (size_t)n);
            }
        } else {
            cb_bytes(b, &c, 1u);
        }
    }
    cb_str(b, "\"");
}

static void cb_lean_str(CertBuf *b, const char *s) {
    const char *p = s != NULL ? s : "";
    cb_lean_bstring(b, (const uint8_t *)p, strlen(p));
}

bool bc_format_proof_lean(const BcModule *mod,
                          const ProofCertificateOptions *opts,
                          char **out_data, size_t *out_len,
                          const char **err) {
    CertBuf b;
    FnCert *certs = NULL;
    char sha_hex[65];
    uint32_t fi;
    uint32_t functions_with_sites = 0;
    uint64_t overflow_count = 0;
    uint64_t div_count = 0;
    uint64_t bounds_count = 0;
    uint64_t total_sites;
    bool first = true;
    const char *dummy = NULL;
    if (err == NULL) {
        err = &dummy;
    }
    *out_data = NULL;
    *out_len = 0;
    *err = NULL;
    if (mod == NULL || opts == NULL) {
        *err = "invalid Lean proof export arguments";
        return false;
    }
    if (!compute_ir_sha256(mod, sha_hex, err)) {
        return false;
    }
    if (mod->nfuncs > 0) {
        certs = (FnCert *)calloc((size_t)mod->nfuncs, sizeof(FnCert));
        if (certs == NULL) {
            *err = "out of memory in Lean proof export";
            return false;
        }
    }
    if (!collect_sites(mod, certs, &functions_with_sites, &overflow_count,
                       &div_count, &bounds_count, err)) {
        fn_cert_free_all(certs, mod->nfuncs);
        return false;
    }
    total_sites = overflow_count + div_count + bounds_count;
    cb_init(&b);
    cb_str(&b, "/-\n"
               "Generated Aegir check-elision proof certificate for Lean 4.\n"
               "-/\n"
               "namespace Aegir.Generated.ProofCert\n\n");
    cb_fmt(&b, "def irVersion : Nat := %u\n", (unsigned)BC_VERSION);
    cb_str(&b, "def irSha256 : String := ");
    cb_lean_str(&b, sha_hex);
    cb_str(&b, "\ndef compilerVersion : String := ");
    cb_lean_str(&b, opts->compiler_version);
    cb_fmt(&b, "\ndef optLevel : Nat := %u\n",
           opts->opt_level > 0 ? (unsigned)opts->opt_level : 0u);
    cb_fmt(&b, "def checkElision : Bool := %s\n",
           opts->check_elision ? "true" : "false");
    cb_fmt(&b, "def funcCount : Nat := %u\n", (unsigned)mod->nfuncs);
    cb_fmt(&b, "def mainIndex : Nat := %u\n", (unsigned)mod->main_index);
    cb_fmt(&b, "def functionsWithElisions : Nat := %u\n",
           (unsigned)functions_with_sites);
    cb_fmt(&b, "def overflowCount : Nat := %" PRIu64 "\n", overflow_count);
    cb_fmt(&b, "def divCount : Nat := %" PRIu64 "\n", div_count);
    cb_fmt(&b, "def boundsCount : Nat := %" PRIu64 "\n\n", bounds_count);
    cb_str(&b, "structure ElidedSite where\n"
               "  fnIndex : Nat\n"
               "  fnName : String\n"
               "  pc : Nat\n"
               "  opcode : String\n"
               "  checkedOpcode : String\n"
               "  proofClass : String\n"
               "  elision : String\n"
               "  operand : Nat\n"
               "  line : Nat\n"
               "  col : Nat\n"
               "  deriving DecidableEq, Repr\n\n"
               "def elidedSites : List ElidedSite := [\n");
    for (fi = 0; fi < mod->nfuncs; fi++) {
        const BcFunction *fn = &mod->funcs[fi];
        const FnCert *fc = &certs[fi];
        uint32_t si;
        for (si = 0; si < fc->nsites; si++) {
            const SiteCert *site = &fc->sites[si];
            if (!first) {
                cb_str(&b, ",\n");
            }
            first = false;
            cb_fmt(&b, "  { fnIndex := %u, fnName := ", (unsigned)fi);
            cb_lean_bstring(&b, fn->name != NULL ? fn->name
                                                 : (const uint8_t *)"",
                            fn->name != NULL ? (size_t)fn->name_len : 0u);
            cb_fmt(&b, ", pc := %u, opcode := \"%s\", checkedOpcode := \"%s\","
                       " proofClass := \"%s\", elision := \"%s\","
                       " operand := %u, line := %u, col := %u }",
                   (unsigned)site->pc, bc_op_name(site->opcode),
                   bc_op_name(site->checked_opcode),
                   proof_class_name(site->proof), site->elision,
                   (unsigned)site->operand, (unsigned)site->line,
                   (unsigned)site->col);
        }
    }
    if (!first) {
        cb_str(&b, "\n");
    }
    cb_str(&b, "]\n\n");
    cb_fmt(&b, "theorem summary_total_ok : elidedSites.length = %" PRIu64
               " := rfl\n", total_sites);
    cb_fmt(&b, "theorem overflow_count_ok :"
               " (elidedSites.filter (fun s => s.proofClass == \"overflow\")).length"
               " = %" PRIu64 " := rfl\n", overflow_count);
    cb_fmt(&b, "theorem div_count_ok :"
               " (elidedSites.filter (fun s => s.proofClass == \"div\")).length"
               " = %" PRIu64 " := rfl\n", div_count);
    cb_fmt(&b, "theorem bounds_count_ok :"
               " (elidedSites.filter (fun s => s.proofClass == \"bounds\")).length"
               " = %" PRIu64 " := rfl\n", bounds_count);
    cb_str(&b, "theorem all_sites_valid :"
               " elidedSites.all (fun s => s.proofClass == \"overflow\" ||"
               " s.proofClass == \"div\" || s.proofClass == \"bounds\")"
               " = true := rfl\n\n"
               "end Aegir.Generated.ProofCert\n");
    fn_cert_free_all(certs, mod->nfuncs);
    if (b.failed) {
        cb_free(&b);
        *err = "out of memory formatting Lean proof certificate";
        return false;
    }
    *out_data = b.data;
    *out_len = b.len;
    return true;
}
