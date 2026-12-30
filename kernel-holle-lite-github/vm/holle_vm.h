/* Kernel HOLLE Lite - compact holle-vm x86 bridge C ABI
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * The portable #![no_std] Hölle VM model is translated here into a
 * freestanding 32-bit x86 bridge: no heap, no libc, no dynamic loader.
 * The bridge executes the .himg images emitted by hipatia-64 directly
 * inside the 8 MiB static bicameral arena and exposes the Q-HAL transport
 * with deterministic classical degradation.
 */
#ifndef HOLLE_VM_H
#define HOLLE_VM_H

#include <stdint.h>
#include "holle_abi.h"
#include "mem_bicameral.h"

#define HOLLE_VM_MAX_CLUSTERS   4u
#define HOLLE_VM_TENSOR_ELEMS   4096u
#define HOLLE_VM_SRAM_BYTES     0x00200000u
#define HOLLE_VM_PAGE_BYTES     0x00010000u
#define HOLLE_VM_PAGE_COUNT     32u
#define HOLLE_VM_POOL_PAGES     40u
#define HOLLE_VM_DOMAIN_PAGES   ((HOLLE_DOMAIN_ARENA_BYTES - HOLLE_DOMAIN_STACK_BYTES) / HOLLE_VM_PAGE_BYTES)

#define HOLLE_QHAL_MODE_CLASSICAL 0u
#define HOLLE_QHAL_MODE_LIQUID    1u

typedef struct {
    uint32_t mode;
    uint32_t qpu_present;
    uint32_t liquid_branches;
    uint32_t classical_fallbacks;
    uint32_t last_branch_taken;
    uint32_t reserved;
    uint64_t last_rdtsc_delta;
    uint64_t total_rdtsc_delta;
} HolleQhalStats;

/* Loader/executor entry points used by the kernel runtime. */
int      holle_vm_init(uint32_t physical_arena_end, uint32_t bios_mask);
int      holle_vm_load_image(uint32_t cluster, const uint8_t *bytes, uint32_t len);
int      holle_vm_run_cluster(uint32_t cluster);
uint32_t holle_vm_epoch(void);
void     holle_vm_set_epoch(uint32_t epoch);
uint32_t holle_vm_pool_pages(void);
uint32_t holle_vm_cluster_cycles(uint32_t cluster);
uint32_t holle_vm_cluster_pages(uint32_t cluster);
uint32_t holle_vm_steps(void);
void     holle_vm_wipe_state(void);

/* Q-HAL NullQpuTransport + L_BRANCH_LIQUID deterministic degradation. */
void     holle_vm_qhal_stats(HolleQhalStats *out);
const char *holle_vm_qhal_transport(void);
int      holle_vm_probe_liquid_branch(uint32_t condition);
int      holle_vm_qhal_self_test(HolleQhalStats *out);

#endif /* HOLLE_VM_H */
