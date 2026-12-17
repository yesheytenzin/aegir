#include "common/diag.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "common/io.h"
#include "common/source.h"

const char *diag_code_str(DiagCode code) {
    switch (code) {
    case DIAG_NONE: return "";
    case E0000: return "E0000";
    case E0101: return "E0101";
    case E0102: return "E0102";
    case E0103: return "E0103";
    case E0104: return "E0104";
    case E0105: return "E0105";
    case E0106: return "E0106";
    case E0107: return "E0107";
    case E0201: return "E0201";
    case E0202: return "E0202";
    case E0203: return "E0203";
    case E0204: return "E0204";
    case E0205: return "E0205";
    case E0301: return "E0301";
    case E0302: return "E0302";
    case E0303: return "E0303";
    case E0304: return "E0304";
    case E0305: return "E0305";
    case E0306: return "E0306";
    case E0307: return "E0307";
    case E0308: return "E0308";
    case E0309: return "E0309";
    case E0310: return "E0310";
    case E0311: return "E0311";
    case E0312: return "E0312";
    case E0313: return "E0313";
    case E0314: return "E0314";
    case E0315: return "E0315";
    case E0316: return "E0316";
    case E0317: return "E0317";
    case E0318: return "E0318";
    case E0319: return "E0319";
    case E0320: return "E0320";
    case E0321: return "E0321";
    case E0322: return "E0322";
    case E0323: return "E0323";
    case E0324: return "E0324";
    case E0325: return "E0325";
    case E0326: return "E0326";
    case E0327: return "E0327";
    case E0328: return "E0328";
    case E0329: return "E0329";
    case E0401: return "E0401";
    case E0402: return "E0402";
    case E0403: return "E0403";
    case E0404: return "E0404";
    case E0405: return "E0405";
    case E0406: return "E0406";
    case E0407: return "E0407";
    case E0330: return "E0330";
    case E0331: return "E0331";
    case E0332: return "E0332";
    }
    return "";
}

const char *diag_base_message(DiagCode code) {
    switch (code) {
    case DIAG_NONE: return "";
    case E0000: return "internal compiler error";
    case E0101: return "invalid character";
    case E0102: return "unterminated string literal";
    case E0103: return "unterminated block comment";
    case E0104: return "invalid escape sequence";
    case E0105: return "identifier exceeds 255 bytes";
    case E0106: return "integer literal out of range";
    case E0107: return "string literal exceeds 65535 bytes";
    case E0201: return "unexpected token";
    case E0202: return "expected token";
    case E0203: return "expected expression";
    case E0204: return "declaration not allowed here";
    case E0205: return "limit exceeded";
    case E0301: return "unknown identifier";
    case E0302: return "duplicate declaration";
    case E0303: return "unknown type";
    case E0304: return "type mismatch in initializer";
    case E0305: return "wrong number of arguments";
    case E0306: return "wrong argument type";
    case E0307: return "condition must have type bool";
    case E0308: return "invalid return";
    case E0309: return "break or continue outside loop";
    case E0310: return "assignment to undeclared variable";
    case E0311: return "assignment type mismatch";
    case E0312: return "missing return";
    case E0313: return "duplicate parameter";
    case E0314: return "invalid operand type for operator";
    case E0315: return "invalid main function";
    case E0316: return "function name cannot be used as a variable";
    case E0317: return "integer literal out of range for type";
    case E0318: return "unknown function";
    case E0319: return "void is only valid as a function return type";
    case E0320: return "unknown field";
    case E0321: return "missing field in struct literal";
    case E0322: return "not a struct";
    case E0323: return "invalid enum variant";
    case E0324: return "invalid cast";
    case E0325: return "non-exhaustive match";
    case E0326: return "invalid match";
    case E0327: return "reference type is only allowed as a parameter type";
    case E0328: return "invalid field or payload type";
    case E0329: return "invalid dereference";
    case E0401: return "use of moved value";
    case E0402: return "borrow conflict";
    case E0403: return "assignment to borrowed value";
    case E0404: return "mutation through immutable reference";
    case E0405: return "invalid borrow target";
    case E0406: return "cannot assign to reference";
    case E0407: return "cannot move out of borrowed content";
    case E0330: return "invalid extern declaration";
    case E0331: return "invalid spawn or thread operation";
    case E0332: return "value is not Send";
    }
    return "";
}

void diag_clear(Diag *diag) {
    diag->code = DIAG_NONE;
    diag->offset = 0;
    diag->detail = NULL;
}

bool diag_set(Diag *diag, DiagCode code, size_t offset, const char *detail) {
    if (diag->code != DIAG_NONE) {
        return false;
    }
    diag->code = code;
    diag->offset = offset;
    diag->detail = detail;
    return true;
}

void diag_render(const char *path, const struct SourceFile *src, const Diag *diag) {
    char numbuf[96];
    size_t line = 1;
    size_t col = 1;
    size_t lstart = 0;
    size_t lend = 0;
    size_t path_len;
    int n;
    size_t i;
    char chunk[1024];
    size_t chunk_len = 0;

    if (diag->code == DIAG_NONE) {
        return;
    }
    source_position(src, diag->offset, &line, &col);
    source_line_bounds(src, line, &lstart, &lend);
    path_len = strlen(path);
    (void)io_write_all(2, path, path_len);
    n = snprintf(numbuf, sizeof(numbuf), ":%zu:%zu: error[%s]: ",
                 line, col, diag_code_str(diag->code));
    if (n > 0) {
        size_t out_len = (size_t)n;
        if (out_len >= sizeof(numbuf)) {
            out_len = sizeof(numbuf) - 1;
        }
        (void)io_write_all(2, numbuf, out_len);
    }
    (void)io_write_all(2, diag_base_message(diag->code),
                       strlen(diag_base_message(diag->code)));
    if (diag->detail != NULL && diag->detail[0] != '\0') {
        (void)io_write_all(2, ": ", 2);
        (void)io_write_all(2, diag->detail, strlen(diag->detail));
    }
    (void)io_write_all(2, "\n", 1);

    (void)io_write_all(2, "  ", 2);
    if (lend > lstart) {
        (void)io_write_all(2, src->data + lstart, lend - lstart);
    }
    (void)io_write_all(2, "\n", 1);

    (void)io_write_all(2, "  ", 2);
    {
        size_t prefix = col > 0 ? col - 1 : 0;
        size_t line_len = lend > lstart ? lend - lstart : 0;
        if (prefix > line_len) {
            prefix = line_len;
        }
        for (i = 0; i < prefix; i++) {
            unsigned char b = src->data[lstart + i];
            chunk[chunk_len++] = (b == 0x09) ? (char)0x09 : (char)0x20;
            if (chunk_len == sizeof(chunk)) {
                (void)io_write_all(2, chunk, chunk_len);
                chunk_len = 0;
            }
        }
        if (chunk_len > 0) {
            (void)io_write_all(2, chunk, chunk_len);
        }
    }
    (void)io_write_all(2, "^\n", 2);
}

void internal_error_report(const char *detail) {
    const char *msg = (detail != NULL && detail[0] != '\0') ? detail
                                                             : "internal compiler error";
    (void)io_write_all(2, "lang: internal error[E0000]: ",
                       strlen("lang: internal error[E0000]: "));
    (void)io_write_all(2, msg, strlen(msg));
    (void)io_write_all(2, "\n", 1);
}

void internal_error_fatal(const char *detail) {
    internal_error_report(detail);
    exit(1);
}
