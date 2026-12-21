#ifndef AEGIR_IR_LAYOUT_H
#define AEGIR_IR_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

#include "ir/bytecode.h"

/* Shared Aegir M2 memory layout (LP64 target: 64-bit pointers and 64-bit
 * integer alignment). Sizes/alignments are normative in spec/memory.md and are
 * emitted as _Static_assert checks by the C backend. */
#define AEGIR_LAYOUT_PTR_SIZE 8u
#define AEGIR_LAYOUT_STR_SIZE 16u
#define AEGIR_LAYOUT_STR_ALIGN 8u
#define AEGIR_LAYOUT_BOOL_SIZE 1u
#define AEGIR_LAYOUT_BOOL_ALIGN 1u
#define AEGIR_LAYOUT_I32_SIZE 4u
#define AEGIR_LAYOUT_I32_ALIGN 4u
#define AEGIR_LAYOUT_F32_SIZE 4u
#define AEGIR_LAYOUT_F32_ALIGN 4u
#define AEGIR_LAYOUT_I64_SIZE 8u
#define AEGIR_LAYOUT_I64_ALIGN 8u
#define AEGIR_LAYOUT_F64_SIZE 8u
#define AEGIR_LAYOUT_F64_ALIGN 8u

typedef struct TypeLayout {
    uint32_t size;
    uint32_t align;
} TypeLayout;

bool layout_type(const BcModule *mod, TypeId id, TypeLayout *out);
bool layout_type_is_recursive(const BcModule *mod, TypeId id);
bool layout_aggregate_body(const BcModule *mod, TypeId id, TypeLayout *out);
bool layout_validate_recursive_aggregates(const BcModule *mod, const char **err);
bool layout_struct_field(const BcModule *mod, TypeId id, uint32_t field,
                         uint32_t *out_offset, TypeLayout *out_type);
bool layout_enum_variant(struct BcModule *mod, TypeId id, uint32_t variant,
                         uint32_t *out_offset, TypeLayout *out_payload);

#endif
