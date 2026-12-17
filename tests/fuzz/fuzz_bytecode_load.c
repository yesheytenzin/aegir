#include <stddef.h>
#include <stdint.h>

#include "ir/bytecode.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    BcModule mod;
    const char *err = NULL;
    if (size > 65536u) {
        return 0;
    }
    if (bc_decode(data, size, &mod, &err)) {
        (void)bc_verify(&mod, &err);
        bc_module_destroy(&mod);
    }
    return 0;
}
