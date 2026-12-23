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

/* Verify a serialized proof certificate JSON against a verified module and
 * optimization options. Independently validates schema/version/hash fields,
 * re-runs bc_verify and bc_analyze_checks, and requires exact canonical match
 * with the regenerated certificate. Returns false with *err set on mismatch
 * or unproven check elision. */
bool bc_verify_proof_certificate(const BcModule *mod,
                                 const ProofCertificateOptions *opts,
                                 const char *cert_json, size_t cert_len,
                                 const char **err);

/* Emit a deterministic, self-contained Lean 4 module recording the verified
 * check-elision certificate with decidable summary theorems proved by `rfl`
 * (no unproved placeholders). Returns false with *err set on allocation
 * failure or unproven check elision. Caller owns *out_data (free()). */
bool bc_format_proof_lean(const BcModule *mod,
                          const ProofCertificateOptions *opts,
                          char **out_data, size_t *out_len,
                          const char **err);

#endif
