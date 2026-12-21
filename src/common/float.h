#ifndef AEGIR_COMMON_FLOAT_H
#define AEGIR_COMMON_FLOAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Convert one lexically valid positive decimal float literal (normalized text
 * without underscores) directly to IEEE-754 binary32/binary64 with
 * round-to-nearest-even. Returns false when the rounded result overflows to
 * infinity or a nonzero decimal underflows to zero. *bits_out receives the raw
 * IEEE bit pattern (sign bit clear). */
bool aegir_float_literal_parse(const uint8_t *text, size_t len, bool is_f32,
                               uint64_t *bits_out);

uint32_t aegir_f32_to_bits(float v);
float aegir_f32_from_bits(uint32_t bits);
uint64_t aegir_f64_to_bits(double v);
double aegir_f64_from_bits(uint64_t bits);

#endif
