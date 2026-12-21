#ifndef AEGIR_COMMON_FORMAT_H
#define AEGIR_COMMON_FORMAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* Deterministic interpolation format specifiers (spec §01.12, §04.22).
 * A packed spec is carried in the BC_STR_FROM imm operand; bits 34..63 are
 * reserved and must be zero. The packed value 0 denotes the canonical
 * default format (no explicit specifier). */

#define FMT_SPEC_MAX_WIDTH 65535u
#define FMT_SPEC_MAX_PRECISION 64u

typedef enum FmtAlign {
    FMT_ALIGN_DEFAULT = 0,
    FMT_ALIGN_LEFT = 1,
    FMT_ALIGN_RIGHT = 2,
    FMT_ALIGN_CENTER = 3
} FmtAlign;

typedef enum FmtSign {
    FMT_SIGN_DEFAULT = 0,
    FMT_SIGN_PLUS = 1,
    FMT_SIGN_MINUS = 2
} FmtSign;

typedef enum FmtType {
    FMT_TYPE_NONE = 0,
    FMT_TYPE_STR = 1,
    FMT_TYPE_DEC = 2,
    FMT_TYPE_HEX = 3,
    FMT_TYPE_HEX_UP = 4,
    FMT_TYPE_OCT = 5,
    FMT_TYPE_BIN = 6,
    FMT_TYPE_FIXED = 7,
    FMT_TYPE_SCI = 8,
    FMT_TYPE_SCI_UP = 9,
    FMT_TYPE_GEN = 10,
    FMT_TYPE_GEN_UP = 11
} FmtType;

typedef enum FmtValueKind {
    FMT_VAL_STR = 0,
    FMT_VAL_BOOL = 1,
    FMT_VAL_SIGNED = 2,
    FMT_VAL_UNSIGNED = 3,
    FMT_VAL_FLOAT = 4
} FmtValueKind;

typedef struct FormatSpec {
    bool present;
    FmtAlign align;
    FmtSign sign;
    bool zero;
    uint16_t width;
    bool has_precision;
    uint8_t precision;
    FmtType type;
    /* Absolute source byte offsets of present specifier components. */
    size_t align_offset;
    size_t sign_offset;
    size_t zero_offset;
    size_t width_offset;
    size_t dot_offset;
    size_t precision_offset;
    size_t type_offset;
} FormatSpec;

static inline uint64_t fmt_spec_pack(const FormatSpec *spec) {
    uint64_t bits = 0;
    bits |= (uint64_t)spec->align & UINT64_C(3);
    bits |= ((uint64_t)spec->sign & UINT64_C(3)) << 2;
    if (spec->zero) {
        bits |= UINT64_C(1) << 4;
    }
    if (spec->has_precision) {
        bits |= UINT64_C(1) << 5;
    }
    bits |= (uint64_t)spec->width << 6;
    bits |= (uint64_t)spec->precision << 22;
    bits |= ((uint64_t)spec->type & UINT64_C(15)) << 30;
    return bits;
}

static inline FormatSpec fmt_spec_unpack(uint64_t bits) {
    FormatSpec spec;
    memset(&spec, 0, sizeof(spec));
    if (bits == 0) {
        return spec;
    }
    spec.present = true;
    spec.align = (FmtAlign)(bits & UINT64_C(3));
    spec.sign = (FmtSign)((bits >> 2) & UINT64_C(3));
    spec.zero = ((bits >> 4) & UINT64_C(1)) != 0;
    spec.has_precision = ((bits >> 5) & UINT64_C(1)) != 0;
    spec.width = (uint16_t)((bits >> 6) & UINT64_C(0xFFFF));
    spec.precision = (uint8_t)((bits >> 22) & UINT64_C(0xFF));
    spec.type = (FmtType)((bits >> 30) & UINT64_C(15));
    return spec;
}

static inline bool fmt_spec_valid_bits(uint64_t bits) {
    FormatSpec spec;
    if ((bits >> 34) != 0) {
        return false;
    }
    spec = fmt_spec_unpack(bits);
    if (!spec.present) {
        return bits == 0;
    }
    if ((unsigned)spec.align > (unsigned)FMT_ALIGN_CENTER ||
        (unsigned)spec.sign > (unsigned)FMT_SIGN_MINUS ||
        (unsigned)spec.type > (unsigned)FMT_TYPE_GEN_UP) {
        return false;
    }
    if (spec.zero &&
        (spec.width == 0 || spec.align != FMT_ALIGN_DEFAULT)) {
        return false;
    }
    if (spec.has_precision) {
        if ((unsigned)spec.precision > FMT_SPEC_MAX_PRECISION) {
            return false;
        }
    } else if (spec.precision != 0) {
        return false;
    }
    return true;
}

static inline bool fmt_spec_validate_kind(const FormatSpec *spec,
                                          FmtValueKind kind,
                                          size_t *bad_offset,
                                          const char **detail) {
    if (!spec->present) {
        return true;
    }
    switch (kind) {
    case FMT_VAL_STR:
    case FMT_VAL_BOOL:
        if (spec->sign != FMT_SIGN_DEFAULT) {
            if (bad_offset != NULL) *bad_offset = spec->sign_offset;
            if (detail != NULL) *detail = "sign format requires a numeric value";
            return false;
        }
        if (spec->zero) {
            if (bad_offset != NULL) *bad_offset = spec->zero_offset;
            if (detail != NULL) *detail = "zero padding requires a numeric value";
            return false;
        }
        if (spec->has_precision) {
            if (bad_offset != NULL) *bad_offset = spec->dot_offset;
            if (detail != NULL) *detail = "precision requires a float value";
            return false;
        }
        if (spec->type != FMT_TYPE_NONE && spec->type != FMT_TYPE_STR) {
            if (bad_offset != NULL) *bad_offset = spec->type_offset;
            if (detail != NULL) *detail = "format type requires a numeric value";
            return false;
        }
        return true;
    case FMT_VAL_SIGNED:
    case FMT_VAL_UNSIGNED:
        if (spec->has_precision) {
            if (bad_offset != NULL) *bad_offset = spec->dot_offset;
            if (detail != NULL) *detail = "precision requires a float value";
            return false;
        }
        if (spec->type != FMT_TYPE_NONE && spec->type != FMT_TYPE_DEC &&
            spec->type != FMT_TYPE_HEX && spec->type != FMT_TYPE_HEX_UP &&
            spec->type != FMT_TYPE_OCT && spec->type != FMT_TYPE_BIN) {
            if (bad_offset != NULL) *bad_offset = spec->type_offset;
            if (detail != NULL) *detail = "format type requires an integer value";
            return false;
        }
        return true;
    case FMT_VAL_FLOAT:
        if (spec->type != FMT_TYPE_NONE && spec->type != FMT_TYPE_FIXED &&
            spec->type != FMT_TYPE_SCI && spec->type != FMT_TYPE_SCI_UP &&
            spec->type != FMT_TYPE_GEN && spec->type != FMT_TYPE_GEN_UP) {
            if (bad_offset != NULL) *bad_offset = spec->type_offset;
            if (detail != NULL) *detail = "format type requires a float value";
            return false;
        }
        return true;
    default:
        return false;
    }
}

#endif
