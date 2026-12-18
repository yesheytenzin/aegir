#ifndef AEGIR_TOOLS_PKG_ARCHIVE_H
#define AEGIR_TOOLS_PKG_ARCHIVE_H

#include <stdbool.h>
#include <stddef.h>

/* Run argv (no shell) with optional cwd/stdin/stdout redirection.
 * Captures stderr into err (always NUL-terminated when cap > 0). Returns true
 * when the process was spawned and waited for; *out_exit holds its exit code
 * (128+signal if killed). Returns false on fork/wait/redirection setup error. */
bool pkg_run_argv(char *const argv[], const char *cwd, const char *stdin_path,
                  const char *stdout_path, char *err, size_t err_cap,
                  int *out_exit);

/* Fetch a file from an https:// or file:// URL into dest_path (atomically
 * replaced). Rejects other schemes. Only argv-based external tools are used. */
bool pkg_fetch_url(const char *url, const char *dest_path, char *err,
                   size_t err_cap);

/* Validate package source URLs. Allows https:// and file:// only. */
bool pkg_url_allowed(const char *url, bool allow_file);

/* Decode hex string into binary. Returns byte count or -1 on malformed hex. */
long pkg_hex_decode(const char *hex, unsigned char *out, size_t out_cap);
void pkg_hex_encode(const unsigned char *data, size_t len, char *out);

/* Verify a detached signature over file_path using a PEM public key via
 * `openssl pkeyutl -verify -pubin -rawin`. signature_hex is the hex-encoded
 * signature bytes. */
bool pkg_verify_signature(const char *file_path, const char *signature_hex,
                          const char *key_path, char *err, size_t err_cap);

/* Safely extract a .tar or .tar.gz archive into a fresh directory, enforcing
 * no absolute paths, no '..' components, no symlinks/links/devices, bounded
 * entry count and total size. If the archive has a single top-level directory,
 * *out_root is set to dest/<that-directory>; otherwise to dest. The returned
 * path is malloc'd. */
bool pkg_extract_archive(const char *archive_path, const char *dest_dir,
                         char **out_root, char *err, size_t err_cap);

/* Materialize a git source at a pinned commit into cache_root:
 *   <cache_root>/git/<urlhash>/mirror       bare mirror
 *   <cache_root>/git/<urlhash>/<commit>     extracted source tree
 * rev may be empty (HEAD), a tag, branch, or commit-ish. When offline is true
 * only an already materialized checkout is used. Returns owned paths for the
 * source directory and resolved 40-hex commit in *out_dir / *out_commit. */
bool pkg_git_materialize(const char *url, const char *rev, bool offline,
                         const char *cache_root, char **out_dir,
                         char **out_commit, char *err, size_t err_cap);

#endif
