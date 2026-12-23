#ifndef AEGIR_TOOLS_PKG_H
#define AEGIR_TOOLS_PKG_H

#include <stdbool.h>
#include <stddef.h>

typedef struct PkgOptions {
    bool locked;
    bool offline;
    bool no_cache;
    bool update;
    bool json;
    const char *features; /* comma-separated requested features */
    const char *config;   /* cache config name, e.g. release/debug */
    int opt_level;
    bool native;
    bool trap_frames;
    bool check_elision;
    bool artifacts;
    int jobs;
    const char *backend;
    bool lto;
    const char *pgo_generate;
    const char *pgo_use;
    char compiler_identity[65];
    char cc_identity[65];
    char rt_header_identity[65];
    char pgo_identity[65];
} PkgOptions;

typedef struct PkgContext {
    bool active;
    char *root;
    char *manifest_path;
    char *entry;
    char *name;
    char *version;
    char *features_csv;
    char *input_hash;
    char *dep_interface_hash;
    char *lock_hash;
    char *cache_dir;
    char *cache_key;
    char **dep_roots;
    size_t ndep_roots;
    size_t ndep_roots_cap;
    size_t ndeps;
    char **dep_names;
    char **dep_paths;
    char **dep_versions;
    char **dep_hashes;
    char **dep_ifaces;
    /* Per-package artifact graph (root at index 0 followed by sorted deps). */
    char *artifact_dir;
    char *iface_hash;
    char *layout_hash;
    char *source_hash;
    char *artifact_key;
    char *deps_desc;
    int artifact_opt_level;
    bool artifact_check_elision;
    bool artifact_trap_frames;
    char *artifact_config;
    char *artifact_backend;
    size_t npkgs;
    char **pkg_names;
    char **pkg_versions;
    char **pkg_dirs;
    char **pkg_sources;
    char **pkg_source_hashes;
    char **pkg_ifaces;
    char **pkg_layouts;
    char **pkg_keys;
    char **pkg_entries;
    char **pkg_features;
    char **pkg_deps_desc;
    char **pkg_dep_edges;
} PkgContext;

void pkg_context_init(PkgContext *ctx);
void pkg_context_free(PkgContext *ctx);

/* Prepare package resolution for a build/run/check input. If input is NULL or
 * a manifest exists for input's package, ctx->active is set and ctx->entry is
 * filled (owned). Returns 0 ok, 1 error (diagnostic printed unless quiet), 2
 * usage error. */
int pkg_prepare(const char *input, const PkgOptions *opts, PkgContext *ctx,
                bool require_input_if_no_manifest);

/* Compute content-addressed cache key for the prepared context and set
 * ctx->cache_dir; returns true on success. */
bool pkg_compute_cache_key(PkgContext *ctx, const PkgOptions *opts,
                           const char *compiler_version);

/* Cache lookup/store for a compiled executable. pkg_cache_try_load returns a
 * malloc'd path to a verified cached binary or NULL. */
char *pkg_cache_try_load(PkgContext *ctx);
bool pkg_cache_store_file(PkgContext *ctx, const char *bin_path);

/* Record the root package's normalized IR artifact after a successful build. */
bool pkg_record_root_artifact(PkgContext *ctx, const void *compile,
                              const void *mod);
bool pkg_root_artifact_valid(const PkgContext *ctx);

/* CLI: aegir add|remove|update|tree|fetch|vendor. */
int cmd_pkg(int argc, char **argv);
bool pkg_is_command(const char *cmd);

/* Parse and validate dir/lang.toml without mutating anything (fuzz/tests). */
bool pkg_manifest_check_path(const char *dir);

#endif
