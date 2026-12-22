#ifndef AEGIR_CODEGEN_EMIT_NATIVE_H
#define AEGIR_CODEGEN_EMIT_NATIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ir/bytecode.h"

typedef struct NativeEmitOptions {
    bool trap_frames;        /* emit rt_native_frame_* tracking + set_loc */
    const char *source_path; /* source path used in trap frames */
} NativeEmitOptions;

/* Emit a deterministic ELF64 relocatable object for a verified bytecode
 * module targeting x86-64 Linux. Caller owns *out_data (free with free()).
 * Returns false with *err set on unsupported host or internal failure. */
bool emit_native_object(const BcModule *mod, const NativeEmitOptions *opts,
                        uint8_t **out_data, size_t *out_len, const char **err);

/* Emit a deterministic textual native assembly/listing view for the same
 * lowered module without invoking any external tool. Caller owns *out_text
 * (free with free()). */
bool emit_native_asm(const BcModule *mod, const NativeEmitOptions *opts,
                     char **out_text, size_t *out_len, const char **err);

#endif
