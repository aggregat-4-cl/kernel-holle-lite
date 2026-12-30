/* Kernel HOLLE Lite - deterministic cooperative temporal multiplexer
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * Runs the four domains cooperatively on a single CPU core with PIT timer
 * ticks, explicit context boundaries and no spinlocks. Critical state is
 * protected only by short interrupt-mask sections.
 */
#ifndef HOLLE_SCHEDULER_MUX_H
#define HOLLE_SCHEDULER_MUX_H

#include <stdint.h>

#define HOLLE_SCHED_DOMAINS     4u
#define HOLLE_SCHED_QUANTUM     4u

void     holle_sched_init(void);
void     holle_sched_enter(uint32_t domain);
void     holle_sched_leave(uint32_t domain);
void     holle_sched_yield(void);
uint64_t holle_sched_ticks(void);
uint32_t holle_sched_switches(void);
uint32_t holle_sched_slices(uint32_t domain);
uint32_t holle_sched_timer_hz(void);
int      holle_sched_apic_present(void);
uint32_t holle_sched_active_domain(void);

/* Assembly PIT IRQ0 stub calls this; no C ABI arguments. */
void     holle_pit_irq_dispatch(void);

#endif /* HOLLE_SCHEDULER_MUX_H */
