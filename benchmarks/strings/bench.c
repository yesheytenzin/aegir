#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    char buf[900];
    size_t len = 0;
    for (int i = 0; i < 100; i++) {
        memcpy(buf + len, "abcdefgh", 8);
        len += 8;
    }
    int64_t checksum = 0;
    for (int r = 0; r < 100; r++) {
        for (size_t i = 0; i < len; i++) {
            checksum += (unsigned char)buf[i];
        }
    }
    printf("%zu\n%lld\n", len, (long long)checksum);
    return 0;
}
