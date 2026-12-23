#include "codegen/native_x64.h"

#include <stdlib.h>
#include <string.h>

#define X64_R_X86_64_64 1u
#define X64_R_X86_64_PC32 2u
#define X64_R_X86_64_PLT32 4u
#define X64_R_X86_64_TPOFF32 23u
#define X64_R_AARCH64_ABS64 257u

static void x_fail(X64Asm *a) {
    a->failed = true;
}

static bool x_reserve_u8(uint8_t **buf, size_t *cap, size_t need) {
    size_t nc;
    uint8_t *tmp;
    if (need <= *cap) {
        return true;
    }
    nc = *cap == 0 ? 4096u : *cap;
    while (nc < need) {
        if (nc > SIZE_MAX / 2u) {
            return false;
        }
        nc *= 2u;
    }
    tmp = (uint8_t *)realloc(*buf, nc);
    if (tmp == NULL) {
        return false;
    }
    *buf = tmp;
    *cap = nc;
    return true;
}

static void x_text_u8(X64Asm *a, uint8_t v) {
    if (a->failed || !x_reserve_u8(&a->text, &a->text_cap, a->text_len + 1u)) {
        x_fail(a);
        return;
    }
    a->text[a->text_len++] = v;
}

void x64_init(X64Asm *a) {
    memset(a, 0, sizeof(*a));
}

void x64_free(X64Asm *a) {
    size_t i;
    if (a == NULL) {
        return;
    }
    free(a->text);
    free(a->rodata);
    free(a->data);
    free(a->tdata);
    for (i = 0; i < a->nsyms; i++) {
        free(a->syms[i].name);
    }
    free(a->syms);
    free(a->labels);
    free(a->fixups);
    free(a->relocs);
    free(a->lines);
    free(a->debug_file);
    memset(a, 0, sizeof(*a));
}

void x64_set_debug_file(X64Asm *a, const char *path) {
    size_t len;
    size_t i;
    size_t out_len = 0;
    char *copy;
    if (a == NULL || a->failed) {
        return;
    }
    free(a->debug_file);
    a->debug_file = NULL;
    if (path == NULL || path[0] == '\0') {
        return;
    }
    len = strlen(path);
    copy = (char *)malloc(len + 1u);
    if (copy == NULL) {
        x_fail(a);
        return;
    }
    i = 0;
    while (i + 1u < len && path[i] == '.' && path[i + 1u] == '/') {
        i += 2u;
        while (i < len && path[i] == '/') {
            i++;
        }
    }
    for (; i < len; i++) {
        char ch = path[i] == '\\' ? '/' : path[i];
        if (ch == '/' && out_len > 0 && copy[out_len - 1u] == '/') {
            continue;
        }
        copy[out_len++] = ch;
    }
    if (out_len == 0) {
        free(copy);
        copy = (char *)malloc(len + 1u);
        if (copy == NULL) {
            x_fail(a);
            return;
        }
        memcpy(copy, path, len + 1u);
    } else {
        copy[out_len] = '\0';
    }
    a->debug_file = copy;
}

void x64_debug_line(X64Asm *a, uint32_t line, uint32_t col) {
    size_t off;
    if (a == NULL || a->failed || line == 0u) {
        return;
    }
    off = a->text_len;
    if (a->nlines > 0u) {
        X64LineRow *prev = &a->lines[a->nlines - 1u];
        if (prev->text_offset == off) {
            prev->line = line;
            prev->col = col;
            if (a->nlines >= 2u &&
                a->lines[a->nlines - 2u].line == line &&
                a->lines[a->nlines - 2u].col == col) {
                a->nlines--;
            }
            return;
        }
        if (prev->line == line && prev->col == col) {
            return;
        }
    }
    if (a->nlines == a->lines_cap) {
        size_t nc = a->lines_cap == 0u ? 64u : a->lines_cap * 2u;
        X64LineRow *nl;
        if (nc < a->lines_cap || nc > SIZE_MAX / sizeof(X64LineRow)) {
            x_fail(a);
            return;
        }
        nl = (X64LineRow *)realloc(a->lines, nc * sizeof(X64LineRow));
        if (nl == NULL) {
            x_fail(a);
            return;
        }
        a->lines = nl;
        a->lines_cap = nc;
    }
    a->lines[a->nlines].text_offset = off;
    a->lines[a->nlines].line = line;
    a->lines[a->nlines].col = col;
    a->nlines++;
}

void x64_emit_u8(X64Asm *a, uint8_t v) { x_text_u8(a, v); }

void x64_emit_u32(X64Asm *a, uint32_t v) {
    x_text_u8(a, (uint8_t)(v & 0xFFu));
    x_text_u8(a, (uint8_t)((v >> 8) & 0xFFu));
    x_text_u8(a, (uint8_t)((v >> 16) & 0xFFu));
    x_text_u8(a, (uint8_t)((v >> 24) & 0xFFu));
}

void x64_emit_u64(X64Asm *a, uint64_t v) {
    x64_emit_u32(a, (uint32_t)(v & UINT32_MAX));
    x64_emit_u32(a, (uint32_t)(v >> 32));
}

size_t x64_text_len(const X64Asm *a) { return a->text_len; }

static size_t x_align_up(size_t v, size_t align) {
    if (align <= 1u) {
        return v;
    }
    return (v + align - 1u) / align * align;
}

static uint32_t x_new_label(X64Asm *a) {
    uint32_t id;
    X64Label *nl;
    size_t nc;
    if (a->nlabels == a->labels_cap) {
        nc = a->labels_cap == 0 ? 64u : a->labels_cap * 2u;
        nl = (X64Label *)realloc(a->labels, nc * sizeof(X64Label));
        if (nl == NULL) {
            x_fail(a);
            return 0;
        }
        a->labels = nl;
        a->labels_cap = nc;
    }
    id = (uint32_t)a->nlabels;
    a->labels[a->nlabels].offset = 0;
    a->labels[a->nlabels].bound = false;
    a->nlabels++;
    return id;
}

uint32_t x64_new_label(X64Asm *a) { return x_new_label(a); }

void x64_bind_label(X64Asm *a, uint32_t label) {
    if (a->failed || (size_t)label >= a->nlabels) {
        x_fail(a);
        return;
    }
    a->labels[label].offset = a->text_len;
    a->labels[label].bound = true;
}

void x64_add_fixup(X64Asm *a, size_t off, uint32_t label, X64FixupKind kind) {
    X64Fixup *nf;
    size_t nc;
    if (a->nfixups == a->fixups_cap) {
        nc = a->fixups_cap == 0 ? 64u : a->fixups_cap * 2u;
        nf = (X64Fixup *)realloc(a->fixups, nc * sizeof(X64Fixup));
        if (nf == NULL) {
            x_fail(a);
            return;
        }
        a->fixups = nf;
        a->fixups_cap = nc;
    }
    a->fixups[a->nfixups].offset = off;
    a->fixups[a->nfixups].label = label;
    a->fixups[a->nfixups].kind = kind;
    a->nfixups++;
}

void x64_add_reloc(X64Asm *a, size_t off, uint32_t sym, uint32_t type,
                   int64_t addend) {
    X64Reloc *nr;
    size_t nc;
    if (a->nrelocs == a->relocs_cap) {
        nc = a->relocs_cap == 0 ? 64u : a->relocs_cap * 2u;
        nr = (X64Reloc *)realloc(a->relocs, nc * sizeof(X64Reloc));
        if (nr == NULL) {
            x_fail(a);
            return;
        }
        a->relocs = nr;
        a->relocs_cap = nc;
    }
    a->relocs[a->nrelocs].offset = off;
    a->relocs[a->nrelocs].sym = sym;
    a->relocs[a->nrelocs].type = type;
    a->relocs[a->nrelocs].addend = addend;
    a->nrelocs++;
}

static uint32_t x_add_sym_raw(X64Asm *a, const char *name, uint8_t bind,
                              uint8_t type, uint8_t vis) {
    X64Sym *ns;
    size_t nc;
    size_t n;
    char *copy;
    if (a->nsyms == a->syms_cap) {
        nc = a->syms_cap == 0 ? 64u : a->syms_cap * 2u;
        ns = (X64Sym *)realloc(a->syms, nc * sizeof(X64Sym));
        if (ns == NULL) {
            x_fail(a);
            return 0;
        }
        a->syms = ns;
        a->syms_cap = nc;
    }
    n = strlen(name) + 1u;
    copy = (char *)malloc(n);
    if (copy == NULL) {
        x_fail(a);
        return 0;
    }
    memcpy(copy, name, n);
    memset(&a->syms[a->nsyms], 0, sizeof(X64Sym));
    a->syms[a->nsyms].name = copy;
    a->syms[a->nsyms].bind = bind;
    a->syms[a->nsyms].type = type;
    a->syms[a->nsyms].vis = vis;
    return (uint32_t)a->nsyms++;
}

uint32_t x64_undef_sym(X64Asm *a, const char *name) {
    size_t i;
    for (i = 0; i < a->nsyms; i++) {
        if (a->syms[i].section == 0 && strcmp(a->syms[i].name, name) == 0) {
            return (uint32_t)i;
        }
    }
    return x_add_sym_raw(a, name, XSYM_GLOBAL, XSYM_TYPE_NOTYPE,
                         XSYM_VIS_DEFAULT);
}

uint32_t x64_new_func_sym(X64Asm *a, const char *name, XSymBind bind) {
    uint32_t id = x_add_sym_raw(a, name, (uint8_t)bind, XSYM_TYPE_FUNC,
                                XSYM_VIS_DEFAULT);
    if (a->failed) {
        return 0;
    }
    a->syms[id].section = 1;
    return id;
}

void x64_define_func_sym(X64Asm *a, uint32_t sym, size_t offset, size_t size) {
    if (a->failed || (size_t)sym >= a->nsyms) {
        x_fail(a);
        return;
    }
    a->syms[sym].section = 1;
    a->syms[sym].offset = offset;
    a->syms[sym].size = size;
}

static uint32_t x_data_sym_common(X64Asm *a, const char *name,
                                  const void *data, size_t len, size_t align,
                                  bool is_const) {
    uint8_t **buf;
    size_t *lenp;
    size_t *capp;
    size_t off;
    size_t nc;
    uint8_t *tmp;
    if (align == 0) {
        align = 1;
    }
    if (is_const) {
        buf = &a->rodata;
        lenp = &a->rodata_len;
        capp = &a->rodata_cap;
    } else {
        buf = &a->data;
        lenp = &a->data_len;
        capp = &a->data_cap;
    }
    off = x_align_up(*lenp, align);
    if (off > SIZE_MAX - len) {
        x_fail(a);
        return 0;
    }
    if (!x_reserve_u8(buf, capp, off + len + 1u)) {
        x_fail(a);
        return 0;
    }
    if (off > *lenp) {
        memset(*buf + *lenp, 0, off - *lenp);
    }
    if (len > 0 && data != NULL) {
        memcpy(*buf + off, data, len);
    }
    if (len == 0) {
        (*buf)[off] = 0;
    }
    *lenp = off + (len == 0 ? 1u : len);
    (void)nc;
    (void)tmp;
    {
        uint32_t id = x_add_sym_raw(a, name, XSYM_LOCAL, XSYM_TYPE_OBJECT,
                                    XSYM_VIS_DEFAULT);
        if (a->failed) {
            return 0;
        }
        a->syms[id].section = is_const ? 2u : 3u;
        a->syms[id].offset = off;
        a->syms[id].size = len == 0 ? 1u : len;
        return id;
    }
}

uint32_t x64_rodata_sym(X64Asm *a, const char *name, const void *data,
                        size_t len, size_t align) {
    return x_data_sym_common(a, name, data, len, align, true);
}

uint32_t x64_data_sym(X64Asm *a, const char *name, const void *data,
                      size_t len, size_t align) {
    return x_data_sym_common(a, name, data, len, align, false);
}

uint32_t x64_bss_sym(X64Asm *a, const char *name, size_t size, size_t align) {
    uint32_t id;
    uint64_t off;
    if (align == 0) {
        align = 1;
    }
    off = ((a->bss_len + (uint64_t)align - 1u) / (uint64_t)align) *
          (uint64_t)align;
    if (off + (uint64_t)size < off) {
        x_fail(a);
        return 0;
    }
    id = x_add_sym_raw(a, name, XSYM_LOCAL, XSYM_TYPE_OBJECT,
                       XSYM_VIS_DEFAULT);
    if (a->failed) {
        return 0;
    }
    a->syms[id].section = 4u;
    a->syms[id].offset = off;
    a->syms[id].size = size == 0 ? 1u : (uint64_t)size;
    a->bss_len = off + (uint64_t)(size == 0 ? 1u : size);
    return id;
}

uint32_t x64_tls_sym(X64Asm *a, const char *name, const void *data,
                     size_t len, size_t align) {
    size_t off;
    size_t bytes = len == 0 ? 1u : len;
    if (align == 0) {
        align = 1;
    }
    off = x_align_up(a->tdata_len, align);
    if (off > SIZE_MAX - bytes ||
        !x_reserve_u8(&a->tdata, &a->tdata_cap, off + bytes)) {
        x_fail(a);
        return 0;
    }
    if (off > a->tdata_len) {
        memset(a->tdata + a->tdata_len, 0, off - a->tdata_len);
    }
    if (len > 0 && data != NULL) {
        memcpy(a->tdata + off, data, len);
    } else {
        memset(a->tdata + off, 0, bytes);
    }
    a->tdata_len = off + bytes;
    {
        uint32_t id = x_add_sym_raw(a, name, XSYM_LOCAL, XSYM_TYPE_TLS,
                                    XSYM_VIS_DEFAULT);
        if (a->failed) {
            return 0;
        }
        a->syms[id].section = 10u;
        a->syms[id].offset = off;
        a->syms[id].size = len;
        return id;
    }
}

/* ------------------------------------------------------------------ */
/* Encoding primitives                                                 */
/* ------------------------------------------------------------------ */

static void x_rex(X64Asm *a, bool w, uint32_t r, uint32_t b) {
    uint8_t rex = 0x40u;
    if (w) {
        rex |= 0x08u;
    }
    if (r >= 8u) {
        rex |= 0x04u;
    }
    if (b >= 8u) {
        rex |= 0x01u;
    }
    if (rex != 0x40u) {
        x_text_u8(a, rex);
    }
}

static void x_modrm_rr(X64Asm *a, uint32_t reg, uint32_t rm) {
    x_text_u8(a, (uint8_t)(0xC0u | ((reg & 7u) << 3) | (rm & 7u)));
}

static void x_modrm_mem(X64Asm *a, uint32_t reg, uint32_t base, int32_t disp) {
    uint32_t rm = base & 7u;
    x_text_u8(a, (uint8_t)(0x80u | ((reg & 7u) << 3) | rm));
    if (rm == 4u) {
        x_text_u8(a, 0x24u);
    }
    x64_emit_u32(a, (uint32_t)disp);
}

static void x_emit_disp_fixup(X64Asm *a, uint32_t label) {
    size_t off = a->text_len;
    x64_emit_u32(a, 0u);
    x64_add_fixup(a, off, label, X64_FIXUP_REL32);
}

static void x_emit_disp_reloc(X64Asm *a, uint32_t sym, uint32_t type) {
    size_t off = a->text_len;
    x64_emit_u32(a, 0u);
    x64_add_reloc(a, off, sym, type, -4);
}

void x64_jmp_label(X64Asm *a, uint32_t label) {
    x_text_u8(a, 0xE9u);
    x_emit_disp_fixup(a, label);
}

void x64_jcc_label(X64Asm *a, XCond cond, uint32_t label) {
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, (uint8_t)(0x80 | (uint8_t)cond));
    x_emit_disp_fixup(a, label);
}

void x64_call_label(X64Asm *a, uint32_t label) {
    x_text_u8(a, 0xE8u);
    x_emit_disp_fixup(a, label);
}

void x64_call_sym(X64Asm *a, uint32_t sym) {
    x_text_u8(a, 0xE8u);
    x_emit_disp_reloc(a, sym, X64_R_X86_64_PLT32);
}

void x64_call_reg(X64Asm *a, XReg reg) {
    if (reg >= 8) {
        x_text_u8(a, 0x41u);
    }
    x_text_u8(a, 0xFFu);
    x_text_u8(a, (uint8_t)(0xD0u | ((unsigned)reg & 7u)));
}

void x64_lea_label(X64Asm *a, XReg dst, uint32_t label) {
    x_rex(a, true, dst, 0);
    x_text_u8(a, 0x8Du);
    x_text_u8(a, (uint8_t)(((dst & 7) << 3) | 0x05));
    x_emit_disp_fixup(a, label);
}

void x64_lea_sym(X64Asm *a, XReg dst, uint32_t sym) {
    x_rex(a, true, dst, 0);
    x_text_u8(a, 0x8Du);
    x_text_u8(a, (uint8_t)(((dst & 7) << 3) | 0x05));
    x_emit_disp_reloc(a, sym, X64_R_X86_64_PC32);
}

void x64_tls_addr(X64Asm *a, XReg dst, uint32_t sym) {
    size_t off;
    if ((size_t)sym < a->nsyms && a->syms[sym].section == 0) {
        a->syms[sym].type = XSYM_TYPE_TLS;
    }
    /* movq %fs:0, dst */
    x_text_u8(a, 0x64u);
    x_rex(a, true, dst, 0);
    x_text_u8(a, 0x8Bu);
    x_text_u8(a, (uint8_t)(((dst & 7) << 3) | 0x04u));
    x_text_u8(a, 0x25u);
    x64_emit_u32(a, 0u);
    /* addq $tpoff, dst with the relocation on the imm32 field. */
    x_rex(a, true, 0, dst);
    x_text_u8(a, 0x81u);
    x_modrm_rr(a, 0, dst);
    off = a->text_len;
    x64_emit_u32(a, 0u);
    x64_add_reloc(a, off, sym, X64_R_X86_64_TPOFF32, 0);
}

void x64_push(X64Asm *a, XReg reg) {
    if (reg >= 8) {
        x_text_u8(a, 0x41u);
    }
    x_text_u8(a, (uint8_t)(0x50u + ((unsigned)reg & 7u)));
}

void x64_pop(X64Asm *a, XReg reg) {
    if (reg >= 8) {
        x_text_u8(a, 0x41u);
    }
    x_text_u8(a, (uint8_t)(0x58u + ((unsigned)reg & 7u)));
}

void x64_enter_frame(X64Asm *a, uint32_t frame_size) {
    x64_push(a, XRBP);
    x64_mov_rr(a, true, XRBP, XRSP);
    x64_alu_ri32(a, 5u, true, XRSP, (int32_t)frame_size);
}

void x64_leave(X64Asm *a) { x_text_u8(a, 0xC9u); }
void x64_ret(X64Asm *a) { x_text_u8(a, 0xC3u); }

void x64_mov_rr(X64Asm *a, bool is64, XReg dst, XReg src) {
    x_rex(a, is64, src, dst);
    x_text_u8(a, 0x89u);
    x_modrm_rr(a, src, dst);
}

void x64_mov_ri64(X64Asm *a, XReg dst, uint64_t imm) {
    x_rex(a, true, 0, dst);
    x_text_u8(a, (uint8_t)(0xB8u + ((unsigned)dst & 7u)));
    x64_emit_u64(a, imm);
}

void x64_mov_ri32(X64Asm *a, XReg dst, uint32_t imm) {
    x_rex(a, false, 0, dst);
    x_text_u8(a, (uint8_t)(0xB8u + ((unsigned)dst & 7u)));
    x64_emit_u32(a, imm);
}

void x64_mov_rm(X64Asm *a, bool is64, XReg dst, XReg base, int32_t disp) {
    x_rex(a, is64, dst, base);
    x_text_u8(a, 0x8Bu);
    x_modrm_mem(a, dst, base, disp);
}

void x64_mov_mr(X64Asm *a, bool is64, XReg base, int32_t disp, XReg src) {
    x_rex(a, is64, src, base);
    x_text_u8(a, 0x89u);
    x_modrm_mem(a, src, base, disp);
}

void x64_mov_m8_ri8(X64Asm *a, XReg base, int32_t disp, uint8_t imm) {
    x_rex(a, false, 0, base);
    x_text_u8(a, 0xC6u);
    x_modrm_mem(a, 0, base, disp);
    x_text_u8(a, imm);
}

void x64_mov_m32_ri32(X64Asm *a, XReg base, int32_t disp, uint32_t imm) {
    x_rex(a, false, 0, base);
    x_text_u8(a, 0xC7u);
    x_modrm_mem(a, 0, base, disp);
    x64_emit_u32(a, imm);
}

void x64_mov_m64_ri32(X64Asm *a, XReg base, int32_t disp, int32_t imm) {
    x_rex(a, true, 0, base);
    x_text_u8(a, 0xC7u);
    x_modrm_mem(a, 0, base, disp);
    x64_emit_u32(a, (uint32_t)imm);
}

void x64_movzx_r32_m8(X64Asm *a, XReg dst, XReg base, int32_t disp) {
    x_rex(a, false, dst, base);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0xB6u);
    x_modrm_mem(a, dst, base, disp);
}

void x64_movsxd_r64_m32(X64Asm *a, XReg dst, XReg base, int32_t disp) {
    x_rex(a, true, dst, base);
    x_text_u8(a, 0x63u);
    x_modrm_mem(a, dst, base, disp);
}

void x64_mov_m8_r8(X64Asm *a, XReg base, int32_t disp, XReg src) {
    /* Force a REX prefix when using spl/bpl/sil/dil or r8b..r15b. */
    if (src >= 4 || base >= 8) {
        uint8_t rex = 0x40u;
        if (src >= 8) {
            rex |= 0x04u;
        }
        if (base >= 8) {
            rex |= 0x01u;
        }
        x_text_u8(a, rex);
    }
    x_text_u8(a, 0x88u);
    x_modrm_mem(a, src, base, disp);
}

void x64_lea(X64Asm *a, XReg dst, XReg base, int32_t disp) {
    x_rex(a, true, dst, base);
    x_text_u8(a, 0x8Du);
    x_modrm_mem(a, dst, base, disp);
}

void x64_alu_rr(X64Asm *a, uint8_t opcode, bool is64, XReg dst, XReg src) {
    x_rex(a, is64, src, dst);
    x_text_u8(a, opcode);
    x_modrm_rr(a, src, dst);
}

void x64_alu_ri32(X64Asm *a, uint8_t ext, bool is64, XReg dst, int32_t imm) {
    x_rex(a, is64, 0, dst);
    x_text_u8(a, 0x81u);
    x_modrm_rr(a, ext, dst);
    x64_emit_u32(a, (uint32_t)imm);
}

void x64_test_rr(X64Asm *a, bool is64, XReg a_reg, XReg b_reg) {
    x_rex(a, is64, b_reg, a_reg);
    x_text_u8(a, 0x85u);
    x_modrm_rr(a, b_reg, a_reg);
}

void x64_cmp_rr(X64Asm *a, bool is64, XReg lhs, XReg rhs) {
    x_rex(a, is64, rhs, lhs);
    x_text_u8(a, 0x39u);
    x_modrm_rr(a, rhs, lhs);
}

void x64_cmp_ri32(X64Asm *a, bool is64, XReg lhs, int32_t imm) {
    x_rex(a, is64, 0, lhs);
    x_text_u8(a, 0x81u);
    x_modrm_rr(a, 7, lhs);
    x64_emit_u32(a, (uint32_t)imm);
}

void x64_cmp_m8_ri8(X64Asm *a, XReg base, int32_t disp, uint8_t imm) {
    x_rex(a, false, 0, base);
    x_text_u8(a, 0x80u);
    x_modrm_mem(a, 7, base, disp);
    x_text_u8(a, imm);
}

void x64_imul_rr(X64Asm *a, bool is64, XReg dst, XReg src) {
    x_rex(a, is64, dst, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0xAFu);
    x_modrm_rr(a, dst, src);
}

void x64_neg(X64Asm *a, bool is64, XReg reg) {
    x_rex(a, is64, 0, reg);
    x_text_u8(a, 0xF7u);
    x_modrm_rr(a, 3, reg);
}

void x64_not(X64Asm *a, bool is64, XReg reg) {
    x_rex(a, is64, 0, reg);
    x_text_u8(a, 0xF7u);
    x_modrm_rr(a, 2, reg);
}

void x64_shift_cl(X64Asm *a, uint8_t ext, bool is64, XReg dst) {
    x_rex(a, is64, 0, dst);
    x_text_u8(a, 0xD3u);
    x_modrm_rr(a, ext, dst);
}

void x64_shift_imm8(X64Asm *a, uint8_t ext, bool is64, XReg dst, uint8_t imm) {
    x_rex(a, is64, 0, dst);
    x_text_u8(a, 0xC1u);
    x_modrm_rr(a, ext, dst);
    x_text_u8(a, imm);
}

void x64_cdq(X64Asm *a) { x_text_u8(a, 0x99u); }

void x64_cqo(X64Asm *a) {
    x_text_u8(a, 0x48u);
    x_text_u8(a, 0x99u);
}

void x64_idiv(X64Asm *a, bool is64, XReg src) {
    x_rex(a, is64, 0, src);
    x_text_u8(a, 0xF7u);
    x_modrm_rr(a, 7, src);
}

void x64_div(X64Asm *a, bool is64, XReg src) {
    x_rex(a, is64, 0, src);
    x_text_u8(a, 0xF7u);
    x_modrm_rr(a, 6, src);
}

void x64_setcc(X64Asm *a, XCond cond, XReg dst8) {
    if (dst8 >= 4) {
        uint8_t rex = 0x40u;
        if (dst8 >= 8) {
            rex |= 0x01u;
        }
        x_text_u8(a, rex);
    }
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, (uint8_t)(0x90u + (uint8_t)cond));
    x_modrm_rr(a, 0, dst8);
}

void x64_mfence(X64Asm *a) {
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0xAEu);
    x_text_u8(a, 0xF0u);
}

void x64_ud2(X64Asm *a) {
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x0Bu);
}

void x64_rep_movsb(X64Asm *a) {
    x_text_u8(a, 0xF3u);
    x_text_u8(a, 0xA4u);
}

void x64_rep_stosb(X64Asm *a) {
    x_text_u8(a, 0xF3u);
    x_text_u8(a, 0xAAu);
}

void x64_cld(X64Asm *a) { x_text_u8(a, 0xFCu); }
void x64_std(X64Asm *a) { x_text_u8(a, 0xFDu); }

static void x_sse_prefix_rex(X64Asm *a, uint8_t prefix, bool w, uint32_t reg,
                             uint32_t base) {
    if (prefix != 0u) {
        x_text_u8(a, prefix);
    }
    if (w || reg >= 8u || base >= 8u) {
        uint8_t rex = 0x40u;
        if (w) {
            rex |= 0x08u;
        }
        if (reg >= 8u) {
            rex |= 0x04u;
        }
        if (base >= 8u) {
            rex |= 0x01u;
        }
        x_text_u8(a, rex);
    }
}

void x64_movss_load(X64Asm *a, uint8_t xmm, XReg base, int32_t disp) {
    x_sse_prefix_rex(a, 0xF3u, false, xmm, base);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x10u);
    x_modrm_mem(a, xmm, base, disp);
}

void x64_movss_store(X64Asm *a, XReg base, int32_t disp, uint8_t xmm) {
    x_sse_prefix_rex(a, 0xF3u, false, xmm, base);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x11u);
    x_modrm_mem(a, xmm, base, disp);
}

void x64_movsd_load(X64Asm *a, uint8_t xmm, XReg base, int32_t disp) {
    x_sse_prefix_rex(a, 0xF2u, false, xmm, base);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x10u);
    x_modrm_mem(a, xmm, base, disp);
}

void x64_movsd_store(X64Asm *a, XReg base, int32_t disp, uint8_t xmm) {
    x_sse_prefix_rex(a, 0xF2u, false, xmm, base);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x11u);
    x_modrm_mem(a, xmm, base, disp);
}

void x64_movq_load(X64Asm *a, uint8_t xmm, XReg base, int32_t disp) {
    x_sse_prefix_rex(a, 0xF3u, false, xmm, base);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x7Eu);
    x_modrm_mem(a, xmm, base, disp);
}

void x64_movq_store(X64Asm *a, XReg base, int32_t disp, uint8_t xmm) {
    x_sse_prefix_rex(a, 0x66u, false, xmm, base);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0xD6u);
    x_modrm_mem(a, xmm, base, disp);
}

void x64_movd_xmm_gpr(X64Asm *a, uint8_t xmm, XReg src) {
    x_sse_prefix_rex(a, 0x66u, false, xmm, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x6Eu);
    x_modrm_rr(a, xmm, src);
}

void x64_movd_gpr_xmm(X64Asm *a, XReg dst, uint8_t xmm) {
    x_sse_prefix_rex(a, 0x66u, false, xmm, dst);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x7Eu);
    x_modrm_rr(a, xmm, dst);
}

void x64_movq_xmm_gpr(X64Asm *a, uint8_t xmm, XReg src) {
    x_sse_prefix_rex(a, 0x66u, true, xmm, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x6Eu);
    x_modrm_rr(a, xmm, src);
}

void x64_movq_gpr_xmm(X64Asm *a, XReg dst, uint8_t xmm) {
    x_sse_prefix_rex(a, 0x66u, true, xmm, dst);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x7Eu);
    x_modrm_rr(a, xmm, dst);
}

void x64_sse_arith(X64Asm *a, uint8_t prefix, uint8_t opcode, uint8_t dst,
                   uint8_t src) {
    x_sse_prefix_rex(a, prefix, false, dst, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, opcode);
    x_modrm_rr(a, dst, src);
}

void x64_ucomiss(X64Asm *a, uint8_t lhs, uint8_t rhs) {
    x_sse_prefix_rex(a, 0x00u, false, lhs, rhs);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x2Eu);
    x_modrm_rr(a, lhs, rhs);
}

void x64_ucomisd(X64Asm *a, uint8_t lhs, uint8_t rhs) {
    x_text_u8(a, 0x66u);
    if (lhs >= 8 || rhs >= 8) {
        uint8_t rex = 0x40u;
        if (lhs >= 8) {
            rex |= 0x04u;
        }
        if (rhs >= 8) {
            rex |= 0x01u;
        }
        x_text_u8(a, rex);
    }
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x2Eu);
    x_modrm_rr(a, lhs, rhs);
}

void x64_cvtsi2ss(X64Asm *a, bool is64, uint8_t xmm, XReg src) {
    x_sse_prefix_rex(a, 0xF3u, is64, xmm, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x2Au);
    x_modrm_rr(a, xmm, src);
}

void x64_cvtsi2sd(X64Asm *a, bool is64, uint8_t xmm, XReg src) {
    x_sse_prefix_rex(a, 0xF2u, is64, xmm, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x2Au);
    x_modrm_rr(a, xmm, src);
}

void x64_cvttss2si(X64Asm *a, bool is64, XReg dst, uint8_t xmm) {
    x_sse_prefix_rex(a, 0xF3u, is64, dst, xmm);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x2Cu);
    x_modrm_rr(a, dst, xmm);
}

void x64_cvttsd2si(X64Asm *a, bool is64, XReg dst, uint8_t xmm) {
    x_sse_prefix_rex(a, 0xF2u, is64, dst, xmm);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x2Cu);
    x_modrm_rr(a, dst, xmm);
}

void x64_cvtss2sd(X64Asm *a, uint8_t dst, uint8_t src) {
    x_sse_prefix_rex(a, 0xF3u, false, dst, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x5Au);
    x_modrm_rr(a, dst, src);
}

void x64_cvtsd2ss(X64Asm *a, uint8_t dst, uint8_t src) {
    x_sse_prefix_rex(a, 0xF2u, false, dst, src);
    x_text_u8(a, 0x0Fu);
    x_text_u8(a, 0x5Au);
    x_modrm_rr(a, dst, src);
}

/* ------------------------------------------------------------------ */
/* ELF64 relocatable object writer                                     */
/* ------------------------------------------------------------------ */

typedef struct EBuf {
    uint8_t *data;
    size_t len;
    size_t cap;
    bool failed;
} EBuf;

static void eb_reserve(EBuf *b, size_t extra) {
    size_t need = b->len + extra;
    size_t nc;
    uint8_t *tmp;
    if (b->failed) {
        return;
    }
    if (need <= b->cap) {
        return;
    }
    nc = b->cap == 0 ? 256u : b->cap;
    while (nc < need) {
        nc *= 2u;
    }
    tmp = (uint8_t *)realloc(b->data, nc);
    if (tmp == NULL) {
        b->failed = true;
        return;
    }
    b->data = tmp;
    b->cap = nc;
}

static void eb_bytes(EBuf *b, const void *data, size_t len) {
    eb_reserve(b, len);
    if (b->failed || len == 0) {
        return;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
}

static void eb_u8(EBuf *b, uint8_t v) { eb_bytes(b, &v, 1u); }

static void eb_u16(EBuf *b, uint16_t v) {
    uint8_t tmp[2];
    tmp[0] = (uint8_t)(v & 0xFFu);
    tmp[1] = (uint8_t)(v >> 8);
    eb_bytes(b, tmp, 2u);
}

static void eb_u32(EBuf *b, uint32_t v) {
    uint8_t tmp[4];
    tmp[0] = (uint8_t)(v & 0xFFu);
    tmp[1] = (uint8_t)((v >> 8) & 0xFFu);
    tmp[2] = (uint8_t)((v >> 16) & 0xFFu);
    tmp[3] = (uint8_t)((v >> 24) & 0xFFu);
    eb_bytes(b, tmp, 4u);
}

static void eb_u64(EBuf *b, uint64_t v) {
    eb_u32(b, (uint32_t)(v & UINT32_MAX));
    eb_u32(b, (uint32_t)(v >> 32));
}

static void eb_zero(EBuf *b, size_t n) {
    size_t i;
    for (i = 0; i < n; i++) {
        eb_u8(b, 0);
    }
}

static size_t eb_align(EBuf *b, size_t align) {
    size_t pad = (align - (b->len % align)) % align;
    eb_zero(b, pad);
    return b->len;
}

static void eb_uleb128(EBuf *b, uint64_t v) {
    do {
        uint8_t byte = (uint8_t)(v & 0x7Fu);
        v >>= 7u;
        if (v != 0u) {
            byte |= 0x80u;
        }
        eb_u8(b, byte);
    } while (v != 0u);
}

static void eb_sleb128(EBuf *b, int64_t v) {
    uint64_t uv = (uint64_t)v;
    uint64_t sign_fill = (uv >> 63u) ? ~UINT64_C(0) : UINT64_C(0);
    for (;;) {
        uint8_t byte = (uint8_t)(uv & 0x7Fu);
        uint64_t next = (uv >> 7u) | (sign_fill << 57u);
        bool done = (next == UINT64_C(0) && (byte & 0x40u) == 0u) ||
                    (next == ~UINT64_C(0) && (byte & 0x40u) != 0u);
        if (!done) {
            byte |= 0x80u;
        }
        eb_u8(b, byte);
        if (done) {
            break;
        }
        uv = next;
    }
}

static void eb_patch_u32(EBuf *b, size_t off, uint32_t v) {
    if (b->failed || off + 4u > b->len) {
        b->failed = true;
        return;
    }
    b->data[off] = (uint8_t)(v & 0xFFu);
    b->data[off + 1u] = (uint8_t)((v >> 8) & 0xFFu);
    b->data[off + 2u] = (uint8_t)((v >> 16) & 0xFFu);
    b->data[off + 3u] = (uint8_t)((v >> 24) & 0xFFu);
}

typedef struct SymFinal {
    X64Sym *sym;
    uint32_t new_index;
    uint32_t name_off;
} SymFinal;

static bool blob_append(uint8_t **buf, size_t *len, size_t *cap,
                        const void *data, size_t n, bool *failed) {
    if (*failed) {
        return false;
    }
    if (*len + n > *cap) {
        size_t nc = *cap == 0 ? 256u : *cap;
        uint8_t *tmp;
        while (nc < *len + n) {
            if (nc > SIZE_MAX / 2u) {
                *failed = true;
                return false;
            }
            nc *= 2u;
        }
        tmp = (uint8_t *)realloc(*buf, nc);
        if (tmp == NULL) {
            *failed = true;
            return false;
        }
        *buf = tmp;
        *cap = nc;
    }
    if (n > 0 && data != NULL) {
        memcpy(*buf + *len, data, n);
    } else if (n > 0) {
        memset(*buf + *len, 0, n);
    }
    *len += n;
    return true;
}

static bool strtab_add(uint8_t **buf, size_t *len, size_t *cap,
                       const char *s, uint32_t *out_off, bool *failed) {
    size_t n = strlen(s) + 1u;
    if (*len + n > 0xFFFFFFFFu) {
        *failed = true;
        return false;
    }
    *out_off = (uint32_t)*len;
    return blob_append(buf, len, cap, s, n, failed);
}

static uint32_t text_get_u32(const X64Asm *a, size_t off) {
    return (uint32_t)a->text[off] | ((uint32_t)a->text[off + 1u] << 8) |
           ((uint32_t)a->text[off + 2u] << 16) |
           ((uint32_t)a->text[off + 3u] << 24);
}

static void text_put_u32(X64Asm *a, size_t off, uint32_t u) {
    a->text[off] = (uint8_t)(u & 0xFFu);
    a->text[off + 1u] = (uint8_t)((u >> 8) & 0xFFu);
    a->text[off + 2u] = (uint8_t)((u >> 16) & 0xFFu);
    a->text[off + 3u] = (uint8_t)((u >> 24) & 0xFFu);
}

/* Resolve one internal label reference. The caller has checked that the four
 * bytes at f->offset exist. Returns false when the target is out of range. */
static bool patch_fixup(X64Asm *a, const X64Fixup *f, size_t target) {
    size_t off = f->offset;
    int64_t delta = (int64_t)target - (int64_t)off;
    switch (f->kind) {
    case X64_FIXUP_REL32:
        delta -= 4;
        if (delta < INT32_MIN || delta > INT32_MAX) {
            return false;
        }
        text_put_u32(a, off, (uint32_t)(int32_t)delta);
        return true;
    case X64_FIXUP_A64_B26:
        if ((delta & 3) != 0 || delta < -(INT64_C(1) << 27) ||
            delta >= (INT64_C(1) << 27)) {
            return false;
        }
        text_put_u32(a, off, text_get_u32(a, off) |
                                 ((uint32_t)(delta / 4) & 0x03FFFFFFu));
        return true;
    case X64_FIXUP_A64_B19:
        if ((delta & 3) != 0 || delta < -(INT64_C(1) << 20) ||
            delta >= (INT64_C(1) << 20)) {
            return false;
        }
        text_put_u32(a, off, text_get_u32(a, off) |
                                 (((uint32_t)(delta / 4) & 0x7FFFFu) << 5));
        return true;
    case X64_FIXUP_A64_LEA32: {
        uint32_t u;
        delta += 4;
        if (delta < INT32_MIN || delta > INT32_MAX || off + 8u > a->text_len) {
            return false;
        }
        u = (uint32_t)(int32_t)delta;
        text_put_u32(a, off, text_get_u32(a, off) | ((u & 0xFFFFu) << 5));
        text_put_u32(a, off + 4u,
                     text_get_u32(a, off + 4u) | ((u >> 16) << 5));
        return true;
    }
    }
    return false;
}

bool x64_finish_object(X64Asm *a, uint8_t **out, size_t *out_len,
                       const char **err) {
    size_t i;
    uint32_t *sym_map = NULL;
    SymFinal *finals = NULL;
    size_t nfinals = 0;
    uint8_t *strtab = NULL;
    size_t strtab_len = 0;
    size_t strtab_cap = 0;
    uint8_t *shstrtab = NULL;
    size_t shstr_len = 0;
    size_t shstr_cap = 0;
    bool s_failed = false;
    EBuf symtab;
    EBuf rela;
    EBuf dbg_line;
    EBuf rela_dbg;
    EBuf file;
    uint32_t sh_name[13];
    uint64_t sh_offset[13];
    uint64_t sh_size[13];
    uint32_t sec_strtab_idx;
    uint32_t nlocals_total;
    uint64_t shoff;
    size_t p;
    bool has_debug = (a->debug_file != NULL && a->nlines > 0u);
    uint32_t text_sec_sym = UINT32_MAX;
    memset(sh_offset, 0, sizeof(sh_offset));
    memset(sh_size, 0, sizeof(sh_size));
    memset(sh_name, 0, sizeof(sh_name));
    const char *sec_names[13] = {
        "", ".text", ".rodata", ".data", ".bss", ".symtab", ".strtab",
        ".shstrtab", ".rela.text", ".note.GNU-stack", ".tdata",
        ".debug_line", ".rela.debug_line"
    };
    memset(&symtab, 0, sizeof(symtab));
    memset(&rela, 0, sizeof(rela));
    memset(&dbg_line, 0, sizeof(dbg_line));
    memset(&rela_dbg, 0, sizeof(rela_dbg));
    memset(&file, 0, sizeof(file));
    *out = NULL;
    *out_len = 0;
    if (err != NULL) {
        *err = NULL;
    }
    if (a->failed) {
        if (err != NULL) {
            *err = "native assembler out of memory";
        }
        return false;
    }
    /* Patch internal relative fixups. */
    for (i = 0; i < a->nfixups; i++) {
        uint32_t label = a->fixups[i].label;
        size_t off = a->fixups[i].offset;
        if ((size_t)label >= a->nlabels || !a->labels[label].bound ||
            off + 4u > a->text_len) {
            if (err != NULL) {
                *err = "unbound internal native label";
            }
            return false;
        }
        if (!patch_fixup(a, &a->fixups[i], a->labels[label].offset)) {
            if (err != NULL) {
                *err = "native branch target out of range";
            }
            return false;
        }
    }
    /* Ensure a local .text section symbol exists for .rela.debug_line. */
    if (has_debug) {
        for (i = 0; i < a->nsyms; i++) {
            if (a->syms[i].bind == XSYM_LOCAL &&
                a->syms[i].type == XSYM_TYPE_SECTION &&
                a->syms[i].section == 1u) {
                text_sec_sym = (uint32_t)i;
                break;
            }
        }
        if (text_sec_sym == UINT32_MAX) {
            text_sec_sym = x_add_sym_raw(a, "", XSYM_LOCAL,
                                         XSYM_TYPE_SECTION, XSYM_VIS_DEFAULT);
            if (a->failed) {
                if (err != NULL) {
                    *err = "native object out of memory";
                }
                return false;
            }
            a->syms[text_sec_sym].section = 1u;
            a->syms[text_sec_sym].offset = 0u;
            a->syms[text_sec_sym].size = 0u;
        }
    }
    /* Order symbols: locals first, then globals/weak. */
    sym_map = (uint32_t *)calloc(a->nsyms == 0 ? 1u : a->nsyms,
                                 sizeof(uint32_t));
    finals = (SymFinal *)calloc(a->nsyms + 1u, sizeof(SymFinal));
    if (sym_map == NULL || finals == NULL) {
        free(sym_map);
        free(finals);
        if (err != NULL) {
            *err = "native object out of memory";
        }
        return false;
    }
    nfinals = 1u; /* null symbol */
    for (i = 0; i < a->nsyms; i++) {
        if (a->syms[i].bind == XSYM_LOCAL) {
            sym_map[i] = (uint32_t)nfinals;
            finals[nfinals].sym = &a->syms[i];
            nfinals++;
        }
    }
    nlocals_total = (uint32_t)nfinals;
    for (i = 0; i < a->nsyms; i++) {
        if (a->syms[i].bind != XSYM_LOCAL) {
            sym_map[i] = (uint32_t)nfinals;
            finals[nfinals].sym = &a->syms[i];
            nfinals++;
        }
    }
    /* Build string tables. */
    blob_append(&strtab, &strtab_len, &strtab_cap, "", 1u, &s_failed);
    for (i = 1u; i < nfinals; i++) {
        if (finals[i].sym->name[0] == '\0') {
            finals[i].name_off = 0u;
        } else if (!strtab_add(&strtab, &strtab_len, &strtab_cap,
                               finals[i].sym->name, &finals[i].name_off,
                               &s_failed)) {
            break;
        }
    }
    for (i = 0; i < 13u; i++) {
        sh_name[i] = (uint32_t)shstr_len;
        if (!blob_append(&shstrtab, &shstr_len, &shstr_cap, sec_names[i],
                         strlen(sec_names[i]) + 1u, &s_failed)) {
            break;
        }
    }
    if (s_failed) {
        free(sym_map);
        free(finals);
        free(strtab);
        free(shstrtab);
        if (err != NULL) {
            *err = "native object string table allocation failed";
        }
        return false;
    }
    /* Symbol table content. */
    eb_u32(&symtab, 0);
    eb_u8(&symtab, 0);
    eb_u8(&symtab, 0);
    eb_u16(&symtab, 0);
    eb_u64(&symtab, 0);
    eb_u64(&symtab, 0);
    for (i = 1u; i < nfinals; i++) {
        const X64Sym *s = finals[i].sym;
        uint8_t info = (uint8_t)(((uint32_t)s->bind << 4) | ((uint32_t)s->type & 0x0Fu));
        uint16_t shndx = (uint16_t)s->section;
        if (s->section == 0) {
            shndx = 0;
        }
        eb_u32(&symtab, finals[i].name_off);
        eb_u8(&symtab, info);
        eb_u8(&symtab, s->vis);
        eb_u16(&symtab, shndx);
        eb_u64(&symtab, s->offset);
        eb_u64(&symtab, s->size);
    }
    /* Relocations. */
    for (i = 0; i < a->nrelocs; i++) {
        const X64Reloc *r = &a->relocs[i];
        uint32_t symidx;
        if ((size_t)r->sym >= a->nsyms) {
            free(sym_map);
            free(finals);
            free(strtab);
            free(shstrtab);
            free(symtab.data);
            if (err != NULL) {
                *err = "invalid native relocation symbol";
            }
            return false;
        }
        symidx = sym_map[r->sym];
        eb_u64(&rela, (uint64_t)r->offset);
        eb_u64(&rela, ((uint64_t)symidx << 32) | (uint64_t)r->type);
        eb_u64(&rela, (uint64_t)r->addend);
    }
    /* Deterministic DWARF v4 .debug_line + .rela.debug_line. */
    if (has_debug) {
        static const uint8_t std_op_lens[12] = {
            0u, 1u, 1u, 1u, 1u, 0u, 0u, 0u, 1u, 0u, 0u, 1u
        };
        size_t header_len_off;
        size_t set_addr_off;
        size_t last_pc = 0u;
        uint32_t last_line = 1u;
        uint32_t last_col = 0u;
        uint32_t text_sym_idx = sym_map[text_sec_sym];

        eb_u32(&dbg_line, 0u);          /* unit_length placeholder */
        eb_u16(&dbg_line, 4u);          /* version = 4 */
        header_len_off = dbg_line.len;
        eb_u32(&dbg_line, 0u);          /* header_length placeholder */
        eb_u8(&dbg_line, 1u);           /* min_inst_len = 1 */
        eb_u8(&dbg_line, 1u);           /* max_ops_per_insn = 1 */
        eb_u8(&dbg_line, 1u);           /* default_is_stmt = 1 */
        eb_u8(&dbg_line, 0xFBu);        /* line_base = -5 */
        eb_u8(&dbg_line, 14u);          /* line_range = 14 */
        eb_u8(&dbg_line, 13u);          /* opcode_base = 13 */
        eb_bytes(&dbg_line, std_op_lens, sizeof(std_op_lens));
        eb_u8(&dbg_line, 0u);           /* include_directories (empty) */
        eb_bytes(&dbg_line, a->debug_file, strlen(a->debug_file) + 1u);
        eb_uleb128(&dbg_line, 0u);      /* dir_index = 0 */
        eb_uleb128(&dbg_line, 0u);      /* mtime = 0 (deterministic) */
        eb_uleb128(&dbg_line, 0u);      /* file_size = 0 (deterministic) */
        eb_u8(&dbg_line, 0u);           /* end of file_names */
        if (dbg_line.len - (header_len_off + 4u) <= UINT32_MAX) {
            eb_patch_u32(&dbg_line, header_len_off,
                         (uint32_t)(dbg_line.len - (header_len_off + 4u)));
        } else {
            dbg_line.failed = true;
        }

        /* DW_LNE_set_address (extended op 2, 8-byte address via reloc). */
        eb_u8(&dbg_line, 0u);
        eb_uleb128(&dbg_line, 9u);
        eb_u8(&dbg_line, 2u);
        set_addr_off = dbg_line.len;
        eb_u64(&dbg_line, 0u);
        eb_u64(&rela_dbg, (uint64_t)set_addr_off);
        eb_u64(&rela_dbg,
               ((uint64_t)text_sym_idx << 32) |
                   (uint64_t)(a->machine == X64_MACHINE_AARCH64
                                  ? X64_R_AARCH64_ABS64
                                  : X64_R_X86_64_64));
        eb_u64(&rela_dbg, 0u);

        for (i = 0; i < a->nlines; i++) {
            const X64LineRow *row = &a->lines[i];
            if (row->text_offset > last_pc) {
                eb_u8(&dbg_line, 2u); /* DW_LNS_advance_pc */
                eb_uleb128(&dbg_line, (uint64_t)(row->text_offset - last_pc));
                last_pc = row->text_offset;
            }
            if (row->line != last_line) {
                eb_u8(&dbg_line, 3u); /* DW_LNS_advance_line */
                eb_sleb128(&dbg_line,
                           (int64_t)row->line - (int64_t)last_line);
                last_line = row->line;
            }
            if (row->col != last_col) {
                eb_u8(&dbg_line, 5u); /* DW_LNS_set_column */
                eb_uleb128(&dbg_line, (uint64_t)row->col);
                last_col = row->col;
            }
            eb_u8(&dbg_line, 1u); /* DW_LNS_copy */
        }
        if (a->text_len > last_pc) {
            eb_u8(&dbg_line, 2u); /* DW_LNS_advance_pc */
            eb_uleb128(&dbg_line, (uint64_t)(a->text_len - last_pc));
        }
        /* DW_LNE_end_sequence */
        eb_u8(&dbg_line, 0u);
        eb_uleb128(&dbg_line, 1u);
        eb_u8(&dbg_line, 1u);

        if (dbg_line.len >= 4u && dbg_line.len - 4u <= UINT32_MAX) {
            eb_patch_u32(&dbg_line, 0u, (uint32_t)(dbg_line.len - 4u));
        } else {
            dbg_line.failed = true;
        }
    }
    if (symtab.failed || rela.failed || dbg_line.failed || rela_dbg.failed) {
        free(sym_map);
        free(finals);
        free(strtab);
        free(shstrtab);
        free(symtab.data);
        free(rela.data);
        free(dbg_line.data);
        free(rela_dbg.data);
        if (err != NULL) {
            *err = "native object serialization failed";
        }
        return false;
    }
    sec_strtab_idx = 6u;
    /* ELF header placeholder. */
    eb_zero(&file, 64u);
    /* Sections 1..4 content. */
    {
        uint64_t off;
        /* .text */
        (void)eb_align(&file, 16u);
        off = (uint64_t)file.len;
        sh_offset[1] = off;
        sh_size[1] = (uint64_t)a->text_len;
        eb_bytes(&file, a->text, a->text_len);
        /* .rodata */
        (void)eb_align(&file, 16u);
        off = (uint64_t)file.len;
        sh_offset[2] = off;
        sh_size[2] = (uint64_t)a->rodata_len;
        eb_bytes(&file, a->rodata, a->rodata_len);
        /* .data */
        (void)eb_align(&file, 16u);
        off = (uint64_t)file.len;
        sh_offset[3] = off;
        sh_size[3] = (uint64_t)a->data_len;
        eb_bytes(&file, a->data, a->data_len);
        /* .bss (NOBITS) */
        (void)eb_align(&file, 16u);
        off = (uint64_t)file.len;
        sh_offset[4] = off;
        sh_size[4] = a->bss_len;
        /* .symtab */
        (void)eb_align(&file, 8u);
        off = (uint64_t)file.len;
        sh_offset[5] = off;
        sh_size[5] = (uint64_t)symtab.len;
        eb_bytes(&file, symtab.data, symtab.len);
        /* .strtab */
        (void)eb_align(&file, 1u);
        off = (uint64_t)file.len;
        sh_offset[6] = off;
        sh_size[6] = (uint64_t)strtab_len;
        eb_bytes(&file, strtab, strtab_len);
        /* .shstrtab */
        off = (uint64_t)file.len;
        sh_offset[7] = off;
        sh_size[7] = (uint64_t)shstr_len;
        eb_bytes(&file, shstrtab, shstr_len);
        /* .rela.text */
        (void)eb_align(&file, 8u);
        off = (uint64_t)file.len;
        sh_offset[8] = off;
        sh_size[8] = (uint64_t)rela.len;
        eb_bytes(&file, rela.data, rela.len);
        /* .tdata (TLS initialized data) */
        (void)eb_align(&file, 16u);
        off = (uint64_t)file.len;
        sh_offset[10] = off;
        sh_size[10] = (uint64_t)a->tdata_len;
        eb_bytes(&file, a->tdata, a->tdata_len);
        /* .note.GNU-stack */
        off = (uint64_t)file.len;
        sh_offset[9] = off;
        sh_size[9] = 0;
        /* .debug_line */
        (void)eb_align(&file, 1u);
        off = (uint64_t)file.len;
        sh_offset[11] = off;
        sh_size[11] = (uint64_t)dbg_line.len;
        eb_bytes(&file, dbg_line.data, dbg_line.len);
        /* .rela.debug_line */
        (void)eb_align(&file, 8u);
        off = (uint64_t)file.len;
        sh_offset[12] = off;
        sh_size[12] = (uint64_t)rela_dbg.len;
        eb_bytes(&file, rela_dbg.data, rela_dbg.len);
    }
    (void)eb_align(&file, 8u);
    shoff = (uint64_t)file.len;
    /* Section headers. */
    {
        uint64_t type, flags, addr, offset, size, link, info, addralign,
            entsize;
        uint32_t j;
        for (j = 0; j < 13u; j++) {
            type = 0;
            flags = 0;
            addr = 0;
            offset = 0;
            size = 0;
            link = 0;
            info = 0;
            addralign = 1;
            entsize = 0;
            switch (j) {
            case 0:
                break;
            case 1:
                type = 1;
                flags = 0x6;
                addralign = 16;
                break;
            case 2:
                type = 1;
                flags = 0x2;
                addralign = 16;
                break;
            case 3:
                type = 1;
                flags = 0x3;
                addralign = 16;
                break;
            case 4:
                type = 8;
                flags = 0x3;
                addralign = 16;
                break;
            case 5:
                type = 2;
                addralign = 8;
                link = 6;
                info = nlocals_total;
                entsize = 24;
                break;
            case 6:
            case 7:
                type = 3;
                break;
            case 8:
                type = 4;
                addralign = 8;
                link = 5;
                info = 1;
                entsize = 24;
                break;
            case 9:
                type = 1;
                break;
            case 10:
                type = 1;
                flags = 0x403;
                addralign = 16;
                break;
            case 11:
                type = 1;
                break;
            case 12:
                type = 4;
                addralign = 8;
                link = 5;
                info = 11;
                entsize = 24;
                break;
            default:
                break;
            }
            offset = sh_offset[j];
            size = sh_size[j];
            eb_u32(&file, sh_name[j]);
            eb_u32(&file, (uint32_t)type);
            eb_u64(&file, flags);
            eb_u64(&file, addr);
            eb_u64(&file, offset);
            eb_u64(&file, size);
            eb_u32(&file, (uint32_t)link);
            eb_u32(&file, (uint32_t)info);
            eb_u64(&file, addralign);
            eb_u64(&file, entsize);
        }
    }
    if (file.failed) {
        free(sym_map);
        free(finals);
        free(strtab);
        free(shstrtab);
        free(symtab.data);
        free(rela.data);
        free(dbg_line.data);
        free(rela_dbg.data);
        free(file.data);
        if (err != NULL) {
            *err = "native object file allocation failed";
        }
        return false;
    }
    /* Fill ELF header and section header table offset. */
    p = 0;
    memset(file.data + p, 0, 64u);
    file.data[p + 0u] = 0x7Fu;
    file.data[p + 1u] = 'E';
    file.data[p + 2u] = 'L';
    file.data[p + 3u] = 'F';
    file.data[p + 4u] = 2u; /* ELFCLASS64 */
    file.data[p + 5u] = 1u; /* ELFDATA2LSB */
    file.data[p + 6u] = 1u; /* EV_CURRENT */
    file.data[p + 7u] = 0u; /* ELFOSABI_NONE */
    /* e_type = ET_REL (1), e_machine = EM_X86_64 (62) or EM_AARCH64 (183),
     * e_version = 1 */
    file.data[p + 16u] = 1u;
    file.data[p + 17u] = 0u;
    file.data[p + 18u] = a->machine == X64_MACHINE_AARCH64 ? 183u : 62u;
    file.data[p + 19u] = 0u;
    file.data[p + 20u] = 1u;
    file.data[p + 21u] = 0u;
    /* e_shoff */
    {
        uint64_t v = shoff;
        size_t k;
        for (k = 0; k < 8u; k++) {
            file.data[p + 40u + k] = (uint8_t)((v >> (8u * k)) & 0xFFu);
        }
    }
    /* e_ehsize=64, e_shentsize=64, e_shnum=13, e_shstrndx=7 */
    file.data[p + 52u] = 64u;
    file.data[p + 53u] = 0u;
    file.data[p + 58u] = 64u;
    file.data[p + 59u] = 0u;
    file.data[p + 60u] = 13u;
    file.data[p + 61u] = 0u;
    file.data[p + 62u] = 7u;
    file.data[p + 63u] = 0u;
    (void)sec_strtab_idx;
    free(sym_map);
    free(finals);
    free(strtab);
    free(shstrtab);
    free(symtab.data);
    free(rela.data);
    free(dbg_line.data);
    free(rela_dbg.data);
    *out = file.data;
    *out_len = file.len;
    return true;
}
