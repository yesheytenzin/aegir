#ifndef AEGIR_IR_PROOF_H
#define AEGIR_IR_PROOF_H

#include <stdbool.h>
#include <stddef.h>

#include "ir/bytecode.h"

typedef struct ProofCertificateOptions {
    const char *compiler_version;
    int opt_level;
    bool check_elision;
} ProofCertificateOptions;

/* Emit a deterministic, machine-readable JSON certificate for a verified
 * module. The certificate records the compiler/IR identity, per-function
 * per-elided-check sites (checked and emitted opcode, proof class, source
 * position), and summary counts. Returns false with *err set on allocation
 * failure, malformed elision, or an elided site whose proof bit is missing.
 * The caller owns *out_data (free with free()). */
bool bc_format_proof_certificate(const BcModule *mod,
                                 const ProofCertificateOptions *opts,
                                 char **out_data, size_t *out_len,
                                 const char **err);

#endif
