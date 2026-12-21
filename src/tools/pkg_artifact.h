#ifndef AEGIR_TOOLS_PKG_ARTIFACT_H
#define AEGIR_TOOLS_PKG_ARTIFACT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ast/ast.h"
#include "ir/bytecode.h"
#include "driver/frontend.h"

/* Content-addressed tree hash of all regular non-symlink files in dir,
 * excluding build/, vendor/, and .git/. */
char *pkg_tree_hash(const char *dir);

/* Generate the stable package interface descriptor (exports, types, generic
 * signatures, ABI and layout hashes). If cache_dir is non-NULL and allow_cache
 * is true, a stored descriptor keyed by package identity, compiler/IR/ABI
 * identity, and source tree hash is reused instead of reparsing sources.
 * Returns owned strings via out params. */
bool pkg_interface_describe(const char *dir, const char *pkg_name,
                            const char *pkg_version, const char *cache_dir,
                            bool allow_cache, char **out_text,
                            char **out_hash, char **out_layout_hash,
                            char **out_source_hash, char *err, size_t err_cap);

/* Compute the content-addressed artifact key for a package compile. All
 * inputs that affect emitted IR are hashed: compiler/IR/ABI/target, flags,
 * features, own source tree hash, and sorted dependency interface hashes. */
char *pkg_artifact_key(const char *compiler_version, const char *target,
                       int opt_level, bool check_elision, bool trap_frames,
                       const char *backend, const char *config,
                       const char *features, const char *source_hash,
                       const char *deps_desc);

/* Artifact paths rooted at artifact_dir:
 *   <artifact_dir>/packages/<pkg_name>/<key>.ir
 *   <artifact_dir>/packages/<pkg_name>/<key>.meta
 * Returned paths are owned. */
char *pkg_artifact_ir_path(const char *artifact_dir, const char *pkg_name,
                           const char *key);
char *pkg_artifact_meta_path(const char *artifact_dir, const char *pkg_name,
                             const char *key);
char *pkg_artifact_iface_path(const char *artifact_dir, const char *iface_hash);

typedef struct PkgArtifactPkgInfo {
    const char *dir;         /* canonical package source directory */
    const char *source_hash; /* pkg_tree_hash(dir) */
} PkgArtifactPkgInfo;

/* True when a verified .ir + .meta pair exists for key (meta hashes the IR). */
bool pkg_artifact_valid(const char *artifact_dir, const char *pkg_name,
                        const char *key);

/* Compile a package's own source files into a deterministic normalized IR
 * artifact plus metadata. entry may be NULL to compile every top-level .agr
 * file in the package (for library dependencies) or an explicit entry path.
 * diag_out (when non-NULL) receives a rendered compile diagnostic on source
 * failure and *out_had_diag is set; return value false with *out_had_diag
 * false indicates an internal/artifact error. */
bool pkg_compile_package_artifact(const char *pkg_dir, const char *pkg_name,
                                  const char *pkg_version, const char *entry,
                                  const char *const *dep_roots,
                                  size_t ndep_roots, const char *artifact_dir,
                                  const char *key, const char *iface_hash,
                                  const char *layout_hash,
                                  const char *source_hash,
                                  const char *deps_desc,
                                  const char *features,
                                  const char *compiler_version,
                                  const char *target, const char *config,
                                  const char *backend, int opt_level,
                                  bool check_elision, bool trap_frames,
                                  const PkgArtifactPkgInfo *pkgs,
                                  size_t npkgs, char *err, size_t err_cap,
                                  bool *out_had_diag);

/* Record a normalized IR artifact for an already lowered and optimized module
 * (root package build path). Source AST Program is used only to attribute
 * functions to pkg_dir; the resulting content depends only on package-owned
 * functions and their canonical types/strings/callees. */
bool pkg_record_package_artifact(const char *pkg_dir, const char *pkg_name,
                                 const char *pkg_version,
                                 const AegirCompile *compile,
                                 const BcModule *mod,
                                 const char *artifact_dir, const char *key,
                                 const char *iface_hash,
                                 const char *layout_hash,
                                 const char *source_hash,
                                 const char *deps_desc,
                                 const char *features,
                                 const char *compiler_version,
                                 const char *target, const char *config,
                                 const char *backend, int opt_level,
                                 bool check_elision, bool trap_frames,
                                 const PkgArtifactPkgInfo *pkgs,
                                 size_t npkgs, char *err, size_t err_cap);

#endif
