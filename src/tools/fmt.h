#ifndef AEGIR_TOOLS_FMT_H
#define AEGIR_TOOLS_FMT_H

#include <stdbool.h>
#include <stddef.h>

#define AEGIR_FMT_DEFAULT_WIDTH 100
#define AEGIR_FMT_CONFIG_NAME "lang.fmt.toml"

/* Format a lexically valid UTF-8 source buffer to canonical style. Returns
 * true on success and stores a malloc'd result in *out (length *out_len).
 * width is the maximum line width (<=0 selects 100). */
bool aegir_format_buffer(const char *input, size_t len, int width,
                         char **out, size_t *out_len);

/* Resolve the effective formatter line width for file_path (NULL selects the
 * current directory for stdin). Precedence is defaults (100) < config file
 * < LANG_FMT_LINE_WIDTH < cli_width (>0). A config file is either
 * explicit_config, LANG_FMT_CONFIG, or the nearest ancestor lang.fmt.toml
 * when no_config is false. On failure returns false and writes a bounded
 * message into errbuf (when non-NULL). */
bool aegir_fmt_resolve_width(const char *file_path,
                             const char *explicit_config, bool no_config,
                             int cli_width, int *out_width, char *errbuf,
                             size_t errcap);

/* CLI entry point: aegir fmt [files...] [--check] [--stdin] [--json]
 * [--line-width=N] [--config <path>] [--no-config]. Returns 0/1/2. */
int cmd_fmt(int argc, char **argv);

#endif
