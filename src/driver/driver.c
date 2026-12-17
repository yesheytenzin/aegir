#include "driver/driver.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "ast/ast.h"
#include "common/arena.h"
#include "common/diag.h"
#include "common/io.h"
#include "common/source.h"
#include "common/util.h"
#include "ir/bytecode.h"
#include "ir/lower.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "sema/sema.h"
#include "vm/vm.h"

#define MAX_SOURCE_SIZE 16777216u
#define MAX_SOURCE_READ (MAX_SOURCE_SIZE + 1u)

static const char *const VERSION_LINE = "aegir 0.1.0-m0\n";
static const char *const USAGE_LINE =
    "usage: lang run <file.agr> [-- args...] | lang check <file.agr> | "
    "lang version | lang --help\n";
static const char *const HELP_TEXT =
    "lang - Aegir compiler and VM (M0)\n"
    "\n"
    "usage:\n"
    "  lang run <file.agr> [-- args...]\n"
    "  lang check <file.agr>\n"
    "  lang version\n"
    "  lang --help\n"
    "\n"
    "commands:\n"
    "  run      compile and execute a single .agr file in the bytecode VM\n"
    "  check    parse and typecheck a single .agr file without executing it\n"
    "  version  print the compiler version\n"
    "  --help   print this help text\n";

static void err_str(const char *s) {
    (void)io_write_all(2, s, strlen(s));
}

static int usage_error(const char *message) {
    err_str("lang: error: ");
    err_str(message);
    err_str("\n");
    err_str(USAGE_LINE);
    return 2;
}

static int usage_error_quoted(const char *prefix, const char *tok,
                              const char *suffix) {
    err_str("lang: error: ");
    err_str(prefix);
    err_str(tok);
    err_str(suffix);
    err_str("\n");
    err_str(USAGE_LINE);
    return 2;
}

static int usage_error_read(const char *path, int err_no) {
    const char *reason = strerror(err_no);
    err_str("lang: error: cannot read '");
    err_str(path);
    err_str("': ");
    err_str(reason != NULL ? reason : "unknown error");
    err_str("\n");
    err_str(USAGE_LINE);
    return 2;
}

static bool has_agr_extension(const char *path) {
    size_t n = strlen(path);
    return n >= 4 && memcmp(path + n - 4, ".agr", 4) == 0;
}

/* Returns false on read/open failure with *err_no set. On success the caller
 * owns *out_data (allocated with malloc/xrealloc). */
static bool read_source_file(const char *path, uint8_t **out_data,
                             size_t *out_len, bool *out_too_large,
                             int *err_no) {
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
        internal_error_fatal("out of memory reading source");
    }
    for (;;) {
        ssize_t n;
        if (len == cap) {
            size_t new_cap;
            uint8_t *tmp;
            if (cap >= MAX_SOURCE_READ) {
                too_large = true;
                break;
            }
            new_cap = cap * 2u;
            if (new_cap > MAX_SOURCE_READ) {
                new_cap = MAX_SOURCE_READ;
            }
            tmp = (uint8_t *)realloc(buf, new_cap);
            if (tmp == NULL) {
                free(buf);
                (void)close(fd);
                internal_error_fatal("out of memory reading source");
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
        if (len > MAX_SOURCE_SIZE) {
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

static void report_too_large(const char *path, uint8_t *buf, size_t len) {
    size_t content_start = 0;
    size_t line_end;
    SourceFile src;
    Diag diag;
    size_t *line_starts;

    if (len >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF) {
        content_start = 3;
    }
    line_end = content_start;
    while (line_end < len && buf[line_end] != (uint8_t)'\n') {
        line_end++;
    }
    memset(&src, 0, sizeof(src));
    src.data = buf;
    src.len = line_end;
    src.content_start = content_start;
    line_starts = (size_t *)xmalloc_or_fatal(sizeof(size_t));
    line_starts[0] = content_start;
    src.line_starts = line_starts;
    src.line_count = 1;
    src.line_cap = 1;
    diag_clear(&diag);
    (void)diag_set(&diag, E0205, content_start,
                   "source file exceeds 16777216 bytes");
    diag_render(path, &src, &diag);
    source_destroy(&src);
}

static int compile_file(const char *path, bool execute) {
    uint8_t *data = NULL;
    size_t len = 0;
    bool too_large = false;
    int err_no = 0;
    SourceFile src;
    Arena arena;
    Diag diag;
    TokenList tokens;
    Program *prog = NULL;
    int result = 1;

    if (!has_agr_extension(path)) {
        return usage_error("input file must have .agr extension");
    }
    if (!read_source_file(path, &data, &len, &too_large, &err_no)) {
        return usage_error_read(path, err_no);
    }
    if (too_large) {
        report_too_large(path, data, len);
        return 1;
    }

    source_init_take(&src, data, len);
    arena_init(&arena);
    diag_clear(&diag);
    memset(&tokens, 0, sizeof(tokens));

    if (!lex_source(&src, &arena, &tokens, &diag)) {
        diag_render(path, &src, &diag);
        goto done;
    }
    if (!parse_source(&src, &tokens, &arena, &diag, &prog)) {
        diag_render(path, &src, &diag);
        goto done;
    }
    if (!sema_check(prog, &src, &arena, &diag)) {
        diag_render(path, &src, &diag);
        goto done;
    }
    if (!execute) {
        result = 0;
        goto done;
    }
    {
        BcModule *m1 = NULL;
        BcModule m2;
        BcBuffer bytes;
        const char *err = NULL;
        memset(&bytes, 0, sizeof(bytes));
        bc_module_init(&m2);

        if (!ir_lower_program(prog, &m1, &err)) {
            internal_error_report(err != NULL ? err : "lowering failed");
            goto run_done;
        }
        if (!bc_encode(m1, &bytes, &err)) {
            internal_error_report(err != NULL ? err : "encoding failed");
            goto run_done;
        }
        if (!bc_decode(bytes.data, bytes.len, &m2, &err)) {
            internal_error_report(err != NULL ? err : "decoding failed");
            goto run_done;
        }
        if (!bc_verify(&m2, &err)) {
            internal_error_report(err != NULL ? err : "verification failed");
            goto run_done;
        }
        {
            VmResult vr = vm_run(&m2);
            if (vr.trapped) {
                result = 101;
            } else {
                result = (int)((uint32_t)vr.exit_value & 0xFFu);
            }
        }
    run_done:
        if (m1 != NULL) {
            bc_module_destroy(m1);
            free(m1);
        }
        bc_buffer_free(&bytes);
        bc_module_destroy(&m2);
    }

done:
    token_list_free(&tokens);
    arena_destroy(&arena);
    source_destroy(&src);
    return result;
}

int driver_main(int argc, char **argv) {
    const char *cmd;

    if (argc < 2) {
        return usage_error("missing command");
    }
    cmd = argv[1];

    if (strcmp(cmd, "version") == 0) {
        if (argc > 2) {
            const char *tok = argv[2];
            if (tok[0] == '-') {
                return usage_error_quoted("unknown option '", tok, "'");
            }
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
        if (!io_write_all(1, VERSION_LINE, strlen(VERSION_LINE))) {
            return 1;
        }
        return 0;
    }
    if (strcmp(cmd, "--help") == 0) {
        if (argc > 2) {
            const char *tok = argv[2];
            if (tok[0] == '-') {
                return usage_error_quoted("unknown option '", tok, "'");
            }
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
        if (!io_write_all(1, HELP_TEXT, strlen(HELP_TEXT))) {
            return 1;
        }
        return 0;
    }
    if (strcmp(cmd, "run") == 0) {
        const char *path;
        if (argc < 3) {
            return usage_error("missing input file");
        }
        path = argv[2];
        if (path[0] == '-') {
            return usage_error_quoted("unknown option '", path, "'");
        }
        if (argc > 3) {
            if (strcmp(argv[3], "--") == 0) {
                /* Remaining arguments are accepted and ignored in M0. */
            } else {
                return usage_error_quoted("unexpected argument '", argv[3],
                                          "'");
            }
        }
        return compile_file(path, true);
    }
    if (strcmp(cmd, "check") == 0) {
        const char *path;
        if (argc < 3) {
            return usage_error("missing input file");
        }
        path = argv[2];
        if (path[0] == '-') {
            return usage_error_quoted("unknown option '", path, "'");
        }
        if (argc > 3) {
            const char *tok = argv[3];
            if (tok[0] == '-') {
                return usage_error_quoted("unknown option '", tok, "'");
            }
            return usage_error_quoted("unexpected argument '", tok, "'");
        }
        return compile_file(path, false);
    }
    return usage_error_quoted("unknown command '", cmd, "'");
}
