// ADR 0060 R6 S1: the program's type-document registry. Each unit's mlir-gen puts one pointer per type
// document (to its `[8-byte size][image]` global) into the section `logos_tydocs`; the linker gathers them
// between __start_/__stop_ (which also keeps the section under --gc-sections). Weak: a program, or a JIT
// image, with no type document has no section, and the registry is empty.
#include <stdint.h>

extern const uint8_t* const __start_logos_tydocs[] __attribute__((weak));
extern const uint8_t* const __stop_logos_tydocs[] __attribute__((weak));

uint64_t logos_rtti_count(void) {
    if (!__start_logos_tydocs || !__stop_logos_tydocs) return 0;
    return (uint64_t)(__stop_logos_tydocs - __start_logos_tydocs);
}

// The image of entry `i` (past its size prefix, as a WritStatic's ptr); null out of range.
const uint8_t* logos_rtti_at(uint64_t i) {
    if (i >= logos_rtti_count()) return 0;
    return __start_logos_tydocs[i] + 8;
}
