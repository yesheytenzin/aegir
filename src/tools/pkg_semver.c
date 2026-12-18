#include "tools/pkg_semver.h"

#include <ctype.h>
#include <stddef.h>
#include <string.h>

static bool ident_char(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') || c == '-';
}

bool pkg_semver_parse(const char *s, PkgSemVer *out) {
    const char *p = s;
    int *parts[3];
    size_t i;
    if (s == NULL || out == NULL) return false;
    memset(out, 0, sizeof(*out));
    parts[0] = &out->major;
    parts[1] = &out->minor;
    parts[2] = &out->patch;
    for (i = 0; i < 3; i++) {
        size_t digits = 0;
        long v = 0;
        if (*p < '0' || *p > '9') return false;
        if (*p == '0' && p[1] >= '0' && p[1] <= '9') return false;
        while (*p >= '0' && *p <= '9') {
            v = v * 10 + (*p - '0');
            if (v > 2147483647L) return false;
            digits++;
            p++;
        }
        if (digits == 0) return false;
        *parts[i] = (int)v;
        if (i < 2) {
            if (*p != '.') return false;
            p++;
        }
    }
    if (*p == '\0') return true;
    if (*p != '-') return false;
    p++;
    if (*p == '\0' || strlen(p) >= sizeof(out->pre)) return false;
    {
        const char *q = p;
        size_t seg_len = 0;
        while (*q != '\0') {
            if (*q == '.') {
                if (seg_len == 0) return false;
                seg_len = 0;
            } else if (!ident_char(*q)) {
                return false;
            } else {
                seg_len++;
            }
            q++;
        }
        if (seg_len == 0) return false;
    }
    memcpy(out->pre, p, strlen(p) + 1u);
    /* Numeric prerelease segments must not have leading zeros (semver 2.0). */
    {
        const char *q = p;
        while (*q != '\0') {
            const char *dot = strchr(q, '.');
            size_t len = dot != NULL ? (size_t)(dot - q) : strlen(q);
            size_t k;
            bool all_digits = len > 0;
            for (k = 0; k < len; k++) {
                if (!(q[k] >= '0' && q[k] <= '9')) {
                    all_digits = false;
                    break;
                }
            }
            if (all_digits && len > 1 && q[0] == '0') return false;
            if (dot == NULL) break;
            q = dot + 1;
        }
    }
    return true;
}

static bool ident_all_digits(const char *s, size_t n, long *out) {
    size_t i;
    long v = 0;
    if (n == 0) return false;
    for (i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return false;
        if (v > 1000000000L) return false;
        v = v * 10 + (s[i] - '0');
    }
    *out = v;
    return true;
}

static int compare_prerelease(const char *a, const char *b) {
    const char *pa = a;
    const char *pb = b;
    if (a[0] == '\0' && b[0] == '\0') return 0;
    if (a[0] == '\0') return 1;
    if (b[0] == '\0') return -1;
    while (*pa != '\0' && *pb != '\0') {
        const char *ea = pa;
        const char *eb = pb;
        size_t la;
        size_t lb;
        long na = 0;
        long nb = 0;
        bool a_num;
        bool b_num;
        int cmp;
        while (*ea != '\0' && *ea != '.') ea++;
        while (*eb != '\0' && *eb != '.') eb++;
        la = (size_t)(ea - pa);
        lb = (size_t)(eb - pb);
        a_num = ident_all_digits(pa, la, &na);
        b_num = ident_all_digits(pb, lb, &nb);
        if (a_num && b_num) {
            cmp = na < nb ? -1 : (na > nb ? 1 : 0);
        } else if (a_num != b_num) {
            cmp = a_num ? -1 : 1;
        } else {
            size_t m = la < lb ? la : lb;
            cmp = memcmp(pa, pb, m);
            if (cmp == 0) cmp = la < lb ? -1 : (la > lb ? 1 : 0);
        }
        if (cmp != 0) return cmp;
        pa = *ea == '.' ? ea + 1 : ea;
        pb = *eb == '.' ? eb + 1 : eb;
    }
    if (*pa == '\0' && *pb == '\0') return 0;
    return *pa == '\0' ? -1 : 1;
}

int pkg_semver_compare(const PkgSemVer *a, const PkgSemVer *b) {
    int c;
    if (a->major != b->major) return a->major < b->major ? -1 : 1;
    if (a->minor != b->minor) return a->minor < b->minor ? -1 : 1;
    if (a->patch != b->patch) return a->patch < b->patch ? -1 : 1;
    c = compare_prerelease(a->pre, b->pre);
    return c;
}

typedef struct ConstraintPart {
    char op[3];
    char version[96];
} ConstraintPart;

static bool parse_constraint(const char *text, ConstraintPart *out,
                             size_t max_out, size_t *out_count) {
    const char *p = text;
    size_t n = 0;
    if (text == NULL) return false;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '\0') return false;
    for (;;) {
        char op[3] = "";
        char ver[96];
        size_t vl = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (p[0] == '>' || p[0] == '<') {
            op[0] = p[0];
            if (p[1] == '=') {
                op[1] = '=';
                p += 2;
            } else {
                p += 1;
            }
        } else if (p[0] == '=' || p[0] == '^' || p[0] == '~') {
            op[0] = p[0];
            p += 1;
        } else if (p[0] == '*') {
            op[0] = '*';
            p += 1;
        }
        while (*p == ' ' || *p == '\t') p++;
        if (op[0] == '*' && (*p == ',' || *p == '\0')) {
            /* wildcard */
        } else {
            if (*p == '\0') return false;
            while (*p != '\0' && *p != ',' && *p != ' ' && *p != '\t') {
                if (vl + 1 >= sizeof(ver)) return false;
                ver[vl++] = *p++;
            }
            ver[vl] = '\0';
            if (vl == 0) return false;
            {
                PkgSemVer probe;
                if (!pkg_semver_parse(ver, &probe)) return false;
            }
        }
        if (n >= max_out) return false;
        memset(&out[n], 0, sizeof(out[n]));
        memcpy(out[n].op, op[0] != '\0' ? op : "=", 2);
        if (op[0] != '*') memcpy(out[n].version, ver, vl + 1u);
        n++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') break;
        if (*p != ',') return false;
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '\0') return false;
    }
    *out_count = n;
    return n > 0;
}

static bool part_satisfied(const PkgSemVer *v, const ConstraintPart *part,
                           bool *ok) {
    PkgSemVer c;
    int cmp;
    *ok = false;
    if (part->op[0] == '*') {
        *ok = true;
        return true;
    }
    if (!pkg_semver_parse(part->version, &c)) return false;
    cmp = pkg_semver_compare(v, &c);
    if (strcmp(part->op, "=") == 0) *ok = cmp == 0;
    else if (strcmp(part->op, ">=") == 0) *ok = cmp >= 0;
    else if (strcmp(part->op, ">") == 0) *ok = cmp > 0;
    else if (strcmp(part->op, "<=") == 0) *ok = cmp <= 0;
    else if (strcmp(part->op, "<") == 0) *ok = cmp < 0;
    else if (strcmp(part->op, "^") == 0) {
        bool upper_ok = false;
        if (c.major > 0) upper_ok = v->major == c.major;
        else if (c.minor > 0) upper_ok = v->major == 0 && v->minor == c.minor;
        else upper_ok = v->major == 0 && v->minor == 0 && v->patch == c.patch;
        *ok = cmp >= 0 && upper_ok;
    } else if (strcmp(part->op, "~") == 0) {
        *ok = cmp >= 0 && v->major == c.major && v->minor == c.minor;
    } else {
        return false;
    }
    return true;
}

bool pkg_semver_satisfies(const PkgSemVer *version, const char *constraint,
                          bool *syntax_error) {
    ConstraintPart parts[16];
    size_t n = 0;
    size_t i;
    if (syntax_error != NULL) *syntax_error = false;
    if (constraint == NULL) return false;
    if (!parse_constraint(constraint, parts, 16, &n)) {
        if (syntax_error != NULL) *syntax_error = true;
        return false;
    }
    for (i = 0; i < n; i++) {
        bool ok = true;
        if (parts[i].op[0] != '*' && !part_satisfied(version, &parts[i], &ok)) {
            if (syntax_error != NULL) *syntax_error = true;
            return false;
        }
        if (!ok) return false;
    }
    /* Prerelease versions only satisfy constraints that explicitly mention a
     * prerelease at the same major.minor.patch. */
    if (version->pre[0] != '\0') {
        for (i = 0; i < n; i++) {
            PkgSemVer c;
            if (parts[i].op[0] == '*') continue;
            if (!pkg_semver_parse(parts[i].version, &c)) continue;
            if (c.pre[0] != '\0' && c.major == version->major &&
                c.minor == version->minor && c.patch == version->patch) {
                return true;
            }
        }
        return false;
    }
    return true;
}

bool pkg_semver_constraint_valid(const char *constraint) {
    ConstraintPart parts[16];
    size_t n = 0;
    return parse_constraint(constraint, parts, 16, &n);
}
