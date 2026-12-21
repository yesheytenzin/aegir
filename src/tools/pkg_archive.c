#include "tools/pkg_archive.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "common/sha256.h"
#include "common/util.h"

#define PKG_ARCHIVE_MAX_BYTES (64u * 1024u * 1024u)
#define PKG_ARCHIVE_MAX_FILES 10000u
#define PKG_ARCHIVE_MAX_ENTRY (16u * 1024u * 1024u)
#define PKG_ARCHIVE_MAX_PATH 1024u
#define PKG_FETCH_MAX_BYTES (64u * 1024u * 1024u)

static char *axdup(const char *s) {
    size_t n = strlen(s) + 1u;
    char *p = (char *)xmalloc_or_fatal(n);
    memcpy(p, s, n);
    return p;
}

static void set_err(char *err, size_t cap, const char *msg) {
    if (err != NULL && cap > 0) {
        snprintf(err, cap, "%s", msg);
    }
}

static bool write_all_fd(int fd, const void *data, size_t len) {
    const unsigned char *p = (const unsigned char *)data;
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, p + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

static bool mkdir_p(const char *path) {
    char buf[4096];
    size_t len = strlen(path);
    size_t i;
    if (len == 0 || len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1u);
    for (i = 1; i < len; i++) {
        if (buf[i] == '/') {
            buf[i] = '\0';
            if (mkdir(buf, 0755) != 0 && errno != EEXIST) return false;
            buf[i] = '/';
        }
    }
    if (mkdir(buf, 0755) != 0 && errno != EEXIST) return false;
    return true;
}

static char *join_path(const char *a, const char *b) {
    size_t n = strlen(a) + 1u + strlen(b) + 1u;
    char *out = (char *)xmalloc_or_fatal(n);
    if (a[0] == '\0' || strcmp(a, ".") == 0) {
        snprintf(out, n, "%s", b);
    } else if (b[0] == '/') {
        snprintf(out, n, "%s", b);
    } else {
        snprintf(out, n, "%s/%s", a, b);
    }
    return out;
}

bool pkg_run_argv(char *const argv[], const char *cwd, const char *stdin_path,
                  const char *stdout_path, char *err, size_t err_cap,
                  int *out_exit) {
    int err_pipe[2];
    pid_t pid;
    int status = 0;
    size_t elen = 0;
    if (err != NULL && err_cap > 0) err[0] = '\0';
    if (pipe(err_pipe) != 0) return false;
    pid = fork();
    if (pid < 0) {
        close(err_pipe[0]);
        close(err_pipe[1]);
        return false;
    }
    if (pid == 0) {
        int devnull;
        close(err_pipe[0]);
        if (dup2(err_pipe[1], 2) < 0) _exit(126);
        close(err_pipe[1]);
        if (stdin_path != NULL) {
            int fd = open(stdin_path, O_RDONLY);
            if (fd < 0) _exit(126);
            if (dup2(fd, 0) < 0) _exit(126);
            close(fd);
        } else {
            devnull = open("/dev/null", O_RDONLY);
            if (devnull >= 0) {
                (void)dup2(devnull, 0);
                close(devnull);
            }
        }
        if (stdout_path != NULL) {
            int fd = open(stdout_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd < 0) _exit(126);
            if (dup2(fd, 1) < 0) _exit(126);
            close(fd);
        } else {
            devnull = open("/dev/null", O_WRONLY);
            if (devnull >= 0) {
                (void)dup2(devnull, 1);
                close(devnull);
            }
        }
        if (cwd != NULL && chdir(cwd) != 0) _exit(126);
        execvp(argv[0], argv);
        _exit(127);
    }
    close(err_pipe[1]);
    for (;;) {
        char buf[512];
        ssize_t n = read(err_pipe[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        if (err != NULL && err_cap > 1 && elen + 1 < err_cap) {
            size_t take = (size_t)n;
            if (take > err_cap - 1 - elen) take = err_cap - 1 - elen;
            memcpy(err + elen, buf, take);
            elen += take;
            err[elen] = '\0';
        }
    }
    close(err_pipe[0]);
    for (;;) {
        pid_t r = waitpid(pid, &status, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        break;
    }
    if (out_exit != NULL) {
        if (WIFEXITED(status)) *out_exit = WEXITSTATUS(status);
        else if (WIFSIGNALED(status)) *out_exit = 128 + WTERMSIG(status);
        else *out_exit = 1;
    }
    return true;
}

bool pkg_url_allowed(const char *url, bool allow_file) {
    size_t i;
    if (url == NULL) return false;
    for (i = 0; url[i] != '\0'; i++) {
        unsigned char c = (unsigned char)url[i];
        if (c <= 0x20u || c == 0x7fu) return false;
    }
    if (strncmp(url, "https://", 8) == 0) {
        const char *auth = url + 8;
        const char *p = auth;
        while (*p != '\0' && *p != '/' && *p != '?' && *p != '#') {
            if (*p == '@' || *p == '\\') return false;
            p++;
        }
        return p != auth;
    }
    if (allow_file && strncmp(url, "file://", 7) == 0) {
        return url[7] == '/';
    }
    return false;
}

static bool file_url_path(const char *url, char *out, size_t cap) {
    const char *p = url + 7;
    size_t len = strlen(p);
    if (len == 0 || len >= cap || p[0] != '/') return false;
    memcpy(out, p, len + 1u);
    return true;
}

static bool copy_file(const char *src, const char *dst, char *err,
                      size_t err_cap) {
    FILE *in = fopen(src, "rb");
    FILE *out;
    unsigned char buf[8192];
    size_t total = 0;
    if (in == NULL) {
        set_err(err, err_cap, "cannot open source file for fetch");
        return false;
    }
    out = fopen(dst, "wb");
    if (out == NULL) {
        fclose(in);
        set_err(err, err_cap, "cannot create destination file for fetch");
        return false;
    }
    for (;;) {
        size_t n = fread(buf, 1, sizeof(buf), in);
        if (n > 0) {
            total += n;
            if (total > PKG_FETCH_MAX_BYTES || fwrite(buf, 1, n, out) != n) {
                fclose(in);
                fclose(out);
                unlink(dst);
                set_err(err, err_cap, "fetched file exceeds size limit or write failed");
                return false;
            }
        }
        if (n < sizeof(buf)) {
            if (ferror(in)) {
                fclose(in);
                fclose(out);
                unlink(dst);
                set_err(err, err_cap, "read error while fetching");
                return false;
            }
            break;
        }
    }
    fclose(in);
    if (fclose(out) != 0) {
        unlink(dst);
        set_err(err, err_cap, "write error while fetching");
        return false;
    }
    return true;
}

static bool registry_load_token(char *out, size_t cap, char *err,
                                size_t err_cap) {
    const char *tok = getenv("AEGIR_REGISTRY_TOKEN");
    const char *file = getenv("AEGIR_REGISTRY_TOKEN_FILE");
    size_t len = 0;
    size_t i;
    out[0] = '\0';
    if (tok != NULL && tok[0] != '\0') {
        len = strlen(tok);
        if (len >= cap) {
            set_err(err, err_cap, "registry auth token is too long");
            return false;
        }
        memcpy(out, tok, len + 1u);
    } else if (file != NULL && file[0] != '\0') {
        struct stat sb;
        int fd;
        if (strlen(file) >= 4096u || lstat(file, &sb) != 0 ||
            !S_ISREG(sb.st_mode) || sb.st_size < 0 || sb.st_size > 4096) {
            set_err(err, err_cap,
                    "registry auth token file must be a bounded regular non-symlink file");
            return false;
        }
        fd = open(file, O_RDONLY | O_NOFOLLOW);
        if (fd < 0) {
            set_err(err, err_cap, "cannot read registry auth token file");
            return false;
        }
        len = 0;
        while (len + 1u < cap) {
            ssize_t n = read(fd, out + len, cap - 1u - len);
            if (n < 0) {
                if (errno == EINTR) continue;
                close(fd);
                set_err(err, err_cap, "cannot read registry auth token file");
                return false;
            }
            if (n == 0) break;
            len += (size_t)n;
        }
        close(fd);
        if (len + 1u >= cap) {
            set_err(err, err_cap, "registry auth token file is too large");
            return false;
        }
        out[len] = '\0';
        while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r')) {
            out[--len] = '\0';
        }
    } else {
        return true;
    }
    if (len == 0) {
        set_err(err, err_cap, "registry auth token is empty");
        return false;
    }
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)out[i];
        if (c < 0x21u || c > 0x7eu) {
            set_err(err, err_cap,
                    "registry auth token contains invalid characters");
            return false;
        }
    }
    return true;
}

bool pkg_fetch_url(const char *url, const char *dest_path, char *err,
                   size_t err_cap) {
    char tmp[4096];
    int n;
    int tfd;
    bool ok = false;
    char cfg_path[128] = "";
    struct stat sb;
    if (!pkg_url_allowed(url, true)) {
        set_err(err, err_cap,
                "unsupported or insecure URL scheme (https:// required; credentials in URLs are rejected)");
        return false;
    }
    n = snprintf(tmp, sizeof(tmp), "%s.tmp.XXXXXX", dest_path);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) {
        set_err(err, err_cap, "fetch destination path too long");
        return false;
    }
    tfd = mkstemp(tmp);
    if (tfd < 0) {
        set_err(err, err_cap, "cannot create temporary fetch file");
        return false;
    }
    close(tfd);
    if (strncmp(url, "file://", 7) == 0) {
        char src[4096];
        if (!file_url_path(url, src, sizeof(src))) {
            set_err(err, err_cap, "invalid file:// URL");
            unlink(tmp);
            return false;
        }
        if (!copy_file(src, tmp, err, err_cap)) {
            unlink(tmp);
            return false;
        }
        ok = true;
    } else {
        char *argv[24];
        char url_copy[4096];
        char ca_path[4096];
        char token[4096];
        char cfg_line[4300];
        size_t k = 0;
        int rc = 0;
        char cerr[512];
        int cfg_fd = -1;
        const char *ca_env = getenv("AEGIR_REGISTRY_CA_FILE");
        if (strlen(url) >= sizeof(url_copy)) {
            set_err(err, err_cap, "URL too long");
            unlink(tmp);
            return false;
        }
        memcpy(url_copy, url, strlen(url) + 1u);
        if (!registry_load_token(token, sizeof(token), err, err_cap)) {
            unlink(tmp);
            return false;
        }
        if (token[0] != '\0') {
            int cl;
            snprintf(cfg_path, sizeof(cfg_path), "/tmp/aegir-curl-XXXXXX");
            cfg_fd = mkstemp(cfg_path);
            if (cfg_fd < 0) {
                set_err(err, err_cap, "cannot create registry auth config");
                unlink(tmp);
                return false;
            }
            cl = snprintf(cfg_line, sizeof(cfg_line),
                          "header = \"Authorization: Bearer %s\"\n", token);
            {
                bool wrote = false;
                int closed;
                if (cl > 0 && (size_t)cl < sizeof(cfg_line)) {
                    wrote = write_all_fd(cfg_fd, cfg_line, (size_t)cl);
                }
                closed = close(cfg_fd);
                cfg_fd = -1;
                if (!wrote || closed != 0) {
                    set_err(err, err_cap, "cannot write registry auth config");
                    unlink(cfg_path);
                    unlink(tmp);
                    return false;
                }
            }
        }
        if (ca_env != NULL && ca_env[0] != '\0') {
            if (strlen(ca_env) >= sizeof(ca_path) ||
                lstat(ca_env, &sb) != 0 || !S_ISREG(sb.st_mode)) {
                set_err(err, err_cap,
                        "AEGIR_REGISTRY_CA_FILE must be a regular file");
                if (cfg_path[0] != '\0') unlink(cfg_path);
                unlink(tmp);
                return false;
            }
            snprintf(ca_path, sizeof(ca_path), "%s", ca_env);
        } else {
            ca_path[0] = '\0';
        }
        argv[k++] = (char *)"curl";
        argv[k++] = (char *)"--fail";
        argv[k++] = (char *)"--silent";
        argv[k++] = (char *)"--show-error";
        argv[k++] = (char *)"--location";
        argv[k++] = (char *)"--max-redirs";
        argv[k++] = (char *)"5";
        argv[k++] = (char *)"--proto";
        argv[k++] = (char *)"=https";
        argv[k++] = (char *)"--proto-redir";
        argv[k++] = (char *)"=https";
        argv[k++] = (char *)"--tlsv1.2";
        argv[k++] = (char *)"--max-time";
        argv[k++] = (char *)"60";
        argv[k++] = (char *)"--max-filesize";
        argv[k++] = (char *)"67108864";
        if (ca_path[0] != '\0') {
            argv[k++] = (char *)"--cacert";
            argv[k++] = ca_path;
        }
        if (cfg_path[0] != '\0') {
            argv[k++] = (char *)"--config";
            argv[k++] = cfg_path;
        }
        argv[k++] = (char *)"-o";
        argv[k++] = tmp;
        argv[k++] = url_copy;
        argv[k] = NULL;
        if (!pkg_run_argv(argv, NULL, NULL, NULL, cerr, sizeof(cerr), &rc)) {
            set_err(err, err_cap, "failed to invoke curl");
            if (cfg_path[0] != '\0') unlink(cfg_path);
            unlink(tmp);
            return false;
        }
        if (cfg_path[0] != '\0') {
            unlink(cfg_path);
            cfg_path[0] = '\0';
        }
        memset(token, 0, sizeof(token));
        if (rc != 0) {
            unlink(tmp);
            if (err != NULL && err_cap > 0) {
                snprintf(err, err_cap, "HTTPS fetch failed (curl exit %d): %.200s",
                         rc, cerr);
            }
            return false;
        }
        ok = true;
    }
    if (ok) {
        if (lstat(tmp, &sb) != 0 || !S_ISREG(sb.st_mode) || sb.st_size < 0 ||
            (uint64_t)sb.st_size > PKG_FETCH_MAX_BYTES) {
            ok = false;
            set_err(err, err_cap, "fetched file is invalid or too large");
        }
    }
    if (!ok) {
        unlink(tmp);
        return false;
    }
    if (rename(tmp, dest_path) != 0) {
        unlink(tmp);
        set_err(err, err_cap, "cannot install fetched file atomically");
        return false;
    }
    return true;
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

long pkg_hex_decode(const char *hex, unsigned char *out, size_t out_cap) {
    size_t len;
    size_t i;
    if (hex == NULL) return -1;
    len = strlen(hex);
    if (len % 2u != 0 || len / 2u > out_cap) return -1;
    for (i = 0; i < len; i += 2) {
        int hi = hex_nibble(hex[i]);
        int lo = hex_nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return -1;
        out[i / 2u] = (unsigned char)((hi << 4) | lo);
    }
    return (long)(len / 2u);
}

void pkg_hex_encode(const unsigned char *data, size_t len, char *out) {
    static const char HEX[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < len; i++) {
        out[i * 2u] = HEX[data[i] >> 4];
        out[i * 2u + 1u] = HEX[data[i] & 0x0f];
    }
    out[len * 2u] = '\0';
}

bool pkg_verify_signature(const char *file_path, const char *signature_hex,
                          const char *key_path, char *err, size_t err_cap) {
    unsigned char sig[512];
    long siglen;
    char sig_path[64] = "/tmp/aegir-sig-XXXXXX";
    char key_copy[4096];
    char file_copy[4096];
    int fd;
    char *argv[16];
    size_t k = 0;
    int rc = 0;
    char cerr[512];
    if (strlen(key_path) >= sizeof(key_copy) ||
        strlen(file_path) >= sizeof(file_copy)) {
        set_err(err, err_cap, "signature input path too long");
        return false;
    }
    memcpy(key_copy, key_path, strlen(key_path) + 1u);
    memcpy(file_copy, file_path, strlen(file_path) + 1u);
    if (signature_hex == NULL || signature_hex[0] == '\0') {
        set_err(err, err_cap, "missing signature");
        return false;
    }
    siglen = pkg_hex_decode(signature_hex, sig, sizeof(sig));
    if (siglen <= 0) {
        set_err(err, err_cap, "malformed signature hex");
        return false;
    }
    fd = mkstemp(sig_path);
    if (fd < 0) {
        set_err(err, err_cap, "cannot create signature temp file");
        return false;
    }
    if (!write_all_fd(fd, sig, (size_t)siglen) || close(fd) != 0) {
        close(fd);
        unlink(sig_path);
        set_err(err, err_cap, "cannot write signature temp file");
        return false;
    }
    argv[k++] = (char *)"openssl";
    argv[k++] = (char *)"pkeyutl";
    argv[k++] = (char *)"-verify";
    argv[k++] = (char *)"-pubin";
    argv[k++] = (char *)"-inkey";
    argv[k++] = key_copy;
    argv[k++] = (char *)"-rawin";
    argv[k++] = (char *)"-in";
    argv[k++] = file_copy;
    argv[k++] = (char *)"-sigfile";
    argv[k++] = (char *)sig_path;
    argv[k] = NULL;
    {
        bool ran = pkg_run_argv(argv, NULL, NULL, NULL, cerr, sizeof(cerr), &rc);
        unlink(sig_path);
        if (!ran) {
            set_err(err, err_cap, "failed to invoke openssl");
            return false;
        }
    }
    if (rc != 0) {
        if (err != NULL && err_cap > 0) {
            snprintf(err, err_cap, "signature verification failed: %.160s", cerr);
        }
        return false;
    }
    return true;
}

/* ---- safe tar extractor ------------------------------------------- */

typedef struct TarState {
    const char *dest;
    size_t total_bytes;
    size_t file_count;
    char *pax_path;
    char *gnu_path;
} TarState;

static bool safe_rel_path(const char *path, char *out, size_t cap) {
    size_t len;
    size_t i;
    if (path == NULL || path[0] == '\0') return false;
    if (path[0] == '/') return false;
    len = strlen(path);
    if (len >= cap) return false;
    for (i = 0; i < len; i++) {
        if (path[i] == '\\' && path[i + 1] == '\0') {
            /* trailing backslash is a literal filename char on POSIX */
        }
    }
    /* Reject any ".." path component and NUL-free normalized empty segments. */
    {
        const char *p = path;
        while (*p != '\0') {
            const char *slash = strchr(p, '/');
            size_t seg = slash != NULL ? (size_t)(slash - p) : strlen(p);
            if (seg == 2 && p[0] == '.' && p[1] == '.') return false;
            if (seg == 0) return false;
            if (slash == NULL) break;
            p = slash + 1;
            if (*p == '\0') return false; /* trailing slash handled by caller */
        }
    }
    memcpy(out, path, len + 1u);
    return true;
}

static bool ensure_parent(const char *path) {
    char buf[4096];
    size_t len = strlen(path);
    size_t i;
    if (len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1u);
    for (i = 1; i < len; i++) {
        struct stat sb;
        if (buf[i] != '/') continue;
        buf[i] = '\0';
        if (lstat(buf, &sb) == 0) {
            if (!S_ISDIR(sb.st_mode)) return false;
        } else if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
            return false;
        }
        buf[i] = '/';
    }
    return true;
}

static bool make_dirs(const char *path) {
    char buf[4096];
    size_t len = strlen(path);
    size_t i;
    if (len == 0 || len >= sizeof(buf)) return false;
    memcpy(buf, path, len + 1u);
    for (i = 1; i <= len; i++) {
        struct stat sb;
        if (buf[i] != '/' && buf[i] != '\0') continue;
        {
            char saved = buf[i];
            buf[i] = '\0';
            if (lstat(buf, &sb) == 0) {
                if (!S_ISDIR(sb.st_mode)) return false;
            } else if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
                return false;
            }
            buf[i] = saved;
        }
    }
    return true;
}

static bool write_tar_file(TarState *st, const char *rel, const unsigned char *data,
                           size_t size, char *err, size_t err_cap) {
    char clean[PKG_ARCHIVE_MAX_PATH];
    char full[4096];
    int fd;
    if (!safe_rel_path(rel, clean, sizeof(clean))) {
        set_err(err, err_cap, "archive contains unsafe path");
        return false;
    }
    if (strlen(st->dest) + 1u + strlen(clean) + 1u >= sizeof(full)) {
        set_err(err, err_cap, "archive path too long");
        return false;
    }
    {
        size_t dl = strlen(st->dest);
        size_t cl = strlen(clean);
        memcpy(full, st->dest, dl);
        full[dl] = '/';
        memcpy(full + dl + 1u, clean, cl + 1u);
    }
    if (!ensure_parent(full)) {
        set_err(err, err_cap, "archive parent path is unsafe");
        return false;
    }
    fd = open(full, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0644);
    if (fd < 0) {
        set_err(err, err_cap, "cannot write extracted archive file");
        return false;
    }
    if (!write_all_fd(fd, data, size) || close(fd) != 0) {
        close(fd);
        set_err(err, err_cap, "failed writing extracted archive file");
        return false;
    }
    return true;
}

static bool parse_octal(const unsigned char *field, size_t len, uint64_t *out) {
    uint64_t v = 0;
    size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == '\0')) i++;
    if (i >= len) {
        *out = 0;
        return true;
    }
    if (field[i] == '\0') {
        *out = 0;
        return true;
    }
    for (; i < len && field[i] != '\0' && field[i] != ' '; i++) {
        if (field[i] < '0' || field[i] > '7') return false;
        if (v > (UINT64_MAX >> 3)) return false;
        v = (v << 3) | (uint64_t)(field[i] - '0');
    }
    *out = v;
    return true;
}

static bool parse_pax_path(const unsigned char *data, size_t len, char **out) {
    size_t pos = 0;
    while (pos < len) {
        size_t rec_len = 0;
        size_t digits = 0;
        while (pos + digits < len && data[pos + digits] >= '0' &&
               data[pos + digits] <= '9') {
            rec_len = rec_len * 10u + (size_t)(data[pos + digits] - '0');
            digits++;
            if (rec_len > 1u << 20) return false;
        }
        if (digits == 0 || pos + digits >= len || data[pos + digits] != ' ') {
            return false;
        }
        if (rec_len < digits + 2u || pos + rec_len > len) return false;
        {
            const unsigned char *kv = data + pos + digits + 1u;
            size_t kvlen = rec_len - digits - 2u; /* trailing newline */
            if (kvlen >= 6u && memcmp(kv, "path=", 5) == 0) {
                char *p = (char *)xmalloc_or_fatal(kvlen - 4u);
                memcpy(p, kv + 5, kvlen - 5u);
                p[kvlen - 5u] = '\0';
                free(*out);
                *out = p;
            }
        }
        pos += rec_len;
    }
    return true;
}

static bool tar_extract_fp(FILE *fp, const char *dest, char *err,
                           size_t err_cap, TarState *st) {
    unsigned char hdr[512];
    st->dest = dest;
    st->total_bytes = 0;
    st->file_count = 0;
    st->pax_path = NULL;
    st->gnu_path = NULL;
    for (;;) {
        size_t got = fread(hdr, 1, sizeof(hdr), fp);
        bool empty = true;
        size_t i;
        if (got == 0) break;
        if (got != sizeof(hdr)) {
            set_err(err, err_cap, "truncated tar header");
            goto fail;
        }
        for (i = 0; i < sizeof(hdr); i++) {
            if (hdr[i] != 0) { empty = false; break; }
        }
        if (empty) break;
        {
            uint64_t stored = 0;
            uint64_t sum = 0;
            unsigned char typeflag = hdr[156];
            uint64_t size = 0;
            char name_buf[256];
            char prefix_buf[256];
            char *full_name = NULL;
            if (!parse_octal(hdr + 148, 8, &stored) ||
                !parse_octal(hdr + 124, 12, &size)) {
                set_err(err, err_cap, "invalid tar numeric field");
                goto fail;
            }
            for (i = 0; i < sizeof(hdr); i++) {
                unsigned char c = (i >= 148 && i < 156) ? ' ' : hdr[i];
                sum += c;
            }
            if ((sum & 0xffffu) != (stored & 0xffffu) && sum != stored) {
                set_err(err, err_cap, "invalid tar header checksum");
                goto fail;
            }
            if (size > PKG_ARCHIVE_MAX_BYTES ||
                st->total_bytes + (size_t)size > PKG_ARCHIVE_MAX_BYTES) {
                set_err(err, err_cap, "archive exceeds total size limit");
                goto fail;
            }
            memcpy(name_buf, hdr, 100);
            name_buf[100] = '\0';
            memcpy(prefix_buf, hdr + 345, 155);
            prefix_buf[155] = '\0';
            if (typeflag == 'x' || typeflag == 'g' || typeflag == 'L') {
                unsigned char *data = NULL;
                size_t padded = ((size_t)size + 511u) & ~(size_t)511u;
                if (size > PKG_ARCHIVE_MAX_ENTRY) {
                    set_err(err, err_cap, "tar metadata entry too large");
                    goto fail;
                }
                if (typeflag == 'g') {
                    if (fseek(fp, (long)padded, SEEK_CUR) != 0) {
                        set_err(err, err_cap, "truncated tar metadata");
                        goto fail;
                    }
                    continue;
                }
                data = (unsigned char *)xmalloc_or_fatal((size_t)size + 1u);
                if (fread(data, 1, (size_t)size, fp) != (size_t)size) {
                    free(data);
                    set_err(err, err_cap, "truncated tar metadata");
                    goto fail;
                }
                if (fseek(fp, (long)(padded - (size_t)size), SEEK_CUR) != 0) {
                    free(data);
                    set_err(err, err_cap, "truncated tar metadata padding");
                    goto fail;
                }
                if (typeflag == 'x') {
                    if (!parse_pax_path(data, (size_t)size, &st->pax_path)) {
                        free(data);
                        set_err(err, err_cap, "malformed pax header");
                        goto fail;
                    }
                } else {
                    char *p = (char *)xmalloc_or_fatal((size_t)size + 1u);
                    memcpy(p, data, (size_t)size);
                    p[size] = '\0';
                    free(st->gnu_path);
                    st->gnu_path = p;
                }
                free(data);
                continue;
            }
            if (prefix_buf[0] != '\0') {
                size_t need = strlen(prefix_buf) + 1u + strlen(name_buf) + 1u;
                full_name = (char *)xmalloc_or_fatal(need);
                snprintf(full_name, need, "%s/%s", prefix_buf, name_buf);
            } else {
                full_name = axdup(name_buf);
            }
            if (st->pax_path != NULL) {
                free(full_name);
                full_name = axdup(st->pax_path);
                free(st->pax_path);
                st->pax_path = NULL;
            } else if (st->gnu_path != NULL) {
                free(full_name);
                full_name = axdup(st->gnu_path);
                free(st->gnu_path);
                st->gnu_path = NULL;
            }
            if (size > PKG_ARCHIVE_MAX_ENTRY) {
                free(full_name);
                set_err(err, err_cap, "archive entry exceeds size limit");
                goto fail;
            }
            if (st->file_count++ >= PKG_ARCHIVE_MAX_FILES) {
                free(full_name);
                set_err(err, err_cap, "archive contains too many entries");
                goto fail;
            }
            st->total_bytes += (size_t)size;
            if (typeflag == '5') {
                char clean[PKG_ARCHIVE_MAX_PATH];
                char full[4096];
                size_t nlen = strlen(full_name);
                if (nlen > 0 && full_name[nlen - 1] == '/') full_name[nlen - 1] = '\0';
                if (!safe_rel_path(full_name, clean, sizeof(clean))) {
                    free(full_name);
                    set_err(err, err_cap, "archive contains unsafe directory path");
                    goto fail;
                }
                if (strlen(dest) + 1u + strlen(clean) + 1u >= sizeof(full)) {
                    free(full_name);
                    set_err(err, err_cap, "archive path too long");
                    goto fail;
                }
                {
                    size_t dl = strlen(dest);
                    size_t cl = strlen(clean);
                    memcpy(full, dest, dl);
                    full[dl] = '/';
                    memcpy(full + dl + 1u, clean, cl + 1u);
                }
                if (!make_dirs(full)) {
                    free(full_name);
                    set_err(err, err_cap, "cannot create archive directory");
                    goto fail;
                }
                free(full_name);
                if (fseek(fp, (long)(((size_t)size + 511u) & ~(size_t)511u),
                          SEEK_CUR) != 0) {
                    set_err(err, err_cap, "truncated tar entry");
                    goto fail;
                }
            } else if (typeflag == '0' || typeflag == '\0') {
                unsigned char *data = NULL;
                size_t padded = ((size_t)size + 511u) & ~(size_t)511u;
                if (size > 0) {
                    data = (unsigned char *)xmalloc_or_fatal((size_t)size);
                    if (fread(data, 1, (size_t)size, fp) != (size_t)size) {
                        free(data);
                        free(full_name);
                        set_err(err, err_cap, "truncated tar file data");
                        goto fail;
                    }
                }
                if (!write_tar_file(st, full_name, data, (size_t)size, err,
                                    err_cap)) {
                    free(data);
                    free(full_name);
                    goto fail;
                }
                free(data);
                free(full_name);
                if (fseek(fp, (long)(padded - (size_t)size), SEEK_CUR) != 0) {
                    set_err(err, err_cap, "truncated tar entry padding");
                    goto fail;
                }
            } else {
                free(full_name);
                set_err(err, err_cap, "archive contains links or unsupported entry types");
                goto fail;
            }
        }
    }
    free(st->pax_path);
    free(st->gnu_path);
    st->pax_path = NULL;
    st->gnu_path = NULL;
    return true;
fail:
    free(st->pax_path);
    free(st->gnu_path);
    st->pax_path = NULL;
    st->gnu_path = NULL;
    return false;
}

static bool gunzip_to_file(const char *src, const char *dst, char *err,
                           size_t err_cap) {
    int pipefd[2];
    pid_t pid;
    int status = 0;
    int outfd;
    size_t total = 0;
    if (pipe(pipefd) != 0) return false;
    pid = fork();
    if (pid < 0) {
        close(pipefd[0]);
        close(pipefd[1]);
        return false;
    }
    if (pid == 0) {
        char src_copy[4096];
        int in;
        close(pipefd[0]);
        if (strlen(src) >= sizeof(src_copy)) _exit(126);
        memcpy(src_copy, src, strlen(src) + 1u);
        in = open(src_copy, O_RDONLY);
        if (in < 0) _exit(126);
        if (dup2(in, 0) < 0 || dup2(pipefd[1], 1) < 0) _exit(126);
        close(in);
        close(pipefd[1]);
        {
            char *argv[4];
            argv[0] = (char *)"gzip";
            argv[1] = (char *)"-dc";
            argv[2] = src_copy;
            argv[3] = NULL;
            execvp(argv[0], argv);
        }
        _exit(127);
    }
    close(pipefd[1]);
    outfd = open(dst, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (outfd < 0) {
        close(pipefd[0]);
        waitpid(pid, &status, 0);
        set_err(err, err_cap, "cannot create decompressed archive temp file");
        return false;
    }
    for (;;) {
        unsigned char buf[8192];
        ssize_t n = read(pipefd[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        total += (size_t)n;
        if (total > PKG_ARCHIVE_MAX_BYTES || !write_all_fd(outfd, buf, (size_t)n)) {
            close(pipefd[0]);
            close(outfd);
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            unlink(dst);
            set_err(err, err_cap, "decompressed archive exceeds size limit");
            return false;
        }
    }
    close(pipefd[0]);
    if (close(outfd) != 0) {
        kill(pid, SIGKILL);
        waitpid(pid, &status, 0);
        unlink(dst);
        set_err(err, err_cap, "cannot write decompressed archive");
        return false;
    }
    for (;;) {
        if (waitpid(pid, &status, 0) >= 0) break;
        if (errno != EINTR) break;
    }
    if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
        unlink(dst);
        set_err(err, err_cap, "gzip decompression failed");
        return false;
    }
    if (!WIFEXITED(status)) {
        unlink(dst);
        set_err(err, err_cap, "gzip decompression failed");
        return false;
    }
    return true;
}

static bool dir_is_single_root(const char *dest, char **out_root) {
    DIR *d;
    struct dirent *de;
    size_t count = 0;
    char *entry = NULL;
    bool only_dir = true;
    d = opendir(dest);
    if (d == NULL) return false;
    while ((de = readdir(d)) != NULL) {
        char full[4096];
        struct stat sb;
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        count++;
        if (count > 1) break;
        entry = axdup(de->d_name);
        snprintf(full, sizeof(full), "%s/%s", dest, de->d_name);
        if (lstat(full, &sb) != 0 || !S_ISDIR(sb.st_mode)) only_dir = false;
    }
    closedir(d);
    if (count == 1 && only_dir && entry != NULL) {
        *out_root = join_path(dest, entry);
        free(entry);
        return true;
    }
    free(entry);
    *out_root = axdup(dest);
    return true;
}

bool pkg_extract_archive(const char *archive_path, const char *dest_dir,
                         char **out_root, char *err, size_t err_cap) {
    FILE *fp;
    unsigned char magic[2] = {0, 0};
    char tmp_tar[4096];
    bool compressed = false;
    TarState st;
    memset(&st, 0, sizeof(st));
    *out_root = NULL;
    fp = fopen(archive_path, "rb");
    if (fp == NULL) {
        set_err(err, err_cap, "cannot open package archive");
        return false;
    }
    if (fread(magic, 1, 2, fp) == 2 && magic[0] == 0x1f && magic[1] == 0x8b) {
        compressed = true;
    }
    fclose(fp);
    if (!make_dirs(dest_dir)) {
        set_err(err, err_cap, "cannot create extraction directory");
        return false;
    }
    snprintf(tmp_tar, sizeof(tmp_tar), "%s.tar.tmp.%ld", archive_path,
             (long)getpid());
    if (compressed) {
        if (!gunzip_to_file(archive_path, tmp_tar, err, err_cap)) return false;
        fp = fopen(tmp_tar, "rb");
    } else {
        fp = fopen(archive_path, "rb");
    }
    if (fp == NULL) {
        if (compressed) unlink(tmp_tar);
        set_err(err, err_cap, "cannot reopen package archive");
        return false;
    }
    {
        bool ok = tar_extract_fp(fp, dest_dir, err, err_cap, &st);
        fclose(fp);
        if (compressed) unlink(tmp_tar);
        if (!ok) return false;
    }
    return dir_is_single_root(dest_dir, out_root);
}

/* ---- git ----------------------------------------------------------- */

static bool valid_git_rev(const char *rev) {
    size_t i;
    if (rev == NULL || rev[0] == '\0') return true;
    if (rev[0] == '-') return false;
    if (strstr(rev, "..") != NULL) return false;
    for (i = 0; rev[i] != '\0'; i++) {
        char c = rev[i];
        if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '/' ||
              c == '-' || c == '+' || c == '@')) {
            return false;
        }
    }
    return true;
}

static bool read_small_file(const char *path, char *out, size_t cap) {
    FILE *f = fopen(path, "rb");
    size_t n;
    if (f == NULL) return false;
    n = fread(out, 1, cap - 1u, f);
    fclose(f);
    out[n] = '\0';
    while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' ||
                     out[n - 1] == ' ')) {
        out[--n] = '\0';
    }
    return n > 0;
}

bool pkg_git_materialize(const char *url, const char *rev, bool offline,
                         const char *cache_root, char **out_dir,
                         char **out_commit, char *err, size_t err_cap) {
    Sha256 sh;
    uint8_t dig[32];
    char urlhex[65];
    char base[1024];
    char mirror[2048];
    char commit[128] = "";
    char outtmp[2048];
    char tmptar[2048];
    char *argv[16];
    int k;
    int rc = 0;
    char cerr[512];
    struct stat sb;
    *out_dir = NULL;
    *out_commit = NULL;
    if (!pkg_url_allowed(url, true)) {
        set_err(err, err_cap, "git URL must use https:// or file://");
        return false;
    }
    if (!valid_git_rev(rev)) {
        set_err(err, err_cap, "invalid git revision");
        return false;
    }
    sha256_init(&sh);
    sha256_update(&sh, url, strlen(url));
    sha256_final(&sh, dig);
    sha256_hex(dig, urlhex);
    if (snprintf(base, sizeof(base), "%s/git/%.16s", cache_root, urlhex) >=
        (int)sizeof(base)) {
        set_err(err, err_cap, "git cache path too long");
        return false;
    }
    if (!mkdir_p(base)) {
        set_err(err, err_cap, "cannot create git cache directory");
        return false;
    }
    snprintf(mirror, sizeof(mirror), "%s/mirror", base);
    if (stat(mirror, &sb) != 0) {
        char mtmp[2300];
        snprintf(mtmp, sizeof(mtmp), "%s.tmp.%ld", mirror, (long)getpid());
        if (offline) {
            set_err(err, err_cap, "git dependency not available offline (no cached mirror)");
            return false;
        }
        k = 0;
        {
            char url_copy[4096];
            if (strlen(url) >= sizeof(url_copy)) {
                set_err(err, err_cap, "git URL too long");
                return false;
            }
            memcpy(url_copy, url, strlen(url) + 1u);
            argv[k++] = (char *)"git";
            argv[k++] = (char *)"clone";
            argv[k++] = (char *)"--mirror";
            argv[k++] = (char *)"--quiet";
            argv[k++] = url_copy;
            argv[k++] = mtmp;
            argv[k] = NULL;
        }
        if (!pkg_run_argv(argv, NULL, NULL, NULL, cerr, sizeof(cerr), &rc) ||
            rc != 0) {
            if (err != NULL && err_cap > 0) {
                snprintf(err, err_cap, "git clone failed: %.200s", cerr);
            }
            return false;
        }
        if (rename(mtmp, mirror) != 0) {
            set_err(err, err_cap, "cannot install git mirror cache");
            return false;
        }
    } else if (!offline) {
        k = 0;
        argv[k++] = (char *)"git";
        argv[k++] = (char *)"-C";
        argv[k++] = mirror;
        argv[k++] = (char *)"fetch";
        argv[k++] = (char *)"--quiet";
        argv[k++] = (char *)"--tags";
        argv[k++] = (char *)"--prune";
        argv[k++] = (char *)"origin";
        argv[k] = NULL;
        if (!pkg_run_argv(argv, NULL, NULL, NULL, cerr, sizeof(cerr), &rc) || rc != 0) {
            if (err != NULL && err_cap > 0) {
                snprintf(err, err_cap, "git fetch failed: %.200s", cerr);
            }
            return false;
        }
    }
    if (rev != NULL && rev[0] != '\0') {
        char spec[160];
        char revout[1300];
        int rc2 = 0;
        snprintf(spec, sizeof(spec), "%s^{commit}", rev);
        revout[0] = '\0';
        /* Capture stdout via temp file. */
        snprintf(revout, sizeof(revout), "%s/rev.tmp.%ld", base, (long)getpid());
        k = 0;
        argv[k++] = (char *)"git";
        argv[k++] = (char *)"-C";
        argv[k++] = mirror;
        argv[k++] = (char *)"rev-parse";
        argv[k++] = (char *)"--verify";
        argv[k++] = (char *)"--quiet";
        argv[k++] = spec;
        argv[k] = NULL;
        {
            char outfile[1600];
            char revtext[128];
            snprintf(outfile, sizeof(outfile), "%s.revout", revout);
            if (!pkg_run_argv(argv, NULL, NULL, outfile, cerr, sizeof(cerr), &rc2) ||
                rc2 != 0) {
                unlink(outfile);
                set_err(err, err_cap, "git revision not found in repository");
                return false;
            }
            if (!read_small_file(outfile, revtext, sizeof(revtext))) {
                unlink(outfile);
                set_err(err, err_cap, "git rev-parse produced no commit");
                return false;
            }
            unlink(outfile);
            if (strlen(revtext) < 40 || strlen(revtext) >= sizeof(commit)) {
                set_err(err, err_cap, "invalid commit hash from git rev-parse");
                return false;
            }
            snprintf(commit, sizeof(commit), "%s", revtext);
        }
        unlink(revout);
    } else {
        char outfile[1500];
        char revtext[128];
        int rc2 = 0;
        snprintf(outfile, sizeof(outfile), "%s/head.tmp.%ld", base, (long)getpid());
        k = 0;
        argv[k++] = (char *)"git";
        argv[k++] = (char *)"-C";
        argv[k++] = mirror;
        argv[k++] = (char *)"rev-parse";
        argv[k++] = (char *)"--verify";
        argv[k++] = (char *)"--quiet";
        argv[k++] = (char *)"HEAD^{commit}";
        argv[k] = NULL;
        if (!pkg_run_argv(argv, NULL, NULL, outfile, cerr, sizeof(cerr), &rc2) ||
            rc2 != 0 || !read_small_file(outfile, revtext, sizeof(revtext))) {
            unlink(outfile);
            set_err(err, err_cap, "cannot resolve git HEAD commit");
            return false;
        }
        unlink(outfile);
        if (strlen(revtext) < 40 || strlen(revtext) >= sizeof(commit)) {
            set_err(err, err_cap, "invalid commit hash from git rev-parse");
            return false;
        }
        snprintf(commit, sizeof(commit), "%s", revtext);
    }
    snprintf(outtmp, sizeof(outtmp), "%s/%.40s", base, commit);
    if (stat(outtmp, &sb) == 0 && S_ISDIR(sb.st_mode)) {
        *out_dir = axdup(outtmp);
        *out_commit = axdup(commit);
        return true;
    }
    if (offline) {
        set_err(err, err_cap, "git commit not available offline (not cached)");
        return false;
    }
    snprintf(tmptar, sizeof(tmptar), "%s/%.40s.tar.tmp.%ld", base, commit,
             (long)getpid());
    {
        char *outfile = axdup(tmptar);
        int rc3 = 0;
        k = 0;
        argv[k++] = (char *)"git";
        argv[k++] = (char *)"-C";
        argv[k++] = mirror;
        argv[k++] = (char *)"archive";
        argv[k++] = (char *)"--format=tar";
        argv[k++] = (char *)commit;
        argv[k] = NULL;
        if (!pkg_run_argv(argv, NULL, NULL, outfile, cerr, sizeof(cerr), &rc3) ||
            rc3 != 0) {
            unlink(tmptar);
            free(outfile);
            if (err != NULL && err_cap > 0) {
                snprintf(err, err_cap, "git archive failed: %.200s", cerr);
            }
            return false;
        }
        free(outfile);
        {
            char exttmp[2300];
            char *root = NULL;
            bool ok;
            snprintf(exttmp, sizeof(exttmp), "%s.extract.%ld", outtmp,
                     (long)getpid());
            (void)rmdir(exttmp);
            ok = pkg_extract_archive(tmptar, exttmp, &root, err, err_cap);
            unlink(tmptar);
            if (!ok) return false;
            if (rename(root, outtmp) != 0) {
                set_err(err, err_cap, "cannot install git checkout cache");
                free(root);
                return false;
            }
            free(root);
        }
    }
    *out_dir = axdup(outtmp);
    *out_commit = axdup(commit);
    return true;
}
