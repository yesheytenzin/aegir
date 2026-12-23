/* Test support: ucontext for musl on AArch64, which declares these functions
 * without implementing them. Switches the callee-saved registers and the
 * stack; signal masks are not preserved. */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdlib.h>
#include <ucontext.h>

/* Slots in the saved area: x19-x30 at 0-11, sp at 12, d8-d15 at 13-20. */
enum { SLOT_X19 = 0, SLOT_X20 = 1, SLOT_X29 = 10, SLOT_X30 = 11, SLOT_SP = 12 };

int aegir_test_swap(unsigned long *from, const unsigned long *to);
void aegir_test_boot(void);
void aegir_test_boot_done(ucontext_t *link);

__asm__(
    ".text\n"
    ".type aegir_test_swap, %function\n"
    ".globl aegir_test_swap\n"
    "aegir_test_swap:\n"
    "  stp x19, x20, [x0]\n"
    "  stp x21, x22, [x0, #16]\n"
    "  stp x23, x24, [x0, #32]\n"
    "  stp x25, x26, [x0, #48]\n"
    "  stp x27, x28, [x0, #64]\n"
    "  stp x29, x30, [x0, #80]\n"
    "  mov x9, sp\n"
    "  str x9, [x0, #96]\n"
    "  stp d8, d9, [x0, #104]\n"
    "  stp d10, d11, [x0, #120]\n"
    "  stp d12, d13, [x0, #136]\n"
    "  stp d14, d15, [x0, #152]\n"
    "  ldp x19, x20, [x1]\n"
    "  ldp x21, x22, [x1, #16]\n"
    "  ldp x23, x24, [x1, #32]\n"
    "  ldp x25, x26, [x1, #48]\n"
    "  ldp x27, x28, [x1, #64]\n"
    "  ldp x29, x30, [x1, #80]\n"
    "  ldr x9, [x1, #96]\n"
    "  mov sp, x9\n"
    "  ldp d8, d9, [x1, #104]\n"
    "  ldp d10, d11, [x1, #120]\n"
    "  ldp d12, d13, [x1, #136]\n"
    "  ldp d14, d15, [x1, #152]\n"
    "  mov w0, #0\n"
    "  ret\n"
    ".type aegir_test_boot, %function\n"
    ".globl aegir_test_boot\n"
    "aegir_test_boot:\n"
    "  blr x19\n"
    "  mov x0, x20\n"
    "  b aegir_test_boot_done\n");

static unsigned long *slots(ucontext_t *u) {
    return (unsigned long *)(void *)&u->uc_mcontext;
}

static const unsigned long *const_slots(const ucontext_t *u) {
    return (const unsigned long *)(const void *)&u->uc_mcontext;
}

int getcontext(ucontext_t *u) {
    (void)u;
    return 0;
}

int swapcontext(ucontext_t *restrict from, const ucontext_t *restrict to) {
    return aegir_test_swap(slots(from), const_slots(to));
}

int setcontext(const ucontext_t *to) {
    static _Thread_local ucontext_t discard;
    return aegir_test_swap(slots(&discard), const_slots(to));
}

void aegir_test_boot_done(ucontext_t *link) {
    if (link != NULL) {
        (void)setcontext(link);
    }
    exit(0);
}

void makecontext(ucontext_t *u, void (*fn)(void), int argc, ...) {
    unsigned long *s = slots(u);
    if (argc != 0) {
        abort();
    }
    s[SLOT_X19] = (unsigned long)fn;
    s[SLOT_X20] = (unsigned long)u->uc_link;
    s[SLOT_X29] = 0;
    s[SLOT_X30] = (unsigned long)aegir_test_boot;
    s[SLOT_SP] = ((unsigned long)u->uc_stack.ss_sp + u->uc_stack.ss_size) &
                 ~15ul;
}
