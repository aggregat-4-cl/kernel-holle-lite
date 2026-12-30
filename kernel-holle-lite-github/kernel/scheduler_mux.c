/* Kernel HOLLE Lite - single-core deterministic scheduler multiplexer
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#include "scheduler_mux.h"
#include "console.h"

#define PIC1_CMD        0x20u
#define PIC1_DATA       0x21u
#define PIC2_CMD        0xA0u
#define PIC2_DATA       0xA1u
#define PIT_CH0         0x40u
#define PIT_CMD         0x43u
#define TIMER_HZ        100u
#define PIT_DIVISOR     (1193182u / TIMER_HZ)

static volatile uint64_t g_pit_ticks;
static uint64_t g_slices[HOLLE_SCHED_DOMAINS];
static uint32_t g_switch_count;
static uint32_t g_active = 0xFFFFFFFFu;
static uint32_t g_prev_stack[16];
static uint32_t g_depth;
static int g_apic_present;
static uint32_t g_initialized;

static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline void irq_save(uint32_t *flags)
{
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(*flags) : : "memory");
}

static inline void irq_restore(uint32_t flags)
{
    __asm__ volatile ("pushl %0; popfl" : : "r"(flags) : "memory", "cc");
}

static void pic_remap(void)
{
    outb(PIC1_CMD, 0x11); outb(PIC1_DATA, 0x20); /* master -> 0x20 */
    outb(PIC1_DATA, 0x04); outb(PIC1_DATA, 0x01);
    outb(PIC2_CMD, 0x11); outb(PIC2_DATA, 0x28); /* slave  -> 0x28 */
    outb(PIC2_DATA, 0x02); outb(PIC2_DATA, 0x01);
    outb(PIC1_DATA, 0xFE); /* unmask only IRQ0 (PIT) */
    outb(PIC2_DATA, 0xFF);
}

static void pit_program(void)
{
    uint32_t div = PIT_DIVISOR;
    outb(PIT_CMD, 0x36);
    outb(PIT_CH0, (uint8_t)(div & 0xFFu));
    outb(PIT_CH0, (uint8_t)((div >> 8) & 0xFFu));
}

static int detect_apic_cpuid(void)
{
    uint32_t a = 1u, b, c, d;
    __asm__ volatile ("cpuid" : "+a"(a), "=b"(b), "=c"(c), "=d"(d));
    (void)b; (void)c;
    return ((d >> 9) & 1u) ? 1 : 0;
}

void holle_pit_irq_dispatch(void)
{
    g_pit_ticks++;
    outb(PIC1_CMD, 0x20); /* EOI */
}

void holle_sched_init(void)
{
    uint32_t i, flags;
    irq_save(&flags);
    g_pit_ticks = 0;
    g_switch_count = 0;
    g_active = 0xFFFFFFFFu;
    g_depth = 0;
    for (i = 0; i < HOLLE_SCHED_DOMAINS; i++) { g_slices[i] = 0; }
    g_apic_present = detect_apic_cpuid();
    pic_remap();
    pit_program();
    g_initialized = 1;
    irq_restore(flags);
    __asm__ volatile ("sti");
}

uint64_t holle_sched_ticks(void)
{
    uint64_t t;
    uint32_t flags;
    irq_save(&flags);
    t = g_pit_ticks;
    irq_restore(flags);
    return t;
}

void holle_sched_enter(uint32_t domain)
{
    uint32_t flags, prev;
    uint64_t tick;
    domain &= 3u;
    irq_save(&flags);
    prev = g_active;
    if (g_depth < 16u) {
        g_prev_stack[g_depth] = prev;
        g_depth++;
    }
    g_active = domain;
    g_slices[domain]++;
    g_switch_count++;
    tick = g_pit_ticks;
    irq_restore(flags);

    holle_console_puts("[sched] switch K");
    if (prev == 0xFFFFFFFFu) { holle_console_puts("idle"); }
    else { holle_console_put_u32(prev); }
    holle_console_puts(" -> K");
    holle_console_put_u32(domain);
    holle_console_puts(" tick=");
    holle_console_put_u32((uint32_t)tick);
    holle_console_puts(" quantum=");
    holle_console_put_u32(HOLLE_SCHED_QUANTUM);
    holle_console_puts(" lock=free\n");
}

void holle_sched_leave(uint32_t domain)
{
    uint32_t flags;
    (void)domain;
    irq_save(&flags);
    if (g_depth > 0u) {
        g_depth--;
        g_active = g_prev_stack[g_depth];
    } else {
        g_active = 0xFFFFFFFFu;
    }
    irq_restore(flags);
}

void holle_sched_yield(void)
{
    /* Cooperative single-core yield point: PIT tick is the time reference
     * and no spinlock is taken. */
    uint32_t flags;
    irq_save(&flags);
    g_switch_count++;
    irq_restore(flags);
}

uint32_t holle_sched_switches(void) { return g_switch_count; }
uint32_t holle_sched_slices(uint32_t domain)
{
    return domain < HOLLE_SCHED_DOMAINS ? (uint32_t)g_slices[domain] : 0u;
}
uint32_t holle_sched_timer_hz(void) { return TIMER_HZ; }
int holle_sched_apic_present(void) { return g_apic_present; }
uint32_t holle_sched_active_domain(void) { return g_active; }
