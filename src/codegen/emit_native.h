#ifndef AEGIR_CODEGEN_EMIT_NATIVE_H
#define AEGIR_CODEGEN_EMIT_NATIVE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ir/bytecode.h"

typedef enum NativeTarget {
    NATIVE_TARGET_HOST = 0, /* whatever this compiler runs on */
    NATIVE_TARGET_X86_64_LINUX = 1,
    NATIVE_TARGET_AARCH64_LINUX = 2
} NativeTarget;

typedef struct NativeEmitOptions {
    NativeTarget target;
    bool trap_frames;        /* emit rt_native_frame_* tracking + set_loc */
    const char *source_path; /* source path used in trap frames */
} NativeEmitOptions;

/* The concrete target of this host, or NATIVE_TARGET_HOST when the direct
 * backend does not support it. */
NativeTarget native_host_target(void);

/* Emit a deterministic ELF64 relocatable object for a verified bytecode
 * module. Either target can be emitted on any host; NATIVE_TARGET_HOST needs a
 * supported one. Caller owns *out_data (free with free()). Returns false with
 * *err set on an unsupported host or internal failure. */
bool emit_native_object(const BcModule *mod, const NativeEmitOptions *opts,
                        uint8_t **out_data, size_t *out_len, const char **err);

/* Emit a deterministic textual native assembly/listing view for the same
 * lowered module without invoking any external tool. Caller owns *out_text
 * (free with free()). */
bool emit_native_asm(const BcModule *mod, const NativeEmitOptions *opts,
                     char **out_text, size_t *out_len, const char **err);

#endif
