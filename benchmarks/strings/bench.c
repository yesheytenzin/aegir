#include <stdint.h>
#include <stdio.h>
#include <string.h>

int main(void) {
    volatile uint64_t opaque_n = 5000000u;
    uint64_t n = opaque_n;
    char s[9] = "abcdefgh";
    uint64_t checksum = 0;
    for (uint64_t r = 0; r < n; r++) {
        for (size_t i = 0; i < strlen(s); i++) {
            checksum = checksum * 3u + (unsigned char)s[i];
        }
    }
    printf("%zu\n%llu\n", strlen(s), (unsigned long long)checksum);
    return 0;
}
