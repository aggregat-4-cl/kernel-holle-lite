/* Kernel HOLLE Lite - real 256-entry IDT and hardware fault containment
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#include "fault_box.h"
#include "holle_bus.h"
#include "console.h"

typedef struct __attribute__((packed)) {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  zero;
    uint8_t  type_attr;
    uint16_t offset_high;
} IdtGate;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint32_t base;
} IdtPointer;

static IdtGate g_idt[256] __attribute__((aligned(16)));
static uint32_t g_pending_domain;
static uint32_t g_pending_kind;
static uint32_t g_pending_resume;
static uint32_t g_pending_prepared;
static uint32_t g_pending_recovered;
static uint32_t g_last_fault_pc;
static uint32_t g_recoveries;
static uint32_t g_idt_loaded;

static void gate_set(uint32_t vector, uint32_t handler, uint16_t selector,
                     uint8_t type_attr)
{
    IdtGate *g = &g_idt[vector & 0xFFu];
    g->offset_low = (uint16_t)(handler & 0xFFFFu);
    g->selector = selector;
    g->zero = 0;
    g->type_attr = type_attr;
    g->offset_high = (uint16_t)((handler >> 16) & 0xFFFFu);
}

static uint16_t read_cs(void)
{
    uint16_t cs;
    __asm__ volatile ("mov %%cs, %0" : "=r"(cs));
    return cs;
}

static uint32_t read_cr2(void)
{
    uint32_t v;
    __asm__ volatile ("mov %%cr2, %0" : "=r"(v));
    return v;
}

int holle_idt_init(void)
{
    IdtPointer ptr;
    uint16_t cs = read_cs();
    uint32_t i;
    uint32_t base = (uint32_t)(uintptr_t)&g_idt[0];
    uint8_t *raw = (uint8_t *)g_idt;
    for (i = 0; i < (uint32_t)sizeof(g_idt); i++) { raw[i] = 0; }
    for (i = 0; i < 32u; i++) {
        gate_set(i, holle_isr_table[i], cs, 0x8Eu);
    }
    gate_set(HOLLE_VECTOR_PIT, (uint32_t)(uintptr_t)holle_isr_irq0, cs, 0x8Eu);
    for (i = 33u; i < 256u; i++) {
        if (i == 0xF0u) { continue; } /* deliberate test hole -> #GP */
        gate_set(i, (uint32_t)(uintptr_t)holle_isr_default, cs, 0x8Eu);
    }
    ptr.limit = (uint16_t)(sizeof(g_idt) - 1u);
    ptr.base = base;
    __asm__ volatile ("lidt %0" : : "m"(ptr));
    g_idt_loaded = 1u;
    return 0;
}

int holle_idt_ready(void) { return (int)g_idt_loaded; }

void holle_fault_box_prepare(uint32_t domain, uint32_t kind, uint32_t resume_eip)
{
    g_pending_domain = domain & 3u;
    g_pending_kind = kind;
    g_pending_resume = resume_eip;
    g_pending_recovered = 0u;
    g_pending_prepared = 1u;
}

void holle_fault_box_dispatch(HolleCpuFrame *frame)
{
    uint32_t vector = frame->vector;
    uint32_t domain = g_pending_domain;
    uint32_t cr2 = 0u;
    uint32_t old_epoch, new_epoch;
    const char *name = "unexpected";

    if (g_pending_prepared == 0u || g_idt_loaded == 0u) {
        holle_console_puts("[fault_box] fatal unexpected exception vector=");
        holle_console_put_u32(vector);
        holle_console_puts(" eip=");
        holle_console_put_hex32(frame->eip);
        holle_console_puts("\n");
        for (;;) { __asm__ volatile ("cli; hlt"); }
    }

    if (vector == HOLLE_VECTOR_UD) { name = "#UD"; }
    else if (vector == HOLLE_VECTOR_GP) { name = "#GP"; }
    else if (vector == HOLLE_VECTOR_PF) {
        name = "#PF";
        cr2 = read_cr2();
    } else {
        holle_console_puts("[fault_box] non-recoverable vector=");
        holle_console_put_u32(vector);
        holle_console_puts("\n");
        for (;;) { __asm__ volatile ("cli; hlt"); }
    }

    old_epoch = holle_bus_domain_epoch(domain);
    holle_bus_record_fault(domain, vector, frame->error, frame->eip, cr2);
    new_epoch = holle_bus_domain_epoch(domain);
    g_last_fault_pc = frame->eip;
    g_pending_recovered = 1u;
    g_recoveries++;

    holle_console_puts("[fault_box] domain=K");
    holle_console_put_u32(domain);
    holle_console_puts(" vector=");
    holle_console_put_u32(vector);
    holle_console_puts(" ");
    holle_console_puts(name);
    holle_console_puts(" error=");
    holle_console_put_hex32(frame->error);
    holle_console_puts(" pc=");
    holle_console_put_hex32(frame->eip);
    if (vector == HOLLE_VECTOR_PF) {
        holle_console_puts(" cr2=");
        holle_console_put_hex32(cr2);
    }
    holle_console_puts(" epoch+1 ");
    holle_console_put_u32(old_epoch);
    holle_console_puts("->");
    holle_console_put_u32(new_epoch);
    holle_console_puts(" recovered=yes K0=alive\n");

    /* Recover the faulting domain without unwinding or disturbing K0. */
    frame->eip = g_pending_resume;
    g_pending_prepared = 0u;
    (void)g_pending_kind;
}

int holle_fault_box_complete(void)
{
    int ok = (int)g_pending_recovered;
    g_pending_recovered = 0u;
    return ok ? 0 : -1;
}

int holle_fault_box_failover_test(void)
{
    uint32_t e1_before = holle_bus_domain_epoch(1u);
    uint32_t e2_before = holle_bus_domain_epoch(2u);
    int rc = 0;

    if (holle_fault_probe(1u, HOLLE_FAULT_KIND_UD) != 0) { rc = -1; }
    if (holle_fault_probe(2u, HOLLE_FAULT_KIND_GP) != 0) { rc = -1; }
    if (holle_fault_probe(2u, HOLLE_FAULT_KIND_PF) != 0) { rc = -1; }
    if (holle_fault_probe(2u, HOLLE_FAULT_KIND_RO) != 0) { rc = -1; }

    if (holle_bus_domain_epoch(1u) != e1_before + 1u) { rc = -1; }
    if (holle_bus_domain_epoch(2u) != e2_before + 3u) { rc = -1; }
    holle_console_puts("[failover] K1 epoch=");
    holle_console_put_u32(holle_bus_domain_epoch(1u));
    holle_console_puts(" K2 epoch=");
    holle_console_put_u32(holle_bus_domain_epoch(2u));
    holle_console_puts(" K0=alive recoveries=");
    holle_console_put_u32(g_recoveries);
    holle_console_puts(" status=");
    holle_console_puts(rc == 0 ? "PASS\n" : "FAIL\n");
    return rc;
}

uint32_t holle_fault_box_last_pc(void) { return g_last_fault_pc; }
uint32_t holle_fault_box_recoveries(void) { return g_recoveries; }
