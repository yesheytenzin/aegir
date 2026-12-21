#ifndef AEGIR_VM_VM_H
#define AEGIR_VM_VM_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"

typedef enum TrapCode {
    VM_TRAP_NONE = 0,
    VM_TRAP_R0000,
    VM_TRAP_R0001_DIV,
    VM_TRAP_R0001_MOD,
    VM_TRAP_R0002,
    VM_TRAP_R0003,
    VM_TRAP_R0004,
    VM_TRAP_R0005,
    VM_TRAP_R0006,
    VM_TRAP_R0007,
    VM_TRAP_R0008,
    VM_TRAP_R0009,
    VM_TRAP_R0010,
    VM_TRAP_R0011,
    VM_TRAP_R0012,
    VM_TRAP_R0013,
    VM_TRAP_R0014,
    VM_TRAP_R0015
} TrapCode;

typedef struct VmResult {
    bool trapped;
    TrapCode trap;
    int32_t exit_value;
} VmResult;

/* Execute a verified module starting at main. Program output is written to
 * stdout. On normal completion returns trapped == false and exit_value set to
 * main's i32 return value (driver masks to low 8 bits). On a trap, flushes
 * stdout, writes the exact one-line runtime error to stderr, and returns
 * trapped == true. */
VmResult vm_run(const BcModule *module);
VmResult vm_run_ex(const BcModule *module, const char *source_path);

/* Exact trap stderr line (without trailing newline). */
const char *vm_trap_line(TrapCode trap);

#endif
