/* Kernel HOLLE Lite - disjoint physical arenas and bicameral memory
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * Logical 8 MiB layout inside [0x00100000, 0x00900000):
 *
 *   Arena K0      0x00100000 .. 0x0027FFFF   (1.5 MiB)
 *   Arena K1      0x00280000 .. 0x003FFFFF   (1.5 MiB)
 *   Arena K2      0x00400000 .. 0x0057FFFF   (1.5 MiB)
 *   Arena K3      0x00580000 .. 0x006FFFFF   (1.5 MiB)
 *   Camara Ext.   0x00700000 .. 0x008FFFFF   (2.0 MiB, shared)
 *
 * Each private arena starts with an isolated 32 KiB domain stack. The
 * remaining space is demand-paged in 64 KiB Hölle MMU pages. Firmware may
 * report a usable physical end below 0x00900000 (QEMU -m 8M reports
 * 0x007E0000); the logical map is preserved while commits/wipe are clipped
 * to the usable physical end.
 */
#ifndef HOLLE_MEM_BICAMERAL_H
#define HOLLE_MEM_BICAMERAL_H

#include <stdint.h>

#define HOLLE_DOMAIN_COUNT          4u
#define HOLLE_DOMAIN_ARENA_BYTES    0x00180000u /* 1.5 MiB */
#define HOLLE_DOMAIN_STACK_BYTES    0x00008000u /* 32 KiB  */
#define HOLLE_CHAMBER_BASE          0x00700000u
#define HOLLE_CHAMBER_BYTES         0x00200000u /* 2 MiB   */
#define HOLLE_CHAMBER_USER_END      0x00780000u /* first 512 KiB usable on 8 MiB PC */
#define HOLLE_BUS_PHYS              0x00700000u
#define HOLLE_VAULT_PHYS            0x00704000u
#define HOLLE_CHAMBER_CTRL_BYTES    0x00008000u /* bus + vault portal */
#define HOLLE_BUS_REGION_BYTES      0x00004000u

#define HOLLE_DOMAIN_ARENA_BASE(k) \
    (0x00100000u + (uint32_t)(k) * HOLLE_DOMAIN_ARENA_BYTES)
#define HOLLE_DOMAIN_ARENA_END(k) \
    (HOLLE_DOMAIN_ARENA_BASE(k) + HOLLE_DOMAIN_ARENA_BYTES)
#define HOLLE_DOMAIN_STACK_BASE(k) HOLLE_DOMAIN_ARENA_BASE(k)
#define HOLLE_DOMAIN_STACK_TOP(k)  (HOLLE_DOMAIN_STACK_BASE(k) + HOLLE_DOMAIN_STACK_BYTES - 16u)
#define HOLLE_DOMAIN_POOL_BASE(k)  (HOLLE_DOMAIN_STACK_BASE(k) + HOLLE_DOMAIN_STACK_BYTES)

/* Linker-defined kernel section boundaries. */
extern char _text_start[], _text_end[];
extern char _rodata_start[], _rodata_end[];
extern char _data_start[], _kernel_start[], _kernel_end[];

/* Identity-map 0..16 MiB, mark kernel .text/.rodata read-only, enable CR0.WP. */
int  holle_mem_init_and_protect(void);
int  holle_mem_paging_enabled(void);
int  holle_mem_wp_enabled(void);
uint32_t holle_mem_cr0(void);
uint32_t holle_mem_cr3(void);

/* Private arena and external chamber bounds validation. */
int  holle_mem_arena_contains(uint32_t domain, uint32_t addr, uint32_t len);
int  holle_mem_chamber_contains(uint32_t addr, uint32_t len);
int  holle_mem_check_layout(void);
uint32_t holle_mem_stack_canary_check(void);
uint32_t holle_mem_ro_pages_protected(void);
void holle_mem_arm_stacks(void);

/* Switch to a private domain stack, call fn(arg), and restore the old stack. */
uint32_t holle_switch_stack_call(uint32_t new_esp, uint32_t fn, uint32_t arg);

#endif /* HOLLE_MEM_BICAMERAL_H */
