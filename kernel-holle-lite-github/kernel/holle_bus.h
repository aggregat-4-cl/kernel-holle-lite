/* Kernel HOLLE Lite - HolleSharedBus lock-free shared communication core
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * Six single-producer/single-consumer lock-free rings live in the shared
 * External Chamber. Ring metadata head/tail are cache-line separated to
 * avoid false sharing. The 64-byte HollePacket64 carries either an opaque
 * domain payload or an inline HISA burst (up to four 64-bit ISA words).
 */
#ifndef HOLLE_BUS_H
#define HOLLE_BUS_H

#include <stdint.h>
#include "holle_abi.h"

#define HOLLE_BUS_MAGIC          0x484F4C4C455F4255ULL /* "HOLLE_BU" */
#define HOLLE_BUS_VERSION        2u
#define HOLLE_BUS_RINGS          6u
#define HOLLE_RING_SLOTS         8u
#define HOLLE_FAULT_RECORDS      16u
#define HOLLE_HISA_BURST_MAX     4u

/* Packet flags. */
#define HOLLE_PKT_F_PAYLOAD      0x00000001u
#define HOLLE_PKT_F_HISA_BURST   0x00000002u

/* Logical link numbers carried in packet/ring metadata (ring id order). */
#define HOLLE_RING_K0_TO_K1      0u
#define HOLLE_RING_K1_TO_K2      1u
#define HOLLE_RING_K2_TO_K3      2u
#define HOLLE_RING_K3_TO_K0      3u
#define HOLLE_RING_K0_TO_K3      4u
#define HOLLE_RING_K3_TO_K1      5u

typedef struct {
    uint32_t valid;
    uint32_t domain;      /* failing secondary domain 0..3 */
    uint32_t vector;      /* CPU exception vector: 6, 13, 14 */
    uint32_t error;       /* pushed hardware error code */
    uint32_t pc;          /* faulting EIP */
    uint32_t cr2;         /* CR2 for #PF, 0 otherwise */
    uint32_t old_epoch;   /* domain epoch before containment */
    uint32_t new_epoch;   /* domain epoch after epoch + 1 */
} FaultRecord;

_Static_assert(sizeof(FaultRecord) == 32u, "FaultRecord must be 32 bytes");

/* Cache-line isolated SPSC ring: head and tail never share a line. */
typedef struct __attribute__((aligned(64))) {
    uint32_t head;
    uint32_t pad_head[15];
    uint32_t tail;
    uint32_t pad_tail[15];
    HollePacket64 slots[HOLLE_RING_SLOTS];
} HolleSpscRing;

typedef struct __attribute__((aligned(64))) {
    uint64_t magic;
    uint32_t version;
    uint32_t ring_count;
    uint32_t fault_count;
    uint32_t fault_next;
    uint64_t packets_pushed;
    uint64_t packets_popped;
    uint64_t hisa_bursts;
    uint64_t ring_overflows;
    uint64_t spsc_empty;
    uint32_t domain_epochs[4];
    uint32_t reserved0[10];
    HolleSpscRing rings[HOLLE_BUS_RINGS];
    FaultRecord faults[HOLLE_FAULT_RECORDS];
} HolleSharedBus;

#define HOLLE_BUS_ADDR ((volatile HolleSharedBus *)(uintptr_t)0x00700000u)

/* Init/query the shared bus in the External Chamber portal. */
int  holle_bus_init(void);
HolleSharedBus *holle_bus_get(void);
int  holle_bus_valid(void);
uint32_t holle_bus_ring_count(void);
uint32_t holle_bus_ring_used(uint32_t ring);
uint32_t holle_bus_pending_packets(uint32_t ring);

/* Lock-free SPSC operations; return 0 on success, -1 if full/empty. */
int  holle_bus_push(uint32_t ring, const HollePacket64 *pkt);
int  holle_bus_pop(uint32_t ring, HollePacket64 *pkt);

/* Packet construction, CRC verification and inline HISA burst support. */
void holle_bus_make_payload_packet(HollePacket64 *pkt, uint32_t seq,
                                   uint8_t src, uint8_t dst, uint32_t epoch,
                                   uint8_t variant);
void holle_bus_make_hisa_burst(HollePacket64 *pkt, uint32_t seq,
                               uint8_t src, uint8_t dst, uint32_t epoch,
                               const uint64_t *words, uint32_t word_count);
int  holle_bus_packet_valid(const HollePacket64 *pkt);
int  holle_bus_hisa_extract(const HollePacket64 *pkt,
                            uint64_t words[HOLLE_HISA_BURST_MAX],
                            uint32_t *word_count);

/* Fault records and per-domain epochs (fault_box integration). */
void holle_bus_record_fault(uint32_t domain, uint32_t vector, uint32_t error,
                            uint32_t pc, uint32_t cr2);
uint32_t holle_bus_epoch_advance(uint32_t domain);
uint32_t holle_bus_domain_epoch(uint32_t domain);
uint32_t holle_bus_fault_total(void);
const FaultRecord *holle_bus_fault_at(uint32_t logical_index);
void holle_bus_record_recovery(uint32_t domain, uint32_t old_epoch);

#endif /* HOLLE_BUS_H */
