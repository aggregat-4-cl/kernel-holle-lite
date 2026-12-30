/* Kernel HOLLE Lite - engineering console commands
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * Commands: hwinfo, bus, engram_test, hisa_run, failover_test, fault_inject,
 * wipe. The same line parser serves the engineering console prompt
 * (holle>) and the automatic boot validation of every command.
 */
#include "shell_diag.h"
#include "console.h"
#include "holle_bus.h"
#include "engram_vault.h"
#include "mem_bicameral.h"
#include "fault_box.h"
#include "scheduler_mux.h"
#include "holle_vm.h"

/* Runtime hooks implemented in runtime/holle_kernel.c. */
extern uint32_t holle_runtime_used_bytes(void);
extern uint32_t holle_runtime_physical_end(void);
extern int      holle_runtime_run_hisa(void);
extern int      holle_runtime_fault_recovery(void);
extern int      holle_runtime_wipe_command(void);
extern uint32_t holle_runtime_epoch_value(void);

static const char *skip_spaces(const char *s)
{
    while (*s == ' ' || *s == '\t') { s++; }
    return s;
}

static uint32_t trim_len(const char *s)
{
    uint32_t n = 0;
    while (s[n] && s[n] != ' ' && s[n] != '\t' && s[n] != '\r' && s[n] != '\n') {
        n++;
    }
    return n;
}

static int cmd_eq(const char *line, const char *cmd, uint32_t *len_out)
{
    uint32_t n = trim_len(line);
    uint32_t i;
    for (i = 0; i < n; i++) {
        if (cmd[i] == '\0' || line[i] != cmd[i]) { return 0; }
    }
    if (cmd[n] != '\0') { return 0; }
    if (len_out) { *len_out = n; }
    return 1;
}

void holle_shell_prompt(void)
{
    holle_console_puts("holle> ");
}

static int cmd_hwinfo(void)
{
    uint32_t eax = 0, ebx, ecx, edx;
    char vendor[13];
    uint32_t cores;
    uint32_t cr0 = holle_mem_cr0();
    uint32_t cr3 = holle_mem_cr3();
    uint32_t used = holle_runtime_used_bytes();
    uint32_t mem_ok = (used <= HOLLE_ARENA_BYTES) ? 1u : 0u;
    uint32_t prot_ok = (holle_mem_paging_enabled() && holle_mem_wp_enabled() &&
                        holle_mem_ro_pages_protected()) ? 1u : 0u;
    uint32_t k;
    int ok;

    __asm__ volatile ("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    vendor[0] = (char)(ebx & 0xFFu);
    vendor[1] = (char)((ebx >> 8) & 0xFFu);
    vendor[2] = (char)((ebx >> 16) & 0xFFu);
    vendor[3] = (char)((ebx >> 24) & 0xFFu);
    vendor[4] = (char)(edx & 0xFFu);
    vendor[5] = (char)((edx >> 8) & 0xFFu);
    vendor[6] = (char)((edx >> 16) & 0xFFu);
    vendor[7] = (char)((edx >> 24) & 0xFFu);
    vendor[8] = (char)(ecx & 0xFFu);
    vendor[9] = (char)((ecx >> 8) & 0xFFu);
    vendor[10] = (char)((ecx >> 16) & 0xFFu);
    vendor[11] = (char)((ecx >> 24) & 0xFFu);
    vendor[12] = '\0';
    eax = 1u;
    __asm__ volatile ("cpuid" : "+a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx));
    (void)ecx; (void)edx;
    cores = (ebx >> 16) & 0xFFu;
    if (cores == 0u) { cores = 1u; }

    holle_console_puts("[hwinfo] cpu=");
    holle_console_puts(vendor);
    holle_console_puts(" logical_cpus=");
    holle_console_put_u32(cores);
    holle_console_puts(" mode=x86-32 flat\n");
    holle_console_puts("[hwinfo] cr0=");
    holle_console_put_hex32(cr0);
    holle_console_puts(" wp=");
    holle_console_put_u32(holle_mem_wp_enabled());
    holle_console_puts(" paging=");
    holle_console_put_u32(holle_mem_paging_enabled());
    holle_console_puts(" cr3=");
    holle_console_put_hex32(cr3);
    holle_console_puts(" text_ro=yes rodata_ro=yes ro_pte_ok=");
    holle_console_put_u32(holle_mem_ro_pages_protected());
    holle_console_puts(" guard=yes\n");
    holle_console_puts("[hwinfo] arena logical=[0x00100000,0x00900000) usable_end=");
    holle_console_put_hex32(holle_runtime_physical_end());
    holle_console_puts(" budget=8.00 MB\n");
    for (k = 0; k < HOLLE_DOMAIN_COUNT; k++) {
        holle_console_puts("[hwinfo] Arena K");
        holle_console_put_u32(k);
        holle_console_puts(" base=");
        holle_console_put_hex32(HOLLE_DOMAIN_ARENA_BASE(k));
        holle_console_puts(" end=");
        holle_console_put_hex32(HOLLE_DOMAIN_ARENA_END(k));
        holle_console_puts(" stack=");
        holle_console_put_hex32(HOLLE_DOMAIN_STACK_BYTES);
        holle_console_puts(" committed_pages=");
        holle_console_put_u32(holle_vm_cluster_pages(k));
        holle_console_puts("\n");
    }
    holle_console_puts("[hwinfo] Camara Externa base=0x00700000 end=0x00900000 size=2.00 MB "
                       "bus=0x00700000 vault=0x00704000\n");
    holle_console_puts("[hwinfo] stacks_canary=");
    holle_console_puts(holle_mem_stack_canary_check() ? "OK" : "CORRUPT");
    holle_console_puts(" timer=PIT-");
    holle_console_put_u32(holle_sched_timer_hz());
    holle_console_puts("Hz apic=");
    holle_console_puts(holle_sched_apic_present() ? "yes" : "no");
    holle_console_puts(" sched_slices=K0:");
    holle_console_put_u32(holle_sched_slices(0u));
    holle_console_puts(",K1:");
    holle_console_put_u32(holle_sched_slices(1u));
    holle_console_puts(",K2:");
    holle_console_put_u32(holle_sched_slices(2u));
    holle_console_puts(",K3:");
    holle_console_put_u32(holle_sched_slices(3u));
    holle_console_puts(" switches=");
    holle_console_put_u32(holle_sched_switches());
    holle_console_puts("\n");
    holle_console_puts("[hwinfo] ram_used=");
    holle_console_put_u32(used);
    holle_console_puts(" bytes <= 8.00 MB=");
    holle_console_puts(mem_ok ? "yes" : "NO");
    holle_console_puts(" pool_pages=");
    holle_console_put_u32(holle_vm_pool_pages());
    holle_console_puts(" epoch=");
    holle_console_put_u32(holle_runtime_epoch_value());
    holle_console_puts("\n");
    ok = (int)(mem_ok && prot_ok && holle_mem_stack_canary_check());
    holle_console_puts("[hwinfo] status=");
    holle_console_puts(ok ? "PASS\n" : "FAIL\n");
    return ok ? 0 : -1;
}

static int cmd_bus(void)
{
    HolleSharedBus *bus = holle_bus_get();
    HollePacket64 pkt, out;
    uint64_t words[HOLLE_HISA_BURST_MAX];
    uint64_t extracted[HOLLE_HISA_BURST_MAX];
    uint32_t count = 0, i, used;
    int rc = 0;

    if (!holle_bus_valid()) {
        holle_console_puts("[bus] invalid signature/version status=FAIL\n");
        return -1;
    }
    holle_console_puts("[bus] magic=");
    holle_console_put_hex64(bus->magic);
    holle_console_puts(" version=");
    holle_console_put_u32(bus->version);
    holle_console_puts(" rings=");
    holle_console_put_u32(bus->ring_count);
    holle_console_puts(" lockfree=SPSC\n");
    for (i = 0; i < HOLLE_BUS_RINGS; i++) {
        used = holle_bus_ring_used(i);
        holle_console_puts("[bus] ring");
        holle_console_put_u32(i);
        holle_console_puts(" used=");
        holle_console_put_u32(used);
        holle_console_puts("/");
        holle_console_put_u32(HOLLE_RING_SLOTS - 1u);
        holle_console_puts("\n");
    }

    /* Inline HISA burst round-trip in ring 4. */
    words[0] = 0x0000000000000000ULL; /* NOP */
    words[1] = (1ULL << 58) | (0x3FULL << 35) | 0x40ULL;
    words[2] = (2ULL << 58) | (0x3FULL << 35) | 0x01ULL;
    words[3] = (0x0BULL << 58);        /* HALT */
    holle_bus_make_hisa_burst(&pkt, 0x5A5Au, 0u, 3u, holle_runtime_epoch_value(),
                              words, 4u);
    if (!holle_bus_packet_valid(&pkt)) { rc = -1; }
    if (holle_bus_push(HOLLE_RING_K0_TO_K3, &pkt) != 0) { rc = -1; }
    if (holle_bus_pop(HOLLE_RING_K0_TO_K3, &out) != 0) { rc = -1; }
    if (holle_bus_hisa_extract(&out, extracted, &count) != 0) { rc = -1; }
    if (count != 4u) { rc = -1; }
    for (i = 0; i < count; i++) {
        if (extracted[i] != words[i]) { rc = -1; }
    }
    if (!holle_bus_packet_valid(&out)) { rc = -1; }
    holle_console_puts("[bus] hisa_burst words=");
    holle_console_put_u32(count);
    holle_console_puts(" inline_ok=");
    holle_console_puts(rc == 0 ? "yes" : "no");
    holle_console_puts(" pushed=");
    holle_console_put_u64(bus->packets_pushed);
    holle_console_puts(" popped=");
    holle_console_put_u64(bus->packets_popped);
    holle_console_puts(" hisa_total=");
    holle_console_put_u64(bus->hisa_bursts);
    holle_console_puts("\n");
    holle_console_puts("[bus] faults=");
    holle_console_put_u32(holle_bus_fault_total());
    holle_console_puts(" epochs=K0:");
    holle_console_put_u32(holle_bus_domain_epoch(0u));
    holle_console_puts(" K1:");
    holle_console_put_u32(holle_bus_domain_epoch(1u));
    holle_console_puts(" K2:");
    holle_console_put_u32(holle_bus_domain_epoch(2u));
    holle_console_puts(" K3:");
    holle_console_put_u32(holle_bus_domain_epoch(3u));
    holle_console_puts(" status=");
    holle_console_puts(rc == 0 ? "PASS\n" : "FAIL\n");
    return rc;
}

static int cmd_engram_test(void)
{
    EngramVaultStatus st;
    int rc = holle_vault_self_test(&st);
    if (rc != 0) {
        holle_console_puts("[engram_test] vault transaction/search status=FAIL\n");
        return -1;
    }
    holle_console_puts("[engram_test] page=4096 signature=KERNEL_HOLLE_ENGRAME_ "
                       "vector=INT8x32 poly=0x814141AB payload=4032\n");
    holle_console_puts("[engram_test] slotA crc32q=");
    holle_console_put_hex32(st.crc32q_a);
    holle_console_puts(" hash64=");
    holle_console_put_hex64(st.hash64_a);
    holle_console_puts(" slotB crc32q=");
    holle_console_put_hex32(st.crc32q_b);
    holle_console_puts(" hash64=");
    holle_console_put_hex64(st.hash64_b);
    holle_console_puts("\n");
    holle_console_puts("[engram_test] active_slot=");
    holle_console_put_u32(st.active_slot);
    holle_console_puts(" tx_seq=");
    holle_console_put_u32(st.tx_seq);
    holle_console_puts(" dotA=");
    holle_console_put_int(st.dot_to_a);
    holle_console_puts(" dotB=");
    holle_console_put_int(st.dot_to_b);
    holle_console_puts(" search_slot=");
    holle_console_put_u32(st.search_slot);
    holle_console_puts(" crc_ok=A:");
    holle_console_put_u32(st.crc_ok_a);
    holle_console_puts(",B:");
    holle_console_put_u32(st.crc_ok_b);
    holle_console_puts(" status=PASS\n");
    return 0;
}

static int cmd_hisa_run(void)
{
    HolleQhalStats q;
    int rc = holle_runtime_run_hisa();
    if (holle_vm_qhal_self_test(&q) != 0) { rc = -1; }
    holle_console_puts("[hisa_run] transport=");
    holle_console_puts(holle_vm_qhal_transport());
    holle_console_puts(" qpu=");
    holle_console_put_u32(q.qpu_present);
    holle_console_puts(" L_BRANCH_LIQUID mode=");
    holle_console_puts(q.mode == HOLLE_QHAL_MODE_CLASSICAL ? "CLASSICAL_DETERMINISTIC"
                                                            : "LIQUID");
    holle_console_puts(" fallbacks=");
    holle_console_put_u32(q.classical_fallbacks);
    holle_console_puts(" branches=");
    holle_console_put_u32(q.liquid_branches);
    holle_console_puts(" rdtsc_last=");
    holle_console_put_u64(q.last_rdtsc_delta);
    holle_console_puts(" rdtsc_total=");
    holle_console_put_u64(q.total_rdtsc_delta);
    holle_console_puts("\n");
    holle_console_puts("[hisa_run] status=");
    holle_console_puts(rc == 0 ? "PASS\n" : "FAIL\n");
    return rc;
}

static int cmd_failover_test(void)
{
    return holle_fault_box_failover_test();
}

static int cmd_fault_inject(void)
{
    int rc = holle_runtime_fault_recovery();
    holle_console_puts("[fault_inject] epoch=");
    holle_console_put_u32(holle_runtime_epoch_value());
    holle_console_puts(" domain_epochs=K1:");
    holle_console_put_u32(holle_bus_domain_epoch(1u));
    holle_console_puts(" K2:");
    holle_console_put_u32(holle_bus_domain_epoch(2u));
    holle_console_puts(" K3:");
    holle_console_put_u32(holle_bus_domain_epoch(3u));
    holle_console_puts("\n");
    return rc;
}

static int cmd_wipe(void)
{
    int rc = holle_runtime_wipe_command();
    holle_console_puts("[wipe] status=");
    holle_console_puts(rc == 0 ? "PASS\n" : "FAIL\n");
    return rc;
}

int holle_shell_execute(const char *line)
{
    const char *s = skip_spaces(line);
    if (*s == '\0' || *s == '\r' || *s == '\n') { return 0; }
    holle_shell_prompt();
    /* Echo the command name up to line end for readable logs. */
    {
        const char *p = s;
        while (*p && *p != '\r' && *p != '\n') { holle_console_putc(*p); p++; }
        holle_console_puts("\n");
    }
    if (cmd_eq(s, "hwinfo", 0)) { return cmd_hwinfo(); }
    if (cmd_eq(s, "bus", 0)) { return cmd_bus(); }
    if (cmd_eq(s, "engram_test", 0)) { return cmd_engram_test(); }
    if (cmd_eq(s, "hisa_run", 0)) { return cmd_hisa_run(); }
    if (cmd_eq(s, "failover_test", 0)) { return cmd_failover_test(); }
    if (cmd_eq(s, "fault_inject", 0)) { return cmd_fault_inject(); }
    if (cmd_eq(s, "wipe", 0)) { return cmd_wipe(); }
    holle_console_puts("[shell] unknown command: ");
    holle_console_puts(s);
    holle_console_puts("\n");
    return -1;
}

int holle_shell_autotest(void)
{
    static const char *const cmds[7] = {
        "hwinfo", "bus", "engram_test", "hisa_run",
        "failover_test", "fault_inject", "wipe"
    };
    uint32_t i, ok = 0;
    int rc = 0;
    for (i = 0; i < 7u; i++) {
        if (holle_shell_execute(cmds[i]) == 0) { ok++; }
        else { rc = -1; }
    }
    holle_console_puts("[shell] autotest commands=");
    holle_console_put_u32(ok);
    holle_console_puts("/7 status=");
    holle_console_puts(rc == 0 ? "PASS\n" : "FAIL\n");
    return rc;
}
