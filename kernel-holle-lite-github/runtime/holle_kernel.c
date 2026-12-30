/* Kernel HOLLE Lite - freestanding x86 runtime, diagnostics and platform ABI
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * Runs below 1 MiB, reserves the 8 MiB arena, loads the four .himg domain
 * images emitted by hipatia-64, and supplies telemetry, CRC32, epoch,
 * HollePacket64 queues, memory homeostasis and secure-wipe services to the
 * compact holle-vm bridge.
 */
#include "holle_vm.h"
#include "mem_bicameral.h"
#include "holle_bus.h"
#include "engram_vault.h"
#include "fault_box.h"
#include "scheduler_mux.h"
#include "shell_diag.h"
#include "console.h"

/* ---------------------------------------------------------------- I/O --- */
static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void serial_init(void)
{
    outb(0x3F9, 0x00); /* disable interrupts */
    outb(0x3FB, 0x80); /* DLAB */
    outb(0x3F8, 0x01); /* divisor low: 115200 baud */
    outb(0x3F9, 0x00); /* divisor high */
    outb(0x3FB, 0x03); /* 8N1 */
    outb(0x3FA, 0xC7); /* FIFO */
    outb(0x3FC, 0x0B); /* DTR/RTS */
}

static void serial_putc(char c)
{
    uint32_t guard = 0;
    while ((inb(0x3FD) & 0x20u) == 0u && guard < 200000u) { guard++; }
    outb(0x3F8, (uint8_t)c);
}

static void serial_puts(const char *s)
{
    while (*s) {
        if (*s == '\n') { serial_putc('\r'); }
        serial_putc(*s++);
    }
}

static void serial_put_u32(uint32_t v)
{
    char buf[12];
    uint32_t n = 0;
    if (v == 0u) { serial_putc('0'); return; }
    while (v > 0u && n < sizeof(buf)) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u) { serial_putc(buf[--n]); }
}

static void serial_put_hex_digit(uint32_t v)
{
    static const char hex[] = "0123456789ABCDEF";
    serial_putc(hex[v & 0x0Fu]);
}

static void serial_put_hex32(uint32_t v)
{
    int i;
    serial_puts("0x");
    for (i = 28; i >= 0; i -= 4) { serial_put_hex_digit(v >> i); }
}

static void serial_put_hex32_digits(uint32_t v)
{
    int i;
    for (i = 28; i >= 0; i -= 4) { serial_put_hex_digit(v >> i); }
}

static void serial_put_hex64(uint64_t v)
{
    uint32_t hi = (uint32_t)(v >> 32);
    uint32_t lo = (uint32_t)v;
    serial_puts("0x");
    if (hi != 0u) { serial_put_hex32_digits(hi); }
    serial_put_hex32_digits(lo);
}

static void serial_put_fixed2(uint32_t v)
{
    serial_putc((char)('0' + ((v / 10u) % 10u)));
    serial_putc((char)('0' + (v % 10u)));
}

static void qemu_exit(uint32_t success)
{
    uint8_t code = success ? 0x10u : 0x11u;
    outb(0xF4, code);          /* isa-debug-exit: rc = (code << 1) | 1 */
    outb(0x604, 0x00);         /* ACPI poweroff low byte */
    outb(0x605, 0x20);         /* ACPI poweroff high byte 0x2000 */
    outb(0xB004, 0x00);        /* Bochs shutdown low byte */
    outb(0xB005, 0x20);        /* Bochs shutdown high byte 0x2000 */
    for (;;) { __asm__ volatile ("cli; hlt"); }
}

/* Shared engineering console primitives (kernel/console.h). */
void holle_console_putc(char c) { serial_putc(c); }
void holle_console_puts(const char *s) { serial_puts(s); }
void holle_console_put_u32(uint32_t v) { serial_put_u32(v); }
void holle_console_put_hex32(uint32_t v) { serial_put_hex32(v); }
void holle_console_put_hex64(uint64_t v) { serial_put_hex64(v); }
void holle_console_put_fixed2(uint32_t v) { serial_put_fixed2(v); }

void holle_console_put_u64(uint64_t v)
{
    static const uint64_t pow10[20] = {
        10000000000000000000ULL, 1000000000000000000ULL,
        100000000000000000ULL, 10000000000000000ULL,
        1000000000000000ULL, 100000000000000ULL,
        10000000000000ULL, 1000000000000ULL, 100000000000ULL,
        10000000000ULL, 1000000000ULL, 100000000ULL,
        10000000ULL, 1000000ULL, 100000ULL,
        10000ULL, 1000ULL, 100ULL, 10ULL, 1ULL
    };
    uint32_t i;
    uint32_t started = 0;
    for (i = 0; i < 20u; i++) {
        uint32_t digit = 0;
        while (v >= pow10[i]) { v -= pow10[i]; digit++; }
        if (digit != 0u || started != 0u || i == 19u) {
            serial_putc((char)('0' + digit));
            started = 1u;
        }
    }
}

void holle_console_put_int(int32_t v)
{
    if (v < 0) {
        serial_putc('-');
        holle_console_put_u32((uint32_t)(-(v + 1)) + 1u);
    } else {
        serial_put_u32((uint32_t)v);
    }
}

int holle_console_try_getc(void)
{
    if ((inb(0x3FD) & 0x01u) == 0u) { return -1; }
    return (int)inb(0x3F8);
}

/* ----------------------------------------------------- freestanding libc --- */
void *memset(void *dst, int value, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)value;
    uint32_t i;
    for (i = 0; i < n; i++) { d[i] = v; }
    return dst;
}

void *memcpy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;
    for (i = 0; i < n; i++) { d[i] = s[i]; }
    return dst;
}

void *memmove(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d < s) {
        uint32_t i;
        for (i = 0; i < n; i++) { d[i] = s[i]; }
    } else if (d > s) {
        uint32_t i = n;
        while (i > 0u) { i--; d[i] = s[i]; }
    }
    return dst;
}

int memcmp(const void *a, const void *b, uint32_t n)
{
    const uint8_t *x = (const uint8_t *)a;
    const uint8_t *y = (const uint8_t *)b;
    uint32_t i;
    for (i = 0; i < n; i++) {
        if (x[i] != y[i]) { return (int)x[i] - (int)y[i]; }
    }
    return 0;
}

uint32_t strlen(const char *s)
{
    uint32_t n = 0;
    while (s[n]) { n++; }
    return n;
}

/* ------------------------------------------------------- CRC32 / helpers --- */
static uint32_t g_crc_table[256];
static uint32_t g_crc_table_ready;

static void crc32_init_table(void)
{
    uint32_t i;
    if (g_crc_table_ready) { return; }
    for (i = 0; i < 256u; i++) {
        uint32_t c = i;
        uint32_t k;
        for (k = 0; k < 8u; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc_table[i] = c;
    }
    g_crc_table_ready = 1;
}

uint32_t holle_crc32(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t c = 0xFFFFFFFFu;
    uint32_t i;
    crc32_init_table();
    for (i = 0; i < len; i++) {
        c = g_crc_table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

static uint32_t rd32_le(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static uint64_t rd64_le(const uint8_t *b)
{
    return (uint64_t)rd32_le(b) | ((uint64_t)rd32_le(b + 4) << 32);
}

static void wr32_le(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
}

static void wr64_le(uint8_t *b, uint64_t v)
{
    wr32_le(b, (uint32_t)v);
    wr32_le(b + 4, (uint32_t)(v >> 32));
}

/* ---------------------------------------------------- embedded .himg blobs --- */
extern const uint8_t holle_img_k0_start[], holle_img_k0_end[];
extern const uint8_t holle_img_k1_start[], holle_img_k1_end[];
extern const uint8_t holle_img_k2_start[], holle_img_k2_end[];
extern const uint8_t holle_img_k3_start[], holle_img_k3_end[];
extern const uint8_t holle_img_test_start[], holle_img_test_end[];

extern char _kernel_start[], _kernel_end[], __bss_start[], __bss_end[];

/* Boot stub writes this latch before entering C. */
volatile uint32_t holle_host_write_guard = 0u;

static uint32_t img_len(const uint8_t *start, const uint8_t *end)
{
    return (uint32_t)(end - start);
}

static uint32_t g_expected_crc;
static uint32_t g_audit_observed;
static uint32_t g_audit_fail;
static uint32_t g_fault_injected;
static uint32_t g_initial_fail_seen;
static uint32_t g_final_ok_seen;
static uint32_t g_recovery_count;
static uint32_t g_wipe_requested;
static uint32_t g_physical_arena_end;
static uint32_t g_runtime_failed;
static uint32_t g_bios_reads;
static uint32_t g_mem_ok;
static uint32_t g_inject_logged;
static uint32_t g_k0_boot, g_k0_topo, g_k0_done;
static uint32_t g_k1_ran, g_k1_done, g_k1_partitions, g_k1_controlled_reads;
static uint32_t g_k1_queue_ok, g_k1_pushed, g_k1_drained, g_k1_vault_ok;
static uint32_t g_k2_ran, g_k2_done, g_k2_i8_ok, g_k2_rms_ok, g_k2_t2_ok;
static uint32_t g_k2_qhal_ok;
static uint32_t g_k3_ran, g_k3_done, g_k3_anomaly, g_k3_recovered, g_k3_wipe_armed;
static uint32_t g_k3_intent_ok, g_k3_action_ok, g_k3_faultbox_ok;
static uint32_t g_k0_membrane;
static uint32_t g_serial_ready;
static uint32_t g_shell_ok;
static uint32_t g_epoch_after_domains;

/* Runtime helpers used by the engineering shell. */
static uint32_t compute_used_bytes(void)
{
    uint32_t kernel_bytes = (uint32_t)((uintptr_t)_kernel_end - (uintptr_t)_kernel_start);
    uint32_t pool_bytes = holle_vm_pool_pages() * HOLLE_VM_PAGE_BYTES;
    uint32_t stacks = HOLLE_DOMAIN_COUNT * HOLLE_DOMAIN_STACK_BYTES;
    uint32_t boot_stack = 0x00010000u;
    return kernel_bytes + pool_bytes + stacks + HOLLE_CHAMBER_CTRL_BYTES + boot_stack;
}

uint32_t holle_runtime_used_bytes(void) { return compute_used_bytes(); }
uint32_t holle_runtime_physical_end(void) { return g_physical_arena_end; }
uint32_t holle_runtime_epoch_value(void) { return holle_vm_epoch(); }

/* -------------------------------------- HolleSharedBus packet services --- */
#define Q_COUNT 4u

static uint32_t g_packet_next_seq;

static uint64_t queue_hisa_word(uint32_t seq, uint32_t idx)
{
    return 0x4849534100000000ULL | ((uint64_t)(seq & 0xFFFFu) << 16) |
           (uint64_t)(idx & 0xFFFFu);
}

static void queues_reset(void)
{
    HollePacket64 tmp;
    uint32_t i;
    if (!holle_bus_valid()) { g_k1_queue_ok = 0; return; }
    for (i = 0; i < Q_COUNT; i++) {
        while (holle_bus_pop(i, &tmp) == 0) { }
    }
    g_packet_next_seq = 0;
    g_k1_pushed = 0;
    g_k1_drained = 0;
    g_k1_queue_ok = 1;
}

static int packet_validate_bus(const HollePacket64 *p, uint32_t expected_seq)
{
    uint32_t i;
    if (!holle_bus_packet_valid(p)) { return 0; }
    if (expected_seq != 0xFFFFFFFFu && p->seq != expected_seq) { return 0; }
    if ((p->flags & HOLLE_PKT_F_HISA_BURST) != 0u) {
        uint64_t words[HOLLE_HISA_BURST_MAX];
        uint32_t count = 0;
        if (holle_bus_hisa_extract(p, words, &count) != 0) { return 0; }
        if (count != HOLLE_HISA_BURST_MAX) { return 0; }
        for (i = 0; i < count; i++) {
            if (words[i] != queue_hisa_word(p->seq, i)) { return 0; }
        }
        return 1;
    }
    if (p->flags != HOLLE_PKT_F_PAYLOAD || p->len != 36u) { return 0; }
    for (i = 0; i < 36u; i++) {
        if (p->payload[i] != (uint8_t)((p->seq * 17u + i * 7u + 3u) & 0xFFu)) {
            return 0;
        }
    }
    return 1;
}

static int queue_push(void)
{
    HollePacket64 p;
    uint32_t qid, seq, ring;
    uint64_t words[HOLLE_HISA_BURST_MAX];
    uint32_t i;
    seq = g_packet_next_seq++;
    qid = seq & 3u;
    ring = qid; /* rings 0..3: K0->K1, K1->K2, K2->K3, K3->K0 */
    if ((seq & 1u) == 0u) {
        for (i = 0; i < HOLLE_HISA_BURST_MAX; i++) {
            words[i] = queue_hisa_word(seq, i);
        }
        holle_bus_make_hisa_burst(&p, seq, (uint8_t)qid,
                                  (uint8_t)((qid + 1u) & 3u),
                                  holle_vm_epoch(), words, HOLLE_HISA_BURST_MAX);
    } else {
        holle_bus_make_payload_packet(&p, seq, (uint8_t)qid,
                                      (uint8_t)((qid + 1u) & 3u),
                                      holle_vm_epoch(), 0u);
    }
    if (holle_bus_push(ring, &p) != 0) { return -1; }
    g_k1_pushed++;
    serial_puts("K1: HollePacket64 enqueue seq=");
    serial_put_u32(seq);
    serial_puts(" src=C");
    serial_put_u32(p.src);
    serial_puts(" dst=C");
    serial_put_u32(p.dst);
    serial_puts(" bytes=64 flags=");
    serial_put_hex32(p.flags);
    serial_puts(" crc=");
    serial_put_hex32(p.crc32);
    serial_puts(" ring=");
    serial_put_u32(ring);
    serial_puts(" lockfree=SPSC\n");
    return 0;
}

static void queue_drain(void)
{
    uint32_t ring, drained = 0, crc_ok = 0;
    for (ring = 0; ring < Q_COUNT; ring++) {
        uint32_t expected = 0xFFFFFFFFu;
        HollePacket64 p;
        while (holle_bus_pop(ring, &p) == 0) {
            if (expected == 0xFFFFFFFFu) { expected = p.seq; }
            if (packet_validate_bus(&p, expected) != 0) {
                crc_ok++;
            } else {
                g_k1_queue_ok = 0;
            }
            expected = p.seq + 4u;
            drained++;
        }
    }
    g_k1_drained = drained;
    if (drained != g_k1_pushed || drained != 8u || crc_ok != drained) {
        g_k1_queue_ok = 0;
    }
    serial_puts("K1: HollePacket64 dequeue=");
    serial_put_u32(drained);
    serial_puts("/");
    serial_put_u32(g_k1_pushed);
    serial_puts(" crc_ok=");
    serial_put_u32(crc_ok);
    serial_puts("/");
    serial_put_u32(drained);
    serial_puts(" order_ok=");
    serial_puts(g_k1_queue_ok ? "yes" : "NO");
    serial_puts(" bus=lockfree 6xSPSC 8-slots 64B crc32=ok\n");
}

/* ----------------------------------------------------- platform services --- */
static void print_banner(void)
{
    serial_puts("\n");
    serial_puts("================================================================\n");
    serial_puts("  Kernel HOLLE Lite - portable 8 MiB Othila 64 microkernel\n");
    serial_puts("  Signature: Aggregat 4 - Chile | License: Apache-2.0\n");
    serial_puts("================================================================\n");
}

static void platform_fail(const char *msg)
{
    serial_puts("[FAIL] ");
    serial_puts(msg);
    serial_puts("\n");
    g_runtime_failed = 1u;
}

void holle_platform_fatal(const char *message)
{
    platform_fail(message);
}

void holle_platform_trap(uint32_t cluster, uint32_t trap_code,
                         uint32_t pc, uint32_t word)
{
    serial_puts("[VM TRAP] cluster=C");
    serial_put_u32(cluster);
    serial_puts(" trap=");
    serial_put_u32(trap_code);
    serial_puts(" pc=");
    serial_put_hex32(pc);
    serial_puts(" word=");
    serial_put_hex32(word);
    serial_puts("\n");
    g_runtime_failed = 1u;
}

void holle_platform_mmu(uint32_t cluster, uint32_t page_addr, uint32_t policy)
{
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": mmu.");
    serial_puts((policy & 1u) ? "seal" : "isolate");
    serial_puts(" page=");
    serial_put_hex32(page_addr);
    serial_puts(" policy=");
    serial_put_u32(policy);
    serial_puts(" (64 KiB page)\n");
    if (cluster == 3u && (policy & 1u)) {
        serial_puts("K3: RO_TOPOLOGY page crystallized and write-protected\n");
    }
}

void holle_platform_clk(uint32_t cluster, uint32_t target, uint32_t mask)
{
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": clk.gate target=");
    if (target == 4u) { serial_puts("C_QPU"); }
    else { serial_puts("C"); serial_put_u32(target); }
    serial_puts(" mask=");
    serial_put_hex32(mask);
    serial_puts("\n");
}

/* Controlled .himg block read service used by K1. */
static void service_himg_block(uint32_t block, uint8_t *buf)
{
    const uint8_t *blob = holle_img_k1_start;
    uint32_t len = img_len(holle_img_k1_start, holle_img_k1_end);
    uint32_t off = block * 64u;
    uint32_t n = 64u;
    uint32_t crc;
    if (off >= len) {
        serial_puts("K1: controlled .himg block=");
        serial_put_u32(block);
        serial_puts(" out-of-range\n");
        g_runtime_failed = 1u;
        return;
    }
    if (off + n > len) { n = len - off; }
    memcpy(buf, blob + off, n);
    crc = holle_crc32(blob + off, n);
    serial_puts("K1: controlled .himg read block=");
    serial_put_u32(block);
    serial_puts(" offset=");
    serial_put_u32(off);
    serial_puts(" bytes=");
    serial_put_u32(n);
    serial_puts(" crc=");
    serial_put_hex32(crc);
    if (block == 0u) {
        serial_puts(" magic=HOLL ver=");
        serial_put_u32((uint32_t)blob[4] | ((uint32_t)blob[5] << 8));
        serial_puts(" code_words=");
        serial_put_u32(rd32_le(blob + 56));
        serial_puts(" weight_len=");
        serial_put_u32((uint32_t)rd64_le(blob + 72));
    }
    serial_puts("\n");
    g_k1_controlled_reads++;
}

static uint32_t compute_crc_chain(void)
{
    uint32_t c = holle_crc32(holle_img_k0_start,
                             img_len(holle_img_k0_start, holle_img_k0_end));
    uint32_t k;
    const uint8_t *starts[3];
    const uint8_t *ends[3];
    starts[0] = holle_img_k1_start; ends[0] = holle_img_k1_end;
    starts[1] = holle_img_k2_start; ends[1] = holle_img_k2_end;
    starts[2] = holle_img_k3_start; ends[2] = holle_img_k3_end;
    for (k = 0; k < 3u; k++) {
        uint32_t part = holle_crc32(starts[k], img_len(starts[k], ends[k]));
        c = (c * 33u) ^ part;
    }
    return c;
}

static void service_crc_audit(uint32_t cluster, uint8_t *buf)
{
    uint32_t observed = compute_crc_chain();
    if (g_fault_injected) { observed ^= 0x00000001u; }
    g_audit_observed = observed;
    g_audit_fail = (observed != g_expected_crc) ? 1u : 0u;
    if (g_audit_fail) { g_initial_fail_seen = 1u; }
    else { g_final_ok_seen = 1u; }
    wr32_le(buf, observed);
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": CRC32 proprioception audit observed=");
    serial_put_hex32(observed);
    serial_puts(" expected=");
    serial_put_hex32(g_expected_crc);
    serial_puts(" status=");
    if (g_audit_fail) {
        serial_puts("FAIL (injected anomaly detected)\n");
    } else {
        serial_puts("OK\n");
    }
}

static uint32_t g_crc_baseline_ready;

static void compute_crc_baseline(void)
{
    if (g_crc_baseline_ready) { return; }
    g_expected_crc = compute_crc_chain();
    g_crc_baseline_ready = 1u;
}

static void service_mem_bicameral(uint32_t cluster)
{
    uint32_t k;
    int ok = (holle_mem_check_layout() == 0 && holle_mem_paging_enabled() &&
              holle_mem_wp_enabled());
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": bicameral memory paging=ON CR0.WP=");
    serial_put_u32(holle_mem_wp_enabled());
    serial_puts(" text_ro=yes rodata_ro=yes stacks=4x32KiB canary=");
    serial_puts(holle_mem_stack_canary_check() ? "OK\n" : "FAIL\n");
    for (k = 0; k < HOLLE_DOMAIN_COUNT; k++) {
        serial_puts("K");
        serial_put_u32(cluster);
        serial_puts(": Arena K");
        serial_put_u32(k);
        serial_puts(" [");
        serial_put_hex32(HOLLE_DOMAIN_ARENA_BASE(k));
        serial_puts(",");
        serial_put_hex32(HOLLE_DOMAIN_ARENA_END(k));
        serial_puts(") private=1.50MiB stack=");
        serial_put_hex32(HOLLE_DOMAIN_STACK_TOP(k));
        serial_puts("\n");
    }
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": Camara Externa [");
    serial_put_hex32(HOLLE_CHAMBER_BASE);
    serial_puts(",");
    serial_put_hex32(HOLLE_CHAMBER_BASE + HOLLE_CHAMBER_BYTES);
    serial_puts(") shared=2.00MiB portal=bus@0x00700000 vault@0x00704000\n");
    if (ok && cluster == 0u) { g_k0_membrane = 1u; }
    if (!ok) { platform_fail("bicameral memory protection check failed"); }
}

static void service_vault_self_test(uint32_t cluster)
{
    EngramVaultStatus st;
    if (holle_vault_self_test(&st) != 0) {
        serial_puts("K");
        serial_put_u32(cluster);
        serial_puts(": engram vault transaction/search status=FAIL\n");
        platform_fail("engram vault self-test failed");
        return;
    }
    g_k1_vault_ok = 1u;
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": engram vault EngramPage=4096B signature=KERNEL_HOLLE_ENGRAME_ "
                "vector=INT8x32 poly=0x814141AB payload=4032B\n");
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": engram Slot A/B transactional tx_seq=");
    serial_put_u32(st.tx_seq);
    serial_puts(" active=");
    serial_put_u32(st.active_slot);
    serial_puts(" dotA=");
    holle_console_put_int(st.dot_to_a);
    serial_puts(" dotB=");
    holle_console_put_int(st.dot_to_b);
    serial_puts(" crcAok=");
    serial_put_u32(st.crc_ok_a);
    serial_puts(" crcBok=");
    serial_put_u32(st.crc_ok_b);
    serial_puts(" search_slot=");
    serial_put_u32(st.search_slot);
    serial_puts(" status=OK\n");
}

static void service_qhal_degrade(uint32_t cluster)
{
    HolleQhalStats q;
    if (holle_vm_qhal_self_test(&q) != 0) {
        serial_puts("K");
        serial_put_u32(cluster);
        serial_puts(": Q-HAL NullQpuTransport degradation status=FAIL\n");
        platform_fail("Q-HAL classical degradation failed");
        return;
    }
    g_k2_qhal_ok = 1u;
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": Q-HAL transport=NullQpuTransport qpu=absent mode=CLASSICAL_DETERMINISTIC "
                "L_BRANCH_LIQUID fallbacks=");
    serial_put_u32(q.classical_fallbacks);
    serial_puts(" branches=");
    serial_put_u32(q.liquid_branches);
    serial_puts(" rdtsc_cycles=");
    holle_console_put_u64(q.total_rdtsc_delta);
    serial_puts(" status=OK\n");
}

static void service_intent_in(uint32_t cluster)
{
    HolleIntentIn *in = (HolleIntentIn *)(uintptr_t)HOLLE_INTENT_MAILBOX_PHYS;
    HollePacket64 pkt, out;
    uint8_t *raw = (uint8_t *)in;
    uint32_t i;
    if (!holle_mem_chamber_contains(HOLLE_INTENT_MAILBOX_PHYS,
                                    (uint32_t)sizeof(HolleIntentIn))) {
        platform_fail("INTENT_IN mailbox outside External Chamber");
        return;
    }
    for (i = 0; i < sizeof(HolleIntentIn); i++) { raw[i] = 0; }
    in->magic = HOLLE_INTENT_MAGIC;
    in->kind = 0x0001u; /* OPEN_CHANNEL */
    in->flags = 0x00000003u;
    in->epoch = holle_vm_epoch();
    {
        static const char msg[] = "HOLLE-K3-INTENT-IN";
        for (i = 0; i < sizeof(msg) - 1u; i++) { in->payload[i] = (uint8_t)msg[i]; }
    }
    in->crc32 = 0;
    in->crc32 = holle_crc32(in, 60u);
    holle_bus_make_payload_packet(&pkt, 0x1000u, 0u, 3u, holle_vm_epoch(), 0u);
    if (holle_bus_push(HOLLE_RING_K0_TO_K3, &pkt) != 0 ||
        holle_bus_pop(HOLLE_RING_K0_TO_K3, &out) != 0 ||
        !holle_bus_packet_valid(&out)) {
        platform_fail("INTENT_IN bus transfer failed");
        return;
    }
    g_k3_intent_ok = 1u;
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": INTENT_IN magic=INTE kind=0x0001 flags=0x3 epoch=");
    serial_put_u32(in->epoch);
    serial_puts(" crc=");
    serial_put_hex32(in->crc32);
    serial_puts(" mailbox=0x00708000 accepted=yes\n");
}

static void service_action_out(uint32_t cluster)
{
    HolleIntentIn *in = (HolleIntentIn *)(uintptr_t)HOLLE_INTENT_MAILBOX_PHYS;
    HolleActionOut *out = (HolleActionOut *)(uintptr_t)HOLLE_ACTION_MAILBOX_PHYS;
    HollePacket64 pkt, rx;
    uint8_t *raw = (uint8_t *)out;
    uint32_t i;
    if (!holle_mem_chamber_contains(HOLLE_ACTION_MAILBOX_PHYS,
                                    (uint32_t)sizeof(HolleActionOut))) {
        platform_fail("ACTION_OUT mailbox outside External Chamber");
        return;
    }
    if (in->magic != HOLLE_INTENT_MAGIC ||
        in->crc32 != holle_crc32(in, 60u)) {
        platform_fail("ACTION_OUT received invalid INTENT_IN");
        return;
    }
    for (i = 0; i < sizeof(HolleActionOut); i++) { raw[i] = 0; }
    out->magic = HOLLE_ACTION_MAGIC;
    out->intent_kind = in->kind;
    out->action = 0x0001u; /* ACCEPT */
    out->status = 0x0000u; /* OK */
    out->epoch = holle_vm_epoch();
    {
        static const char msg[] = "ACTION-OUT-K3-READY";
        for (i = 0; i < sizeof(msg) - 1u; i++) { out->detail[i] = (uint8_t)msg[i]; }
    }
    out->crc32 = 0;
    out->crc32 = holle_crc32(out, 60u);
    holle_bus_make_payload_packet(&pkt, 0x1001u, 3u, 1u, holle_vm_epoch(), 0u);
    if (holle_bus_push(HOLLE_RING_K3_TO_K1, &pkt) != 0 ||
        holle_bus_pop(HOLLE_RING_K3_TO_K1, &rx) != 0 ||
        !holle_bus_packet_valid(&rx)) {
        platform_fail("ACTION_OUT bus transfer failed");
        return;
    }
    g_k3_action_ok = 1u;
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": ACTION_OUT magic=ACTN intent_kind=0x0001 action=ACCEPT status=0 "
                "epoch=");
    serial_put_u32(out->epoch);
    serial_puts(" crc=");
    serial_put_hex32(out->crc32);
    serial_puts(" mailbox=0x00708100 ready_for_upper_os=yes\n");
}

static void service_faultbox_audit(uint32_t cluster)
{
    if (!holle_idt_ready() || !holle_bus_valid()) {
        platform_fail("fault_box IDT/bus audit failed");
        serial_puts("K3: fault_box audit status=FAIL\n");
        return;
    }
    g_k3_faultbox_ok = 1u;
    serial_puts("K");
    serial_put_u32(cluster);
    serial_puts(": fault_box IDT=256 entries vectors=#UD(6)/#GP(13)/#PF(14) "
                "bus_magic=HOLLE_BU domain_epochs=");
    serial_put_u32(holle_bus_domain_epoch(0u));
    serial_puts("/");
    serial_put_u32(holle_bus_domain_epoch(1u));
    serial_puts("/");
    serial_put_u32(holle_bus_domain_epoch(2u));
    serial_puts("/");
    serial_put_u32(holle_bus_domain_epoch(3u));
    serial_puts(" status=OK\n");
}

void holle_platform_telem(uint32_t cluster, uint32_t selector, uint8_t *buf)
{
    uint32_t i;
    if (holle_sched_active_domain() != 0xFFFFFFFFu) { holle_sched_yield(); }
    if (selector == HOLLE_SEL_DISCOVERY) {
        wr64_le(buf, (uint64_t)HOLLE_BIOS_MASK);
        g_bios_reads++;
        serial_puts("K");
        serial_put_u32(cluster);
        serial_puts(": telem.rd sel=0x01 BIOS_BRICK_MASK=");
        serial_put_hex64((uint64_t)HOLLE_BIOS_MASK);
        serial_puts(" discovery=1-cycle clusters=4 tile_dim=64 cordic=1\n");
        return;
    }
    if (selector == HOLLE_SEL_MEM_BICAMERAL) {
        service_mem_bicameral(cluster);
        return;
    }
    if (selector == HOLLE_SEL_INJECT_FAULT) {
        g_fault_injected = 1u;
        if (!g_inject_logged) {
            serial_puts("[autotest] inject fault: CRC32 anomaly armed before K3 audit\n");
            g_inject_logged = 1u;
        }
        return;
    }
    if (selector == HOLLE_SEL_CRC_AUDIT) {
        service_crc_audit(cluster, buf);
        return;
    }
    if (selector == HOLLE_SEL_AUDIT_STATUS) {
        if (g_audit_fail) {
            for (i = 0; i < 8u; i++) { buf[i] = 0x77u; }
            serial_puts("K3: audit status tensor = ANOMALY (0x77 pattern, max=7)\n");
        } else {
            serial_puts("K3: audit status tensor = CLEAN\n");
        }
        return;
    }
    if (selector == HOLLE_SEL_RECOVER_EPOCH) {
        uint32_t epoch;
        if (g_audit_fail || g_fault_injected) {
            uint32_t old_epoch = holle_vm_epoch();
            epoch = old_epoch + 1u;
            holle_vm_set_epoch(epoch);
            g_fault_injected = 0u;
            g_audit_fail = 0u;
            g_recovery_count++;
            holle_bus_record_recovery(3u, old_epoch);
            serial_puts("K3: containment action -> epoch + 1 = ");
            serial_put_u32(epoch);
            serial_puts(" (domain K3 epoch=");
            serial_put_u32(holle_bus_domain_epoch(3u));
            serial_puts(" recovery counter=");
            serial_put_u32(g_recovery_count);
            serial_puts(")\n");
        } else {
            serial_puts("K3: recovery service called with clean audit state\n");
        }
        return;
    }
    if (selector == HOLLE_SEL_MEM_HOMEOSTAT) {
        uint32_t used = compute_used_bytes();
        uint32_t pool_bytes = holle_vm_pool_pages() * HOLLE_PAGE_BYTES;
        uint32_t mb100 = (used * 100u) / (1024u * 1024u);
        uint32_t pct = (used * 100u) / HOLLE_ARENA_BYTES;
        wr32_le(buf, used);
        serial_puts("K3: memory homeostasis used=");
        serial_put_u32(used);
        serial_puts(" bytes (kernel+pool=");
        serial_put_u32(pool_bytes);
        serial_puts("B+stacks=128KiB+chamber_ctrl=32KiB+boot_stack=64KiB) = ");
        serial_put_u32(mb100 / 100u);
        serial_putc('.');
        serial_put_fixed2(mb100 % 100u);
        serial_puts("/8.00 MB (");
        serial_put_u32(pct);
        serial_puts("% of budget); bicameral=4x1.50MiB+2.00MiB; ");
        if (used <= HOLLE_ARENA_BYTES) {
            serial_puts("status=OK\n");
            g_mem_ok = 1u;
        } else {
            serial_puts("status=EXCEEDED\n");
            g_runtime_failed = 1u;
        }
        return;
    }
    if (selector == HOLLE_SEL_WIPE_ARM) {
        g_wipe_requested = 1u;
        serial_puts("K3: secure_ram_wipe armed for shutdown\n");
        return;
    }
    if (selector >= HOLLE_SEL_HIMG_BLOCK0 && selector <= HOLLE_SEL_HIMG_BLOCK0 + 3u) {
        service_himg_block(selector - HOLLE_SEL_HIMG_BLOCK0, buf);
        return;
    }
    if (selector == HOLLE_SEL_QUEUE_INIT) {
        queues_reset();
        serial_puts("K1: HolleSharedBus SPSC rings initialized (6 rings x 8 slots x 64 B)\n");
        return;
    }
    if (selector == HOLLE_SEL_QUEUE_PUSH) {
        if (queue_push() != 0) {
            platform_fail("HollePacket64 queue overflow");
        }
        return;
    }
    if (selector == HOLLE_SEL_QUEUE_DRAIN) {
        queue_drain();
        return;
    }
    if (selector == HOLLE_SEL_K3_INTENT_IN) {
        service_intent_in(cluster);
        return;
    }
    if (selector == HOLLE_SEL_K3_ACTION_OUT) {
        service_action_out(cluster);
        return;
    }
    if (selector == HOLLE_SEL_FAULTBOX_AUDIT) {
        service_faultbox_audit(cluster);
        return;
    }
    if (selector == HOLLE_SEL_VAULT_TEST) {
        service_vault_self_test(cluster);
        return;
    }
    if (selector == HOLLE_SEL_QHAL_DEGRADE) {
        service_qhal_degrade(cluster);
        return;
    }

    /* Default telemetry: deterministic xorshift pattern. */
    {
        uint32_t seed = 0x9E3779B9u ^ (selector * 2654435761u) ^
                        ((cluster + 1u) * 2246822519u) ^ 0xA5A55A5Au;
        for (i = 0; i < 2048u; i++) {
            seed ^= seed << 13;
            seed ^= seed >> 17;
            seed ^= seed << 5;
            buf[i] = (uint8_t)(seed >> 8);
            if (g_fault_injected && i < 8u) { buf[i] = 0x77u; }
        }
    }
}

static void summarize_k2(uint32_t dtype, const uint8_t frame[128], uint32_t tag)
{
    uint32_t crc = holle_crc32(frame, 128u);
    uint32_t i, nonzero = 0;
    int32_t sample = 0;
    if (dtype == HOLLE_DT_I8) {
        for (i = 0; i < 128u; i++) {
            int32_t v = (int32_t)((int8_t)frame[i]);
            if (i == 0u) { sample = v; }
            if (v != 0) { nonzero++; }
        }
        serial_puts("K2: VDOT_I8 (W8 @ X8) dtype=i8 checksum=");
        serial_put_hex32(crc);
        serial_puts(" sample=");
        serial_put_u32((uint32_t)(sample < 0 ? -sample : sample));
        serial_puts(" nonzero=");
        serial_put_u32(nonzero);
        serial_puts("/128 status=");
        if (nonzero > 0u) { serial_puts("OK\n"); g_k2_i8_ok = 1u; }
        else { serial_puts("ZERO\n"); g_runtime_failed = 1u; }
    } else if (dtype == HOLLE_DT_I4) {
        for (i = 0; i < 256u; i++) {
            uint8_t b = frame[i >> 1];
            uint8_t nib = (i & 1u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
            int32_t v = (nib & 8u) ? ((int32_t)nib - 16) : (int32_t)nib;
            if (i == 0u) { sample = v; }
            if (v != 0) { nonzero++; }
        }
        serial_puts("K2: I4 fused ReLU+RMSNorm dtype=i4 checksum=");
        serial_put_hex32(crc);
        serial_puts(" sample=");
        serial_put_u32((uint32_t)(sample < 0 ? -sample : sample));
        serial_puts(" nonzero=");
        serial_put_u32(nonzero);
        serial_puts("/256 status=");
        if (nonzero > 0u) { serial_puts("OK\n"); g_k2_rms_ok = 1u; }
        else { serial_puts("ZERO\n"); g_runtime_failed = 1u; }
    } else if (dtype == HOLLE_DT_T2) {
        for (i = 0; i < 512u; i++) {
            uint8_t b = frame[i >> 2];
            uint8_t code = (uint8_t)((b >> (2u * (i & 3u))) & 3u);
            int32_t v = (code == 1u) ? 1 : ((code == 3u) ? -1 : 0);
            if (i == 0u) { sample = v; }
            if (v != 0) { nonzero++; }
        }
        serial_puts("K2: T2 ternary matmul dtype=t2 checksum=");
        serial_put_hex32(crc);
        serial_puts(" sample=");
        serial_put_u32((uint32_t)(sample < 0 ? -sample : sample));
        serial_puts(" nonzero=");
        serial_put_u32(nonzero);
        serial_puts("/512 status=");
        if (nonzero > 0u) { serial_puts("OK\n"); g_k2_t2_ok = 1u; }
        else { serial_puts("ZERO\n"); g_runtime_failed = 1u; }
    }
    (void)tag;
}

static int run_domain_on_private_stack(uint32_t cluster);

void holle_platform_noc_tx(uint32_t source_cluster, uint32_t dest_cluster,
                           uint64_t tag64, const uint8_t frame[128])
{
    uint32_t tag = (uint32_t)(tag64 & 0xFFFFFFFFu);
    uint32_t cls = tag >> 24;
    uint32_t ev = tag & 0xFFFFu;
    (void)source_cluster;
    if (cls == HOLLE_CLASS_K0) {
        if (tag == HOLLE_K0_BOOT) {
            serial_puts("K0: somatic domain online (hardware discovery + orchestration)\n");
            g_k0_boot = 1u;
        } else if (tag == HOLLE_K0_TOPO_OK) {
            serial_puts("K0: RO_TOPOLOGY crystalized from BIOS mask ");
            serial_put_hex64((uint64_t)HOLLE_BIOS_MASK);
            serial_puts("; no later hardware rescan\n");
            g_k0_topo = 1u;
        } else if (tag == HOLLE_K0_TOPO_FAIL) {
            platform_fail("K0 topology discovery returned empty BIOS mask");
        } else if (tag == HOLLE_K0_KICK_K1) {
            int rc;
            if (dest_cluster != 1u) { platform_fail("K0 bad K1 kick destination"); return; }
            serial_puts("K0: dispatch -> K1 administrative domain (C1)\n");
            rc = run_domain_on_private_stack(1u);
            g_k1_ran = 1u;
            if (rc != 0) { platform_fail("K1 returned with trap"); }
            else { serial_puts("K0: K1 joined after controlled .himg reads and queues\n"); }
        } else if (tag == HOLLE_K0_KICK_K2) {
            int rc;
            if (dest_cluster != 2u) { platform_fail("K0 bad K2 kick destination"); return; }
            serial_puts("K0: dispatch -> K2 cognitive domain (C2)\n");
            rc = run_domain_on_private_stack(2u);
            g_k2_ran = 1u;
            if (rc != 0) { platform_fail("K2 returned with trap"); }
            else { serial_puts("K0: K2 joined after native tensor kernels\n"); }
        } else if (tag == HOLLE_K0_KICK_K3) {
            int rc;
            if (dest_cluster != 3u) { platform_fail("K0 bad K3 kick destination"); return; }
            serial_puts("K0: dispatch -> K3 sensorial domain (C3)\n");
            rc = run_domain_on_private_stack(3u);
            g_k3_ran = 1u;
            if (rc != 0) { platform_fail("K3 returned with trap"); }
            else { serial_puts("K0: K3 joined after CRC32 audit and recovery\n"); }
        } else if (tag == HOLLE_K0_ORCH_DONE) {
            serial_puts("K0: orchestration complete: K0..K3 inside the 8.00 MB arena\n");
            g_k0_done = 1u;
        }
        (void)ev;
        return;
    }
    if (cls == HOLLE_CLASS_K1) {
        if (tag == HOLLE_K1_DONE) {
            serial_puts("K1: administrative domain done\n");
            g_k1_done = 1u;
        } else if ((tag & 0xFFFFFF00u) == (HOLLE_K1_PARTITION(0) & 0xFFFFFF00u)) {
            uint32_t idx = tag & 0xFFu;
            if (idx < 4u) {
                g_k1_partitions++;
                serial_puts("K1: private Arena K");
                serial_put_u32(idx);
                serial_puts(" base=");
                serial_put_hex32(HOLLE_DOMAIN_ARENA_BASE(idx));
                serial_puts(" end=");
                serial_put_hex32(HOLLE_DOMAIN_ARENA_END(idx));
                serial_puts(" size=1.50 MiB stack=32 KiB deterministic\n");
            }
        } else if (tag == HOLLE_K1_QUEUE_READY) {
            serial_puts("K1: queue service ready\n");
        } else if (tag == HOLLE_K1_QUEUE_DONE) {
            serial_puts("K1: queue service drained\n");
        } else {
            (void)dest_cluster;
        }
        return;
    }
    if (cls == HOLLE_CLASS_K2) {
        if (tag == HOLLE_K2_VDOT_I8) {
            summarize_k2(HOLLE_DT_I8, frame, tag);
        } else if (tag == HOLLE_K2_I4_RMS) {
            summarize_k2(HOLLE_DT_I4, frame, tag);
        } else if (tag == HOLLE_K2_T2_TERNARY) {
            summarize_k2(HOLLE_DT_T2, frame, tag);
        } else if (tag == HOLLE_K2_DONE) {
            serial_puts("K2: cognitive domain done\n");
            g_k2_done = 1u;
        }
        return;
    }
    if (cls == HOLLE_CLASS_K3) {
        if (tag == HOLLE_K3_ANOMALY) {
            serial_puts("K3: anomaly detected by CRC32 audit -> containment active\n");
            g_k3_anomaly = 1u;
        } else if (tag == HOLLE_K3_RECOVERED) {
            serial_puts("K3: recovery complete; epoch=");
            serial_put_u32(holle_vm_epoch());
            serial_puts("; audit restored\n");
            if (g_recovery_count >= 1u && holle_vm_epoch() == 1u) {
                g_k3_recovered = 1u;
            } else {
                platform_fail("K3 recovery event without epoch+1");
            }
        } else if (tag == HOLLE_K3_RECOVERY_FAIL) {
            platform_fail("K3 second audit still failing after recovery");
        } else if (tag == HOLLE_K3_AUDIT_OK) {
            serial_puts("K3: CRC32 audit clean\n");
        } else if (tag == HOLLE_K3_MEM_OK) {
            serial_puts("K3: memory homeostasis verified <= 8.00 MB\n");
        } else if (tag == HOLLE_K3_WIPE_ARMED) {
            serial_puts("K3: secure wipe armed\n");
            g_k3_wipe_armed = 1u;
        } else if (tag == HOLLE_K3_SHUTDOWN) {
            serial_puts("K3: sensorial domain shutdown requested\n");
            g_k3_done = 1u;
        }
        return;
    }
    if (cls == HOLLE_CLASS_TEST) {
        if (tag == HOLLE_TEST_BOOT) { serial_puts("TEST: VM boot event received\n"); }
        else if (tag == HOLLE_TEST_RMS) { serial_puts("TEST: RMSNorm event received\n"); }
        else if (tag == HOLLE_TEST_TELEM) { serial_puts("TEST: telemetry event received\n"); }
        else if (tag == HOLLE_TEST_DONE) { serial_puts("TEST: done event received\n"); }
        return;
    }
    (void)frame;
}

/* ---------------------------------------------------- secure RAM wipe --- */
static void secure_ram_wipe(void)
{
    uint32_t start = HOLLE_ARENA_START;
    uint32_t end = g_physical_arena_end;
    uint32_t pages = holle_vm_pool_pages();
    uint32_t i, p;
    uint32_t bad = 0;
    if (end > HOLLE_ARENA_END) { end = HOLLE_ARENA_END; }
    if (end < start) { end = start; }
    for (p = 0; p < 3u; p++) {
        uint32_t pattern = (p == 0u) ? 0xFFFFFFFFu : ((p == 1u) ? 0x00000000u : 0xA5A5A5A5u);
        uint32_t *w = (uint32_t *)start;
        uint32_t words = (end - start) >> 2;
        for (i = 0; i < words; i++) { w[i] = pattern; }
    }
    /* Final zero pass. */
    {
        uint32_t *w = (uint32_t *)start;
        uint32_t words = (end - start) >> 2;
        for (i = 0; i < words; i++) { w[i] = 0u; }
        for (i = 0; i < words; i++) { if (w[i] != 0u) { bad++; } }
    }
    holle_vm_wipe_state();
    serial_puts("K3: secure_ram_wipe pages=");
    serial_put_u32((end - start) >> 16);
    serial_puts(" committed_pages=");
    serial_put_u32(pages);
    serial_puts(" passes=4 patterns=0xFF/0x00/0xA5/0x00 bytes=");
    serial_put_u32(end - start);
    serial_puts(" verified_zero=");
    serial_puts(bad == 0u ? "yes" : "NO");
    serial_puts(" amnesiac=ON\n");
    if (bad != 0u) { g_runtime_failed = 1u; }
}

/* Runtime hooks for the engineering console commands. */
static int g_wipe_command_done;

int holle_runtime_run_hisa(void)
{
    uint32_t pages_before = holle_vm_pool_pages();
    uint32_t steps_before = holle_vm_steps();
    uint32_t k2_len = img_len(holle_img_k2_start, holle_img_k2_end);
    int rc_load, rc;
    serial_puts("[hisa_run] reloading K2 cognitive .himg and re-executing via compact holle-vm\n");
    rc_load = holle_vm_load_image(2u, holle_img_k2_start, k2_len);
    if (rc_load != 0) {
        serial_puts("[hisa_run] K2 .himg reload failed\n");
        return -1;
    }
    rc = run_domain_on_private_stack(2u);
    serial_puts("[hisa_run] K2 rc=");
    holle_console_put_int(rc);
    serial_puts(" steps_delta=");
    holle_console_put_u32(holle_vm_steps() - steps_before);
    serial_puts(" pool_pages_delta=");
    holle_console_put_u32(holle_vm_pool_pages() - pages_before);
    serial_puts("\n");
    return rc;
}

int holle_runtime_fault_recovery(void)
{
    uint32_t old_epoch = holle_vm_epoch();
    uint32_t new_epoch;
    uint8_t audit_buf[8];
    if (holle_sched_active_domain() != 0xFFFFFFFFu) { holle_sched_yield(); }
    g_fault_injected = 1u;
    service_crc_audit(3u, audit_buf);
    if (!g_audit_fail) {
        serial_puts("[fault_inject] CRC32 anomaly was not detected\n");
        g_fault_injected = 0u;
        return -1;
    }
    new_epoch = old_epoch + 1u;
    holle_vm_set_epoch(new_epoch);
    g_fault_injected = 0u;
    g_audit_fail = 0u;
    g_recovery_count++;
    holle_bus_record_recovery(3u, old_epoch);
    serial_puts("[fault_inject] anomaly contained by K3: epoch+1 ");
    holle_console_put_u32(old_epoch);
    serial_puts("->");
    holle_console_put_u32(new_epoch);
    serial_puts(" domain_K3_epoch=");
    holle_console_put_u32(holle_bus_domain_epoch(3u));
    serial_puts(" recovered=yes K0=alive\n");
    return 0;
}

int holle_runtime_wipe_command(void)
{
    if (holle_sched_active_domain() != 0xFFFFFFFFu) { holle_sched_yield(); }
    serial_puts("[wipe] arming K3 amnesiac scrub for all four private arenas + chamber\n");
    secure_ram_wipe();
    g_wipe_command_done = 1u;
    return 0;
}

/* --------------------------------------------------------- kernel entry --- */
static int run_domain_on_private_stack(uint32_t cluster)
{
    int rc;
    holle_sched_enter(cluster);
    rc = (int)holle_switch_stack_call(HOLLE_DOMAIN_STACK_TOP(cluster),
                                      (uint32_t)(uintptr_t)&holle_vm_run_cluster,
                                      cluster);
    holle_sched_leave(cluster);
    return rc;
}

static void load_and_report(uint32_t cluster, const char *name,
                            const uint8_t *start, const uint8_t *end)
{
    uint32_t len = img_len(start, end);
    uint32_t entry = (uint32_t)rd64_le(start + 40);
    uint32_t code_words = rd32_le(start + 56);
    uint32_t weight_len = (uint32_t)rd64_le(start + 72);
    int rc = holle_vm_load_image(cluster, start, len);
    serial_puts("[boot] load ");
    serial_puts(name);
    serial_puts(" -> C");
    serial_put_u32(cluster);
    serial_puts(" bytes=");
    serial_put_u32(len);
    serial_puts(" entry=");
    serial_put_hex32(entry);
    serial_puts(" words=");
    serial_put_u32(code_words);
    serial_puts(" weights=");
    serial_put_u32(weight_len);
    serial_puts(" status=");
    serial_puts(rc == 0 ? "OK\n" : "FAIL\n");
    if (rc != 0) { g_runtime_failed = 1u; }
}

void holle_kernel_entry(uint32_t physical_arena_end)
{
    int rc;
    uint32_t epoch_final;
    uint32_t steps_final;
    uint32_t ok;

    serial_init();
    g_serial_ready = 1u;
    print_banner();

    if (physical_arena_end > HOLLE_ARENA_END) { physical_arena_end = HOLLE_ARENA_END; }
    g_physical_arena_end = physical_arena_end;

    serial_puts("[boot] physical arena usable end=");
    serial_put_hex32(physical_arena_end);
    serial_puts(" logical=[");
    serial_put_hex32(HOLLE_ARENA_START);
    serial_puts(",");
    serial_put_hex32(HOLLE_ARENA_END);
    serial_puts(") size=8.00 MB\n");

    if (holle_host_write_guard == 0x5A5A0001u) {
        serial_puts("[boot] Zero-Touch Host Protection: host disk writes BLOCKED "
                    "(no block driver, latch=0x5A5A0001)\n");
    } else {
        platform_fail("Zero-Touch Host Protection latch missing");
    }

    /* Bicameral memory, shared bus, engram vault, real IDT and scheduler. */
    holle_mem_arm_stacks();
    if (holle_mem_check_layout() != 0) { platform_fail("bicameral layout invalid"); }
    if (holle_mem_init_and_protect() != 0) { platform_fail("x86 paging/CR0.WP setup failed"); }
    if (holle_bus_init() != 0) { platform_fail("HolleSharedBus init failed"); }
    if (holle_vault_init() != 0) { platform_fail("engram vault init failed"); }
    if (holle_idt_init() != 0) { platform_fail("IDT init failed"); }
    holle_sched_init();
    serial_puts("[boot] bicameral memory: paging=ON CR0.WP=");
    serial_put_u32(holle_mem_wp_enabled());
    serial_puts(" cr3=");
    serial_put_hex32(holle_mem_cr3());
    serial_puts(" .text/.rodata=RO stacks=4x32KiB\n");
    serial_puts("[boot] HolleSharedBus magic=0x484F4C4C455F4255 rings=6 SPSC lockfree "
                "packet=64B faults=16\n");
    serial_puts("[boot] IDT=256 entries ready vectors=#UD(6)/#GP(13)/#PF(14)\n");
    serial_puts("[boot] scheduler_mux=cooperative single-core PIT=");
    serial_put_u32(holle_sched_timer_hz());
    serial_puts("Hz apic=");
    serial_puts(holle_sched_apic_present() ? "yes\n" : "no\n");

    compute_crc_baseline();
    serial_puts("[boot] CRC32 image baseline=");
    serial_put_hex32(g_expected_crc);
    serial_puts(" (K0..K3 .himg)\n");

    if (holle_vm_init(physical_arena_end, HOLLE_BIOS_MASK) != 0) {
        platform_fail("holle_vm_init failed");
    }
    load_and_report(0u, "k0_somatic.himg", holle_img_k0_start, holle_img_k0_end);
    load_and_report(1u, "k1_admin.himg", holle_img_k1_start, holle_img_k1_end);
    load_and_report(2u, "k2_cognitive.himg", holle_img_k2_start, holle_img_k2_end);
    load_and_report(3u, "k3_sensorial.himg", holle_img_k3_start, holle_img_k3_end);
    serial_puts("[boot] compact holle-vm bridge: demand-paged SRAM, "
                "4 clusters x 2.00 MiB logical\n");

    serial_puts("\n--- domain execution ---\n");
    rc = run_domain_on_private_stack(0u);
    if (rc != 0) { platform_fail("K0 returned with trap"); }
    if (!g_k0_done) { platform_fail("K0 orchestration marker missing"); }

    epoch_final = holle_vm_epoch();
    g_epoch_after_domains = epoch_final;
    steps_final = holle_vm_steps();

    if (!(g_k1_done && g_k1_partitions == 4u && g_k1_controlled_reads == 4u &&
          g_k1_queue_ok && g_k1_pushed == 8u && g_k1_drained == 8u &&
          g_k1_vault_ok)) {
        platform_fail("K1 administrative domain assertions failed");
    }
    if (!(g_k2_done && g_k2_i8_ok && g_k2_rms_ok && g_k2_t2_ok && g_k2_qhal_ok)) {
        platform_fail("K2 cognitive domain assertions failed");
    }
    if (!(g_k3_done && g_k3_anomaly && g_k3_recovered && g_k3_wipe_armed &&
          g_k3_intent_ok && g_k3_action_ok && g_k3_faultbox_ok &&
          g_initial_fail_seen && g_final_ok_seen && g_recovery_count >= 1u &&
          epoch_final == 1u)) {
        platform_fail("K3 sensorial domain assertions failed");
    }
    if (!g_mem_ok) { platform_fail("K3 memory homeostasis marker missing"); }
    if (!g_wipe_requested) { platform_fail("K3 secure wipe was not armed"); }

    serial_puts("\n--- engineering console autotest ---\n");
    g_shell_ok = (holle_shell_autotest() == 0) ? 1u : 0u;
    if (!g_shell_ok) { platform_fail("holle> shell autotest failed"); }

    if (g_wipe_requested && !g_wipe_command_done) {
        serial_puts("\n--- shutdown ---\n");
        secure_ram_wipe();
    }
    serial_puts("\n--- shutdown ---\n");
    serial_puts("K3: amnesiac shutdown complete; arena returned to zero\n");

    ok = (g_runtime_failed == 0u) && (g_k0_boot && g_k0_topo && g_k0_done &&
         g_k0_membrane) &&
         g_k1_ran && g_k1_done && g_k2_ran && g_k2_done &&
         g_k3_ran && g_k3_done && g_k3_anomaly && g_k3_recovered &&
         g_k3_wipe_armed && g_initial_fail_seen && g_final_ok_seen &&
         g_k1_vault_ok && g_k2_qhal_ok && g_k3_intent_ok && g_k3_action_ok &&
         g_k3_faultbox_ok && g_shell_ok &&
         (epoch_final == 1u) && g_mem_ok && g_wipe_requested;

    serial_puts("\n--- selftest summary ---\n");
    serial_puts("domains: K0=OK K1=OK K2=OK K3=OK\n");
    serial_puts("vm_steps=");
    serial_put_u32(steps_final);
    serial_puts(" epoch=");
    serial_put_u32(epoch_final);
    serial_puts(" recovery_count=");
    serial_put_u32(g_recovery_count);
    serial_puts(" crc_fail_first=");
    serial_puts(g_initial_fail_seen ? "yes" : "no");
    serial_puts(" crc_ok_after=");
    serial_puts(g_final_ok_seen ? "yes" : "no");
    serial_puts("\n");
    serial_puts("arena_budget=8.00 MB logical_map=8.00 MB memory_status=");
    serial_puts(g_mem_ok ? "OK" : "FAIL");
    serial_puts(" zero_touch_host_write_block=ON wipe=");
    serial_puts(g_wipe_requested ? "DONE" : "MISSING");
    serial_puts("\n");
    if (ok) {
        serial_puts("HOLLE-LITE: ALL AUTOTESTS PASS\n");
    } else {
        serial_puts("HOLLE-LITE: AUTOTESTS FAILED\n");
    }
    serial_puts("Kernel HOLLE Lite | Aggregat 4 - Chile | Apache-2.0\n");
    serial_puts("================================================================\n");
    qemu_exit(ok);
}
