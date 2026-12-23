#ifndef AEGIR_CODEGEN_EMIT_NATIVE_ARM64_H
#define AEGIR_CODEGEN_EMIT_NATIVE_ARM64_H

#include "codegen/emit_native.h"

/* AArch64 Linux implementations behind emit_native_object/emit_native_asm.
 * They ignore opts->target and work on every host. */
bool emit_native_arm64_object(const BcModule *mod,
                              const NativeEmitOptions *opts,
                              uint8_t **out_data, size_t *out_len,
                              const char **err);
bool emit_native_arm64_asm(const BcModule *mod, const NativeEmitOptions *opts,
                           char **out_text, size_t *out_len,
                           const char **err);

#endif
