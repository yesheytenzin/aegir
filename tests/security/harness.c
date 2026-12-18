/* Security harness: decode/verify untrusted bytecode bytes and report whether
 * they were rejected; must never crash or leak under sanitizers. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "ir/bytecode.h"

int main(int argc, char **argv) {
    FILE *f;
    long len;
    uint8_t *data;
    size_t got;
    BcModule mod;
    const char *err = NULL;
    bool decoded;
    bool verified = false;
    if (argc != 2) {
        fprintf(stderr, "usage: security_harness <bytecode-file>\n");
        return 2;
    }
    f = fopen(argv[1], "rb");
    if (f == NULL) {
        return 2;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 2;
    }
    len = ftell(f);
    if (len < 0 || len > 8L * 1024L * 1024L) {
        fclose(f);
        return 0;
    }
    if (fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return 2;
    }
    data = len > 0 ? (uint8_t *)malloc((size_t)len) : NULL;
    if (len > 0 && data == NULL) {
        fclose(f);
        return 2;
    }
    got = len > 0 ? fread(data, 1, (size_t)len, f) : 0;
    fclose(f);
    if (got != (size_t)len) {
        free(data);
        return 2;
    }
    bc_module_init(&mod);
    decoded = bc_decode(data, (size_t)len, &mod, &err);
    if (decoded) {
        verified = bc_verify(&mod, &err);
    }
    if (decoded || verified) {
        printf("%s\n", verified ? "accepted" : "rejected");
    } else {
        printf("rejected\n");
    }
    bc_module_destroy(&mod);
    free(data);
    return 0;
}
