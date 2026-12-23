#ifndef AEGIR_CODEGEN_EMIT_C_H
#define AEGIR_CODEGEN_EMIT_C_H

#include <stdbool.h>
#include <stddef.h>

#include "ir/bytecode.h"

typedef struct EmitCOptions {
    bool emit_line_comments;
    bool trap_frames; /* emit rt_frame_enter/leave and rt_set_loc calls */
    const char *source_path; /* source path used in #line and trap frames */
    /* Optional per-function definition mask for split LTO compilation units.
     * Non-owned defined functions are declared extern; owned functions use
     * external linkage; non-entry units omit main and globals are defined by
     * the entry unit. */
    const bool *emit_defs;
    bool emit_main;
    bool define_globals;
} EmitCOptions;

/* Emit deterministic plain C11 for a verified bytecode module. Returns false
 * with *err set (static message) on internal failure/unsupported IR. The caller
 * owns *out_data (free with free()). */
bool emit_c_module(const BcModule *mod, const EmitCOptions *opts,
                   char **out_data, size_t *out_len, const char **err);

/* Emit a C header declaring exported extern "C" functions and @repr(c)
 * struct types. The caller owns *out_data (free with free()). */
bool emit_c_header(const Program *prog, const BcModule *mod,
                   char **out_data, size_t *out_len, const char **err);

/* Stable textual IR/bytecode disassembler used by `aegir build --emit=ir` and
 * golden tests. Returns false with *err on allocation failure. */
bool bc_format_ir(const BcModule *mod, char **out_data, size_t *out_len,
                  const char **err);

#endif
