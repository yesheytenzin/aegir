#ifndef AEGIR_TOOLS_PKG_SEMVER_H
#define AEGIR_TOOLS_PKG_SEMVER_H

#include <stdbool.h>

typedef struct PkgSemVer {
    int major;
    int minor;
    int patch;
    char pre[64]; /* prerelease identifiers (without leading '-') or "" */
} PkgSemVer;

/* Parse MAJOR.MINOR.PATCH[-prerelease]. Rejects leading zeros, overflow, and
 * characters outside [0-9A-Za-z.-] in prerelease identifiers. */
bool pkg_semver_parse(const char *s, PkgSemVer *out);

/* Deterministic semver precedence (release > prerelease; numeric identifiers
 * compare numerically and sort before alphanumeric identifiers). */
int pkg_semver_compare(const PkgSemVer *a, const PkgSemVer *b);

/* True when `version` satisfies `constraint`. Supports comparisons
 * (>=, >, <=, <, =), compatibility (^), tilde (~), wildcard (*), exact bare
 * versions, and comma-separated conjunctions. Unknown syntax returns false via
 * *syntax_error (when non-NULL). */
bool pkg_semver_satisfies(const PkgSemVer *version, const char *constraint,
                          bool *syntax_error);

/* Validate a constraint without a candidate version. */
bool pkg_semver_constraint_valid(const char *constraint);

#endif
