/* Kernel HOLLE Lite - IDT, hardware fault_box and domain recovery
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#ifndef HOLLE_FAULT_BOX_H
#define HOLLE_FAULT_BOX_H

#include <stdint.h>

#define HOLLE_FAULT_KIND_UD    0u
#define HOLLE_FAULT_KIND_GP    1u
#define HOLLE_FAULT_KIND_PF    2u
#define HOLLE_FAULT_KIND_RO    3u

#define HOLLE_VECTOR_UD        6u
#define HOLLE_VECTOR_GP        13u
#define HOLLE_VECTOR_PF        14u
#define HOLLE_VECTOR_PIT       32u

/* Matches the pushad + stub layout in boot/idt_faults.asm. */
typedef struct {
    uint32_t edi;
    uint32_t esi;
    uint32_t ebp;
    uint32_t esp;
    uint32_t ebx;
    uint32_t edx;
    uint32_t ecx;
    uint32_t eax;
    uint32_t vector;
    uint32_t error;
    uint32_t eip;
    uint32_t cs;
    uint32_t eflags;
} HolleCpuFrame;

extern const uint32_t holle_isr_table[32];
extern void holle_isr_default(void);
extern void holle_isr_irq0(void);
extern int  holle_fault_probe(uint32_t domain, uint32_t kind);

int  holle_idt_init(void);
int  holle_idt_ready(void);
void holle_fault_box_prepare(uint32_t domain, uint32_t kind, uint32_t resume_eip);
void holle_fault_box_dispatch(HolleCpuFrame *frame);
int  holle_fault_box_complete(void);
int  holle_fault_box_failover_test(void);
uint32_t holle_fault_box_last_pc(void);
uint32_t holle_fault_box_recoveries(void);

#endif /* HOLLE_FAULT_BOX_H */
