#include "common/float.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool mantissa_nonzero(const char *s, size_t len) {
    size_t i;
    for (i = 0; i < len; i++) {
        char c = s[i];
        if (c == 'e' || c == 'E') {
            break;
        }
        if (c != '0' && c != '.') {
            return true;
        }
    }
    return false;
}

bool aegir_float_literal_parse(const uint8_t *text, size_t len, bool is_f32,
                               uint64_t *bits_out) {
    char *buf;
    char *end = NULL;
    bool nonzero;
    if (text == NULL || bits_out == NULL) {
        return false;
    }
    buf = (char *)malloc(len + 1u);
    if (buf == NULL) {
        return false;
    }
    memcpy(buf, text, len);
    buf[len] = '\0';
    nonzero = mantissa_nonzero(buf, len);
    errno = 0;
    if (is_f32) {
        float v = strtof(buf, &end);
        if (end == NULL || (size_t)(end - buf) != len) {
            free(buf);
            return false;
        }
        if (isnan(v) || isinf(v)) {
            free(buf);
            return false;
        }
        if (v == 0.0f && nonzero) {
            free(buf);
            return false;
        }
        *bits_out = (uint64_t)aegir_f32_to_bits(v);
        free(buf);
        return true;
    } else {
        double v = strtod(buf, &end);
        if (end == NULL || (size_t)(end - buf) != len) {
            free(buf);
            return false;
        }
        if (isnan(v) || isinf(v)) {
            free(buf);
            return false;
        }
        if (v == 0.0 && nonzero) {
            free(buf);
            return false;
        }
        *bits_out = aegir_f64_to_bits(v);
        free(buf);
        return true;
    }
}

uint32_t aegir_f32_to_bits(float v) {
    uint32_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

float aegir_f32_from_bits(uint32_t bits) {
    float v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

uint64_t aegir_f64_to_bits(double v) {
    uint64_t bits;
    memcpy(&bits, &v, sizeof(bits));
    return bits;
}

double aegir_f64_from_bits(uint64_t bits) {
    double v;
    memcpy(&v, &bits, sizeof(v));
    return v;
}
