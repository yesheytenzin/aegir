#define _DEFAULT_SOURCE 1
#include "driver/frontend.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "common/io.h"
#include "common/util.h"
#include "parser/parser.h"
#include "sema/sema.h"

#define FE_MAX_SOURCE_SIZE 16777216u
#define FE_MAX_SOURCE_READ (FE_MAX_SOURCE_SIZE + 1u)

static const char *const *g_dep_roots = NULL;
static size_t g_ndep_roots = 0;
static char *g_stdlib_root = NULL;

static double fe_now_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0.0;
    }
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

void aegir_set_dependency_roots(const char *const *roots, size_t n) {
    g_dep_roots = roots;
    g_ndep_roots = n;
}

void aegir_set_stdlib_root(const char *root) {
    free(g_stdlib_root);
    g_stdlib_root = NULL;
    if (root != NULL && root[0] != '\0') {
        size_t n = strlen(root) + 1u;
        g_stdlib_root = (char *)xmalloc_or_fatal(n);
        memcpy(g_stdlib_root, root, n);
    }
}

static char *fe_xstrdup(const char *s) {
    size_t n = strlen(s) + 1u;
    char *copy = (char *)xmalloc_or_fatal(n);
    memcpy(copy, s, n);
    return copy;
}

static char *fe_self_dir(void) {
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    char *slash;
    if (n <= 0 || (size_t)n >= sizeof(buf) - 1u) {
        return fe_xstrdup(".");
    }
    buf[n] = '\0';
    slash = strrchr(buf, '/');
    if (slash == NULL) {
        return fe_xstrdup(".");
    }
    *slash = '\0';
    return fe_xstrdup(buf[0] == '\0' ? "/" : buf);
}

static bool fe_path_exists(const char *path) {
    struct stat sb;
    return stat(path, &sb) == 0;
}

static char *fe_locate_stdlib_dir(void) {
    const char *env = g_stdlib_root;
    char *selfd;
    struct stat sb;
    if (env == NULL || env[0] == '\0') {
        env = getenv("AEGIR_STDLIB");
    }
    if (env != NULL && env[0] != '\0') {
        if (stat(env, &sb) == 0 && S_ISDIR(sb.st_mode)) {
            return fe_xstrdup(env);
        }
    }
    selfd = fe_self_dir();
    {
        const char *suffixes[] = {"/../../stdlib", "/../stdlib", "/stdlib"};
        size_t i;
        for (i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
            size_t n = strlen(selfd) + strlen(suffixes[i]) + 1u;
            char *cand = (char *)xmalloc_or_fatal(n);
            snprintf(cand, n, "%s%s", selfd, suffixes[i]);
            if (stat(cand, &sb) == 0 && S_ISDIR(sb.st_mode)) {
                free(selfd);
                return cand;
            }
            free(cand);
        }
    }
    free(selfd);
    return NULL;
}

static bool fe_read_source(const char *path, uint8_t **out_data,
                           size_t *out_len, bool *out_too_large, int *err_no) {
    int fd = open(path, O_RDONLY);
    size_t cap = 8192;
    uint8_t *buf;
    size_t len = 0;
    bool too_large = false;
    *out_data = NULL;
    *out_len = 0;
    *out_too_large = false;
    *err_no = 0;
    if (fd < 0) {
        *err_no = errno;
        return false;
    }
    buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        (void)close(fd);
        return false;
    }
    for (;;) {
        ssize_t n;
        if (len == cap) {
            size_t new_cap;
            uint8_t *tmp;
            if (cap >= FE_MAX_SOURCE_READ) {
                too_large = true;
                break;
            }
            new_cap = cap * 2u;
            if (new_cap > FE_MAX_SOURCE_READ) {
                new_cap = FE_MAX_SOURCE_READ;
            }
            tmp = (uint8_t *)realloc(buf, new_cap);
            if (tmp == NULL) {
                free(buf);
                (void)close(fd);
                *err_no = ENOMEM;
                return false;
            }
            buf = tmp;
            cap = new_cap;
        }
        n = read(fd, buf + len, cap - len);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            *err_no = errno;
            free(buf);
            (void)close(fd);
            return false;
        }
        if (n == 0) {
            break;
        }
        len += (size_t)n;
        if (len > FE_MAX_SOURCE_SIZE) {
            too_large = true;
            break;
        }
    }
    (void)close(fd);
    *out_data = buf;
    *out_len = len;
    *out_too_large = too_large;
    return true;
}

static char *fe_canonical_path(const char *path) {
    char *rp = realpath(path, NULL);
    if (rp != NULL) {
        return rp;
    }
    return fe_xstrdup(path);
}

static char *fe_find_module_file(const char *root, const ImportDecl *imp) {
    size_t cap = 1;
    size_t len = 0;
    size_t i;
    char *rel;
    char *path;
    struct stat sb;
    for (i = 0; i < imp->nparts; i++) {
        cap += imp->parts[i].len + 1u;
    }
    rel = (char *)xmalloc_or_fatal(cap + 8u);
    for (i = 0; i < imp->nparts; i++) {
        if (i > 0) {
            rel[len++] = '/';
        }
        memcpy(rel + len, imp->parts[i].data, imp->parts[i].len);
        len += imp->parts[i].len;
    }
    rel[len] = '\0';
    {
        size_t n = strlen(root) + 1u + len + 5u;
        path = (char *)xmalloc_or_fatal(n);
        snprintf(path, n, "%s/%s.agr", root, rel);
        if (stat(path, &sb) == 0 && S_ISREG(sb.st_mode)) {
            free(rel);
            return path;
        }
        free(path);
        n = strlen(root) + 1u + len + 9u;
        path = (char *)xmalloc_or_fatal(n);
        snprintf(path, n, "%s/%s/mod.agr", root, rel);
        if (stat(path, &sb) == 0 && S_ISREG(sb.st_mode)) {
            free(rel);
            return path;
        }
        free(path);
    }
    free(rel);
    return NULL;
}

static char *fe_import_name(const ImportDecl *imp) {
    size_t cap = 1;
    size_t len = 0;
    size_t i;
    char *out;
    for (i = 0; i < imp->nparts; i++) {
        cap += imp->parts[i].len + 2u;
    }
    out = (char *)xmalloc_or_fatal(cap);
    for (i = 0; i < imp->nparts; i++) {
        if (i > 0) {
            out[len++] = ':';
            out[len++] = ':';
        }
        memcpy(out + len, imp->parts[i].data, imp->parts[i].len);
        len += imp->parts[i].len;
    }
    out[len] = '\0';
    return out;
}

static char *fe_entry_dir(const char *entry_path) {
    char *dir = fe_xstrdup(entry_path);
    char *slash = strrchr(dir, '/');
    if (slash != NULL) {
        size_t dlen = (size_t)(slash - dir);
        if (dlen == 0) {
            dlen = 1;
        }
        dir[dlen] = '\0';
        return dir;
    }
    free(dir);
    return fe_xstrdup(".");
}

void aegir_compile_init(AegirCompile *c) {
    memset(c, 0, sizeof(*c));
    arena_init(&c->arena);
    source_map_init(&c->map);
}

void aegir_compile_destroy(AegirCompile *c) {
    size_t i;
    if (c == NULL) {
        return;
    }
    for (i = 0; i < c->nextras; i++) {
        AegirExtraModule *m = c->extras[i];
        if (m != NULL) {
            free(m->path);
            token_list_free(&m->tokens);
            source_destroy(&m->src);
            free(m);
        }
    }
    free(c->extras);
    for (i = 0; i < c->nmods; i++) {
        free(c->mods[i].display_path);
        free(c->mods[i].canon);
    }
    free(c->mods);
    source_map_destroy(&c->map);
    token_list_free(&c->tokens);
    arena_destroy(&c->arena);
    source_destroy(&c->src);
    free(c->entry_path_owned);
    memset(c, 0, sizeof(*c));
}

static int fe_load_module(AegirCompile *out, const char *display_path,
                          const char *canon, bool is_entry,
                          const uint8_t *preloaded, size_t preloaded_len,
                          size_t *out_mod_idx, Diag *diag,
                          bool from_import, size_t import_offset) {
    uint8_t *data = NULL;
    size_t len = 0;
    bool too_large = false;
    int err_no = 0;
    SourceFile *src;
    TokenList *tokens;
    AegirExtraModule *extra = NULL;
    size_t base = 0;
    size_t mod_idx;
    double t0;
    memset(diag, 0, sizeof(*diag));
    out->diag_mod = NULL;
    if (preloaded != NULL) {
        if (preloaded_len > FE_MAX_SOURCE_SIZE) {
            (void)diag_set(diag, E0205, 0,
                           "source file exceeds 16777216 bytes");
            return 1;
        }
        data = (uint8_t *)malloc(preloaded_len == 0 ? 1u : preloaded_len);
        if (data == NULL) {
            return 2;
        }
        if (preloaded_len > 0) {
            memcpy(data, preloaded, preloaded_len);
        }
        len = preloaded_len;
    } else if (!fe_read_source(display_path, &data, &len, &too_large,
                               &err_no)) {
        if (from_import) {
            (void)diag_set(diag, E0341, import_offset,
                           "cannot read module");
            return 1;
        }
        if (diag != NULL) {
            memset(diag, 0, sizeof(*diag));
        }
        return 2;
    }
    if (too_large) {
        free(data);
        if (from_import) {
            (void)diag_set(diag, E0341, import_offset, "module too large");
            return 1;
        }
        (void)diag_set(diag, E0205, 0, "source file exceeds 16777216 bytes");
        return 1;
    }
    if (is_entry) {
        src = &out->src;
        tokens = &out->tokens;
        out->data = data;
        source_init_take(src, data, len);
    } else {
        extra = (AegirExtraModule *)calloc(1, sizeof(AegirExtraModule));
        if (extra == NULL) {
            free(data);
            return 2;
        }
        extra->path = fe_xstrdup(display_path);
        src = &extra->src;
        tokens = &extra->tokens;
        source_init_take(src, data, len);
        if (out->nextras == out->extras_cap) {
            size_t new_cap = out->extras_cap == 0 ? 8 : out->extras_cap * 2;
            AegirExtraModule **tmp = (AegirExtraModule **)realloc(
                out->extras, new_cap * sizeof(AegirExtraModule *));
            if (tmp == NULL) {
                return 2;
            }
            out->extras = tmp;
            out->extras_cap = new_cap;
        }
        out->extras[out->nextras++] = extra;
    }
    if (!source_map_add_source(&out->map, display_path, src, &base)) {
        return 2;
    }
    t0 = fe_now_ms();
    if (!lex_source_ex(src, &out->arena, tokens, diag, base)) {
        out->lex_ms += fe_now_ms() - t0;
        diag->offset += base;
        out->diag_mod = &out->map.mods[out->map.nmods - 1];
        return 1;
    }
    out->lex_ms += fe_now_ms() - t0;
    if (is_entry) {
        t0 = fe_now_ms();
        if (!parse_source(src, tokens, &out->arena, diag, &out->prog)) {
            out->parse_ms += fe_now_ms() - t0;
            return 1;
        }
        out->parse_ms += fe_now_ms() - t0;
        out->prog->srcmap = &out->map;
        out->prog->entry_src = &out->src;
    } else {
        t0 = fe_now_ms();
        if (!parse_program_into(src, tokens, base, &out->arena, diag,
                                out->prog)) {
            out->parse_ms += fe_now_ms() - t0;
            return 1;
        }
        out->parse_ms += fe_now_ms() - t0;
    }
    if (out->nmods == out->mods_cap) {
        size_t new_cap = out->mods_cap == 0 ? 8 : out->mods_cap * 2;
        AegirLoadedModule *tmp = (AegirLoadedModule *)realloc(
            out->mods, new_cap * sizeof(AegirLoadedModule));
        if (tmp == NULL) {
            return 2;
        }
        out->mods = tmp;
        out->mods_cap = new_cap;
    }
    mod_idx = out->nmods++;
    memset(&out->mods[mod_idx], 0, sizeof(AegirLoadedModule));
    out->mods[mod_idx].display_path = fe_xstrdup(display_path);
    out->mods[mod_idx].canon = fe_xstrdup(canon);
    out->mods[mod_idx].src = src;
    out->mods[mod_idx].tokens = tokens;
    out->mods[mod_idx].base = base;
    out->mods[mod_idx].state = 1;
    out->mods[mod_idx].is_entry = is_entry;
    out->mods[mod_idx].imp_end = out->prog->nimports;
    out->mods[mod_idx].imp_start = out->prog->nimports;
    *out_mod_idx = mod_idx;
    return 0;
}

static int fe_process_imports(AegirCompile *out, size_t mod_idx,
                              const char *entry_path, Diag *diag,
                              int depth) {
    AegirLoadedModule *mod = &out->mods[mod_idx];
    char *stdlib = fe_locate_stdlib_dir();
    char *entry_dir = fe_entry_dir(entry_path);
    size_t i;
    size_t imp_start = mod->imp_start;
    size_t imp_end = mod->imp_end;
    if (depth > 256) {
        (void)diag_set(diag, E0340, entry_path != NULL ? 0 : 0,
                       "import nesting too deep");
        free(entry_dir);
        free(stdlib);
        return 1;
    }
    for (i = imp_start; i < imp_end; i++) {
        ImportDecl *imp = &out->prog->imports[i];
        char *file = fe_find_module_file(entry_dir, imp);
        char *modname = fe_import_name(imp);
        size_t j;
        if (file == NULL && stdlib != NULL) {
            file = fe_find_module_file(stdlib, imp);
        }
        for (j = 0; file == NULL && j < g_ndep_roots; j++) {
            file = fe_find_module_file(g_dep_roots[j], imp);
        }
        if (file == NULL) {
            (void)diag_set(diag, E0341, imp->kw_offset, modname);
            free(modname);
            free(entry_dir);
            free(stdlib);
            return 1;
        }
        {
            char *canon = fe_canonical_path(file);
            size_t existing = SIZE_MAX;
            for (j = 0; j < out->nmods; j++) {
                if (strcmp(out->mods[j].canon, canon) == 0) {
                    existing = j;
                    break;
                }
            }
            if (existing != SIZE_MAX) {
                if (out->mods[existing].state == 1) {
                    (void)diag_set(diag, E0340, imp->kw_offset, modname);
                    free(modname);
                    free(canon);
                    free(file);
                    free(entry_dir);
                    free(stdlib);
                    return 1;
                }
                free(canon);
                free(file);
                free(modname);
                continue;
            }
            {
                size_t new_idx = 0;
                size_t import_start = out->prog->nimports;
                int rc;
                mod = &out->mods[mod_idx];
                rc = fe_load_module(out, file, canon, false, NULL, 0,
                                    &new_idx, diag, true, imp->kw_offset);
                free(canon);
                free(file);
                if (rc != 0) {
                    free(modname);
                    free(entry_dir);
                    free(stdlib);
                    return rc;
                }
                out->mods[new_idx].imp_start = import_start;
                free(modname);
                modname = NULL;
                {
                    int r2 = fe_process_imports(out, new_idx, entry_path,
                                                diag, depth + 1);
                    if (r2 != 0) {
                        free(entry_dir);
                        free(stdlib);
                        return r2;
                    }
                }
                out->mods[new_idx].state = 2;
            }
        }
    }
    free(entry_dir);
    free(stdlib);
    return 0;
}

static int fe_compile_common(const char *path, const uint8_t *preloaded,
                             size_t preloaded_len, AegirCompile *out,
                             Diag *diag, int *out_errno, bool with_prelude) {
    char *canon;
    size_t entry_idx = 0;
    int rc;
    char *stdlib = NULL;
    char *prelude_file = NULL;
    size_t prelude_idx = 0;
    bool have_prelude = false;
    const char *entry = path;

    aegir_compile_init(out);
    out->entry_path_owned = fe_xstrdup(entry);
    if (preloaded != NULL) {
        canon = fe_xstrdup(entry);
    } else {
        canon = fe_canonical_path(path);
    }
    rc = fe_load_module(out, path, canon, true, preloaded, preloaded_len,
                        &entry_idx, diag, false, 0);
    free(canon);
    if (rc != 0) {
        if (rc == 2 && out_errno != NULL) {
            *out_errno = errno;
        }
        return rc;
    }
    if (with_prelude) {
        stdlib = fe_locate_stdlib_dir();
        if (stdlib != NULL) {
            size_t n = strlen(stdlib) + 1u + strlen("prelude.agr") + 1u;
            prelude_file = (char *)xmalloc_or_fatal(n);
            snprintf(prelude_file, n, "%s/prelude.agr", stdlib);
            if (fe_path_exists(prelude_file)) {
                char *pcanon = fe_canonical_path(prelude_file);
                bool same = false;
                size_t j;
                for (j = 0; j < out->nmods; j++) {
                    if (strcmp(out->mods[j].canon, pcanon) == 0) {
                        same = true;
                        break;
                    }
                }
                if (!same) {
                    size_t pstart = out->prog->nimports;
                    rc = fe_load_module(out, prelude_file, pcanon, false,
                                        NULL, 0, &prelude_idx, diag, false, 0);
                    if (rc != 0) {
                        free(pcanon);
                        free(prelude_file);
                        free(stdlib);
                        return rc;
                    }
                    out->mods[prelude_idx].imp_start = pstart;
                    have_prelude = true;
                }
                free(pcanon);
            }
            free(stdlib);
        }
    }
    out->mods[entry_idx].imp_start = 0;
    rc = fe_process_imports(out, entry_idx, entry, diag, 0);
    if (rc == 0 && have_prelude) {
        rc = fe_process_imports(out, prelude_idx, entry, diag, 0);
        if (rc == 0) {
            out->mods[prelude_idx].state = 2;
        }
    }
    free(prelude_file);
    if (rc != 0) {
        return rc;
    }
    out->mods[entry_idx].state = 2;
    if (!source_map_finalize(&out->map, &out->vsrc)) {
        return 2;
    }
    out->prog->srcmap = &out->map;
    out->prog->entry_src = &out->src;
    (void)preloaded_len;
    return 0;
}

int aegir_compile_load_path(const char *path, AegirCompile *out, Diag *diag,
                            int *out_errno, bool with_prelude) {
    return fe_compile_common(path, NULL, 0, out, diag, out_errno,
                             with_prelude);
}

int aegir_compile_load_text(const char *display_path, const uint8_t *data,
                            size_t len, AegirCompile *out, Diag *diag,
                            int *out_errno, bool with_prelude) {
    return fe_compile_common(display_path, data, len, out, diag, out_errno,
                             with_prelude);
}

int aegir_compile_check(AegirCompile *c, Diag *diag) {
    if (c->checked) {
        return 0;
    }
    if (!sema_check(c->prog, &c->src, &c->arena, diag)) {
        return 1;
    }
    c->checked = true;
    return 0;
}

int aegir_compile_check_library(AegirCompile *c, Diag *diag) {
    if (c->checked) {
        return 0;
    }
    if (!sema_check_library(c->prog, &c->src, &c->arena, diag)) {
        return 1;
    }
    c->checked = true;
    return 0;
}

bool aegir_compile_locate(const AegirCompile *c, size_t offset,
                          const char **out_path, size_t *out_line,
                          size_t *out_col, size_t *out_local_offset) {
    size_t line = 1;
    size_t col = 1;
    const SourceModule *mod = NULL;
    if (c == NULL) {
        return false;
    }
    if (!source_map_lookup(&c->map, offset, &line, &col, &mod) ||
        mod == NULL) {
        return false;
    }
    if (out_path != NULL) {
        *out_path = mod->path;
    }
    if (out_line != NULL) {
        *out_line = line;
    }
    if (out_col != NULL) {
        *out_col = col;
    }
    if (out_local_offset != NULL) {
        *out_local_offset = offset >= mod->base ? offset - mod->base : 0;
    }
    return true;
}

void aegir_compile_render_diag(const AegirCompile *c, const char *entry_path,
                               const Diag *diag, bool json) {
    if (diag == NULL || diag->code == DIAG_NONE) {
        if (json) {
            diag_render_json(entry_path, NULL, NULL);
        }
        return;
    }
    if (c != NULL && c->diag_mod != NULL) {
        const SourceModule *mod = c->diag_mod;
        Diag local = *diag;
        local.offset = (diag->offset >= mod->base)
                           ? diag->offset - mod->base
                           : 0;
        if (json) {
            diag_render_json(mod->path, mod->src, &local);
        } else {
            diag_render(mod->path, mod->src, &local);
        }
        return;
    }
    if (c != NULL) {
        size_t line = 1;
        size_t col = 1;
        const SourceModule *mod = NULL;
        if (source_map_lookup(&c->map, diag->offset, &line, &col, &mod) &&
            mod != NULL) {
            Diag local = *diag;
            local.offset = (diag->offset >= mod->base)
                               ? diag->offset - mod->base
                               : 0;
            if (json) {
                diag_render_json(mod->path, mod->src, &local);
            } else {
                diag_render(mod->path, mod->src, &local);
            }
            return;
        }
    }
    if (json) {
        diag_render_json(entry_path, NULL, diag);
    } else {
        diag_render(entry_path, NULL, diag);
    }
}
