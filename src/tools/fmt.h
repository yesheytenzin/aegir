#ifndef AEGIR_TOOLS_FMT_H
#define AEGIR_TOOLS_FMT_H

#include <stdbool.h>
#include <stddef.h>

/* Format a lexically valid UTF-8 source buffer to canonical style. Returns
 * true on success and stores a malloc'd result in *out (length *out_len).
 * width is the maximum line width (<=0 selects 100). */
bool aegir_format_buffer(const char *input, size_t len, int width,
                         char **out, size_t *out_len);

/* CLI entry point: lang fmt [files...] [--check] [--stdin] [--json]
 * [--line-width=N]. Returns process exit code 0/1/2. */
int cmd_fmt(int argc, char **argv);

#endif
