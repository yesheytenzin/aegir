#include <stdint.h>
#include <stdio.h>

static const int32_t JSON_INPUT[144] = { 123, 34, 105, 100, 34, 58, 49, 50, 51, 52, 53, 44, 34, 110, 97, 109, 101, 34, 58, 34, 97, 101, 103, 105, 114, 34, 44, 34, 116, 97, 103, 115, 34, 58, 91, 34, 115, 121, 115, 116, 101, 109, 115, 34, 44, 34, 99, 111, 109, 112, 105, 108, 101, 114, 34, 44, 34, 114, 117, 110, 116, 105, 109, 101, 34, 93, 44, 34, 110, 101, 115, 116, 101, 100, 34, 58, 123, 34, 111, 107, 34, 58, 116, 114, 117, 101, 44, 34, 102, 97, 105, 108, 34, 58, 102, 97, 108, 115, 101, 44, 34, 110, 111, 110, 101, 34, 58, 110, 117, 108, 108, 44, 34, 118, 97, 108, 117, 101, 115, 34, 58, 91, 49, 44, 50, 50, 44, 51, 51, 51, 44, 52, 52, 52, 52, 44, 53, 53, 53, 53, 53, 93, 125, 125 };

static uint64_t parse_json(const int32_t *input) {
    int64_t n = 144;
    int64_t i = 0;
    uint64_t tokens = 0;
    uint64_t sum = 0;
    int64_t depth = 0;
    while (i < n) {
        int32_t c = input[i];
        if (c == 123 || c == 91) {
            depth += 1;
            tokens += 1;
            i += 1;
        } else if (c == 125 || c == 93) {
            depth -= 1;
            tokens += 1;
            i += 1;
        } else if (c == 34) {
            i += 1;
            while (i < n) {
                if (input[i] == 34) break;
                sum = sum * 31 + (uint64_t)input[i];
                i += 1;
            }
            if (i < n) i += 1;
            tokens += 1;
        } else if (c >= 48 && c <= 57) {
            uint64_t value = 0;
            while (i < n) {
                int32_t d = input[i];
                if (d < 48 || d > 57) break;
                value = value * 10 + (uint64_t)(d - 48);
                i += 1;
            }
            sum = sum * 17 + value;
            tokens += 1;
        } else if (c == 116 || c == 102 || c == 110) {
            while (i < n) {
                int32_t d = input[i];
                if (d < 97 || d > 122) break;
                sum = sum + (uint64_t)d;
                i += 1;
            }
            tokens += 1;
        } else {
            i += 1;
        }
    }
    return tokens * 1000 + sum + (uint64_t)depth * 100000;
}

int main(void) {
    volatile uint64_t opaque_n = 120000;
    uint64_t n = opaque_n;
    uint64_t acc = 0;
    for (uint64_t i = 0; i < n; i++) {
        acc += parse_json(JSON_INPUT);
    }
    printf("%llu\n", (unsigned long long)acc);
    return 0;
}
