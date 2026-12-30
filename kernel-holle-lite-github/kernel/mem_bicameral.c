/* Kernel HOLLE Lite - bicameral memory protection (x86 paging + CR0.WP)
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#include "mem_bicameral.h"

#define PAGE_SIZE       4096u
#define PTE_PRESENT     0x001u
#define PTE_RW          0x002u
#define PTE_USER        0x004u
#define PTE_PS          0x080u

#define IDENTITY_BYTES  0x01000000u /* 16 MiB identity window */
#define PDE_COUNT       4u

static uint32_t g_page_directory[1024] __attribute__((aligned(4096)));
static uint32_t g_page_tables[PDE_COUNT][1024] __attribute__((aligned(4096)));
static uint32_t g_paging_enabled;
static uint32_t g_wp_enabled;
static uint32_t g_stack_canary[HOLLE_DOMAIN_COUNT];

static inline uint32_t read_cr0(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(v));
    return v;
}

static inline void write_cr0(uint32_t v)
{
    __asm__ volatile ("mov %0, %%cr0" : : "r"(v) : "memory");
}

static inline uint32_t read_cr3(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr3, %0" : "=r"(v));
    return v;
}

static inline void write_cr3(uint32_t v)
{
    __asm__ volatile ("mov %0, %%cr3" : : "r"(v) : "memory");
}

uint32_t holle_mem_cr0(void) { return read_cr0(); }
uint32_t holle_mem_cr3(void) { return read_cr3(); }
int holle_mem_paging_enabled(void) { return (int)g_paging_enabled; }
int holle_mem_wp_enabled(void) { return (int)g_wp_enabled; }

static void zero_words(uint32_t *dst, uint32_t words)
{
    uint32_t i;
    for (i = 0; i < words; i++) { dst[i] = 0; }
}

int holle_mem_check_layout(void)
{
    uint32_t k;
    for (k = 0; k < HOLLE_DOMAIN_COUNT; k++) {
        uint32_t base = HOLLE_DOMAIN_ARENA_BASE(k);
        uint32_t end = HOLLE_DOMAIN_ARENA_END(k);
        if (end <= base) { return -1; }
        if (HOLLE_DOMAIN_STACK_TOP(k) >= end) { return -1; }
        if (k > 0u && HOLLE_DOMAIN_ARENA_BASE(k - 1u) >= base) { return -1; }
    }
    if (HOLLE_DOMAIN_ARENA_END(HOLLE_DOMAIN_COUNT - 1u) != HOLLE_CHAMBER_BASE) {
        return -1;
    }
    if (HOLLE_CHAMBER_BASE + HOLLE_CHAMBER_BYTES != 0x00900000u) {
        return -1;
    }
    if (HOLLE_VAULT_PHYS < HOLLE_BUS_PHYS + HOLLE_BUS_REGION_BYTES) {
        return -1;
    }
    if (HOLLE_VAULT_PHYS + 2u * PAGE_SIZE + 64u > HOLLE_CHAMBER_USER_END) {
        return -1;
    }
    return 0;
}

int holle_mem_arena_contains(uint32_t domain, uint32_t addr, uint32_t len)
{
    uint32_t base, end;
    if (domain >= HOLLE_DOMAIN_COUNT) { return 0; }
    if (len > HOLLE_DOMAIN_ARENA_BYTES) { return 0; }
    base = HOLLE_DOMAIN_POOL_BASE(domain);
    end = HOLLE_DOMAIN_ARENA_END(domain);
    if (addr < base) { return 0; }
    if (addr > end || len > end - addr) { return 0; }
    return 1;
}

int holle_mem_chamber_contains(uint32_t addr, uint32_t len)
{
    if (addr < HOLLE_CHAMBER_BASE) { return 0; }
    if (len > HOLLE_CHAMBER_BYTES) { return 0; }
    if (addr > HOLLE_CHAMBER_BASE + HOLLE_CHAMBER_BYTES) { return 0; }
    return len <= (HOLLE_CHAMBER_BASE + HOLLE_CHAMBER_BYTES) - addr;
}

static void mark_ro_ptes(uint32_t start, uint32_t end)
{
    uint32_t addr;
    if (end <= start) { return; }
    start &= ~(PAGE_SIZE - 1u);
    for (addr = start; addr < end; addr += PAGE_SIZE) {
        uint32_t pde = addr >> 22;
        uint32_t pte = (addr >> 12) & 0x3FFu;
        if (pde < PDE_COUNT) {
            g_page_tables[pde][pte] &= ~PTE_RW;
        }
    }
}

int holle_mem_init_and_protect(void)
{
    uint32_t pd, pt, i;
    uint32_t k_start = (uint32_t)(uintptr_t)_text_start;
    uint32_t k_end = (uint32_t)(uintptr_t)_text_end;
    uint32_t r_start = (uint32_t)(uintptr_t)_rodata_start;
    uint32_t r_end = (uint32_t)(uintptr_t)_rodata_end;
    uint32_t cr0;

    if (holle_mem_check_layout() != 0) { return -1; }

    zero_words(g_page_directory, 1024u);
    for (pt = 0; pt < PDE_COUNT; pt++) {
        zero_words(g_page_tables[pt], 1024u);
    }

    for (pd = 0; pd < PDE_COUNT; pd++) {
        uint32_t pde_addr = (uint32_t)(uintptr_t)&g_page_tables[pd][0];
        g_page_directory[pd] = (pde_addr & ~0xFFFu) | PTE_PRESENT | PTE_RW;
        for (i = 0; i < 1024u; i++) {
            uint32_t pa = (pd << 22) | (i << 12);
            if (pa < IDENTITY_BYTES) {
                g_page_tables[pd][i] = pa | PTE_PRESENT | PTE_RW;
            }
        }
    }

    /* Kernel .text and .rodata are supervisor read-only (no PTE_RW). */
    mark_ro_ptes(k_start, k_end);
    mark_ro_ptes(r_start, r_end);

    /* Clear PTE_PS in all PDEs and PTE_USER everywhere (ring-0 only). */
    (void)PTE_USER;
    (void)PTE_PS;

    write_cr3((uint32_t)(uintptr_t)&g_page_directory[0]);
    cr0 = read_cr0();
    cr0 |= 0x80000000u; /* CR0.PG */
    cr0 |= 0x00010000u; /* CR0.WP: supervisor writes obey read-only pages */
    write_cr0(cr0);
    cr0 = read_cr0();
    g_paging_enabled = ((cr0 >> 31) & 1u);
    g_wp_enabled = ((cr0 >> 16) & 1u);
    return (g_paging_enabled && g_wp_enabled) ? 0 : -1;
}

uint32_t holle_mem_ro_pages_protected(void)
{
    uint32_t ranges[2][2];
    uint32_t r, addr, ok = 1u;
    ranges[0][0] = (uint32_t)(uintptr_t)_text_start;
    ranges[0][1] = (uint32_t)(uintptr_t)_text_end;
    ranges[1][0] = (uint32_t)(uintptr_t)_rodata_start;
    ranges[1][1] = (uint32_t)(uintptr_t)_rodata_end;
    for (r = 0; r < 2u; r++) {
        uint32_t start = ranges[r][0] & ~(PAGE_SIZE - 1u);
        for (addr = start; addr < ranges[r][1]; addr += PAGE_SIZE) {
            uint32_t pde = addr >> 22;
            uint32_t pte = (addr >> 12) & 0x3FFu;
            if (pde >= PDE_COUNT) { ok = 0u; continue; }
            if ((g_page_tables[pde][pte] & PTE_PRESENT) == 0u) { ok = 0u; }
            if ((g_page_tables[pde][pte] & PTE_RW) != 0u) { ok = 0u; }
        }
    }
    return ok;
}

static void stack_canary_arm(void)
{
    uint32_t k;
    for (k = 0; k < HOLLE_DOMAIN_COUNT; k++) {
        uint32_t *slot = (uint32_t *)(HOLLE_DOMAIN_STACK_BASE(k) + 4u);
        g_stack_canary[k] = 0xA5C3F00Du ^ (k * 0x10203040u);
        *slot = g_stack_canary[k];
    }
}

uint32_t holle_mem_stack_canary_check(void)
{
    uint32_t k, ok = 1u;
    for (k = 0; k < HOLLE_DOMAIN_COUNT; k++) {
        const uint32_t *slot = (const uint32_t *)(HOLLE_DOMAIN_STACK_BASE(k) + 4u);
        if (*slot != g_stack_canary[k]) { ok = 0u; }
    }
    return ok;
}

/* Called once from kernel entry after BSS clear; arms stack guards. */
void holle_mem_arm_stacks(void)
{
    stack_canary_arm();
}
