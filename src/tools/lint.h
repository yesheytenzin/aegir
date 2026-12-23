#ifndef AEGIR_TOOLS_LINT_H
#define AEGIR_TOOLS_LINT_H

#include <stdbool.h>
#include <stddef.h>

#include "driver/frontend.h"

typedef struct LintIssue {
    char *code;
    char *message;
    size_t offset;
    size_t len;
    bool has_fix;
    size_t fix_start;
    size_t fix_end;
    char *fix_text;
} LintIssue;

typedef struct LintResult {
    LintIssue *items;
    size_t count;
    size_t cap;
} LintResult;

void lint_result_init(LintResult *r);
void lint_result_destroy(LintResult *r);

/* Analyze a checked compilation. Issues are sorted deterministically by
 * (offset, code) and deduplicated. Suppression comments are honored from the
 * entry file. */
bool aegir_lint_analyze(const AegirCompile *c, LintResult *out);

/* CLI: aegir lint [files...] [--json] [--fix] [--deny W####] [--allow W####] */
int cmd_lint(int argc, char **argv);

/* CLI: aegir fix [files...] [--rule <name>] [--check] [--json] [--write] */
int cmd_fix(int argc, char **argv);

#endif
