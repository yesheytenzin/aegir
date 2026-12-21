#include <stddef.h>
#include <stdint.h>

#include "float_ffi_tour.h"

_Static_assert(sizeof(FloatPair) == 16, "FloatPair layout");
_Static_assert(offsetof(FloatPair, x) == 0, "FloatPair.x offset");
_Static_assert(offsetof(FloatPair, y) == 8, "FloatPair.y offset");

double ffi_scale(float x, double y) {
    return (double)x * y;
}

float ffi_addf(float a, float b) {
    return a + b;
}

FloatPair ffi_pair(float x, double y) {
    FloatPair out;
    out.x = x;
    out.y = y;
    return out;
}

double c_call_float_export(float x, double y) {
    return ffi_export_mix(x, y);
}
