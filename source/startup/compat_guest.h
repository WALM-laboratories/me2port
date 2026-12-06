#pragma once
#include "hle.h"

/* Preserve the donor's global HLE serialization for synchronous disk I/O,
 * but don't keep it across blocking pipe I/O. */
void me2_hle_lock(void);
void me2_hle_unlock(void);

/* Guest allocation/permission validation for these adapters; not a sandbox
 * for generated code. Copy helpers hold the VM lock through the transfer. */
int me2_guest_access(uint32_t p, size_t bytes, int write);
int me2_guest_read(void *dst, uint32_t src, size_t bytes);
int me2_guest_write(uint32_t dst, const void *src, size_t bytes);
int me2_guest_write_pair(uint32_t a, uint32_t av, uint32_t b, uint32_t bv);
int me2_guest_string(char *dst, uint32_t src, size_t capacity);
uint32_t me2_heap_end(void);
uint32_t me2_main_control_page(uint32_t address);
uint32_t me2_file_type(uint32_t h);
int me2_guest_callback(uint32_t target);
uint32_t me2_vmem_alloc(uint32_t addr, uint32_t size, uint32_t type, uint32_t protect);
uint32_t me2_reserve_module_range(uint32_t *size);
int me2_register_hle_image(Module *);
int me2_register_system_modules(void);
void me2_loader_unwind(void);
uint32_t me2_process_affinity(void);

static inline int me2_spans_overlap(uint32_t a, uint64_t an, uint32_t b, uint64_t bn) {
    return an && bn && (uint64_t)a+an>b && (uint64_t)b+bn>a;
}

/* Arithmetic guard for the donor's flat, mapped 32-bit guest arena. This
 * checks neither commitment nor protection; APIs that need them use vmem. */
static inline int me2_guest_span(uint32_t p, uint64_t bytes) {
    return p && bytes <= (UINT64_C(1) << 32) - p;
}
static inline int me2_optional_span(uint32_t p, uint64_t bytes) {
    return !p || me2_guest_span(p, bytes);
}
static inline void me2_win_fail(CPU *c, uint32_t error) {
    hle_set_last_error(c, error);
    RET(0);
}
