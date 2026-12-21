#include <stddef.h>
#include <stdint.h>

#include "ir/bytecode.h"
#include "ir/cfg.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    BcModule mod;
    const char *err = NULL;
    if (size > 65536u) {
        return 0;
    }
    if (bc_decode(data, size, &mod, &err)) {
        if (bc_verify(&mod, &err)) {
            uint32_t fi;
            for (fi = 0; fi < mod.nfuncs; fi++) {
                const BcFunction *fn = &mod.funcs[fi];
                IrCfg cfg;
                IrSsa ssa;
                if ((fn->flags & BC_FUNC_EXTERN) != 0) {
                    continue;
                }
                if (ir_cfg_build(&mod, fn, &cfg, &ssa, &err)) {
                    (void)ir_cfg_verify(&mod, fn, &cfg, &ssa, &err);
                    ir_cfg_destroy(&cfg);
                    ir_ssa_destroy(&ssa);
                }
            }
        }
        bc_module_destroy(&mod);
    }
    return 0;
}
