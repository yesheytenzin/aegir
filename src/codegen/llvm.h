#ifndef AEGIR_CODEGEN_LLVM_H
#define AEGIR_CODEGEN_LLVM_H

#include <stdbool.h>
#include <stddef.h>

#include "ir/bytecode.h"

typedef struct EmitLlvmOptions {
    bool trap_frames;       /* emit rt_frame_enter/leave and line/col updates */
    const char *source_path; /* source path used in trap frames */
    /* Optional per-function definition mask for split LTO compilation units.
     * When non-NULL, functions with emit_defs[i] == false are declared
     * external instead of defined; defined functions use external linkage.
     * The mask length must match mod->nfuncs. */
    const bool *emit_defs;
    /* Split-unit options: only the unit owning the process entry emits main
     * and defines mutable module globals; other units declare them external.
     * Spawn trampolines are defined by the unit owning their target. */
    bool emit_main;
    bool define_globals;
} EmitLlvmOptions;

/* Emit deterministic textual LLVM IR directly from a verified bytecode module.
 * No external compiler or toolchain is invoked. Returns false with *err set on
 * internal failure/unsupported IR. The caller owns *out_data (free()). */
bool emit_llvm_module(const BcModule *mod, const EmitLlvmOptions *opts,
                      char **out_data, size_t *out_len, const char **err);

#endif
