/* Kernel HOLLE Lite - HolleSharedBus lock-free implementation
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#include "holle_bus.h"
#include "mem_bicameral.h"

static HolleSharedBus *bus_ptr(void)
{
    return (HolleSharedBus *)(uintptr_t)HOLLE_BUS_PHYS;
}

static uint32_t ld_acquire_u32(const uint32_t *p)
{
    return __atomic_load_n(p, __ATOMIC_ACQUIRE);
}

static void st_release_u32(uint32_t *p, uint32_t v)
{
    __atomic_store_n(p, v, __ATOMIC_RELEASE);
}

static void bus_compiler_barrier(void)
{
    __asm__ volatile ("" : : : "memory");
}

HolleSharedBus *holle_bus_get(void)
{
    return bus_ptr();
}

int holle_bus_valid(void)
{
    HolleSharedBus *b = bus_ptr();
    return (b->magic == HOLLE_BUS_MAGIC && b->version == HOLLE_BUS_VERSION &&
            b->ring_count == HOLLE_BUS_RINGS) ? 1 : 0;
}

uint32_t holle_bus_ring_count(void) { return HOLLE_BUS_RINGS; }

int holle_bus_init(void)
{
    HolleSharedBus *b = bus_ptr();
    uint32_t i;
    uint8_t *raw = (uint8_t *)b;
    if (!holle_mem_chamber_contains(HOLLE_BUS_PHYS,
                                    (uint32_t)sizeof(HolleSharedBus))) {
        return -1;
    }
    if (sizeof(HolleSharedBus) > HOLLE_BUS_REGION_BYTES) { return -1; }
    for (i = 0; i < (uint32_t)sizeof(HolleSharedBus); i++) { raw[i] = 0; }
    b->magic = HOLLE_BUS_MAGIC;
    b->version = HOLLE_BUS_VERSION;
    b->ring_count = HOLLE_BUS_RINGS;
    b->fault_count = HOLLE_FAULT_RECORDS;
    b->fault_next = 0;
    for (i = 0; i < HOLLE_BUS_RINGS; i++) {
        b->rings[i].head = 0;
        b->rings[i].tail = 0;
    }
    for (i = 0; i < 4u; i++) { b->domain_epochs[i] = 0u; }
    bus_compiler_barrier();
    return 0;
}

uint32_t holle_bus_ring_used(uint32_t ring)
{
    HolleSharedBus *b = bus_ptr();
    uint32_t head, tail;
    if (ring >= HOLLE_BUS_RINGS) { return 0; }
    head = ld_acquire_u32(&b->rings[ring].head);
    tail = ld_acquire_u32(&b->rings[ring].tail);
    return (tail + HOLLE_RING_SLOTS - head) % HOLLE_RING_SLOTS;
}

uint32_t holle_bus_pending_packets(uint32_t ring)
{
    return holle_bus_ring_used(ring);
}

/* Single-producer push: only the producer updates tail. */
int holle_bus_push(uint32_t ring, const HollePacket64 *pkt)
{
    HolleSharedBus *b = bus_ptr();
    HolleSpscRing *r;
    uint32_t tail, next, head;
    uint32_t i;
    const uint8_t *src;
    uint8_t *dst;
    if (!holle_bus_valid() || ring >= HOLLE_BUS_RINGS || pkt == 0) { return -1; }
    r = &b->rings[ring];
    tail = ld_acquire_u32(&r->tail);
    next = (tail + 1u) % HOLLE_RING_SLOTS;
    head = ld_acquire_u32(&r->head);
    if (next == head) {
        b->ring_overflows++;
        return -1;
    }
    src = (const uint8_t *)pkt;
    dst = (uint8_t *)&r->slots[tail];
    for (i = 0; i < sizeof(HollePacket64); i++) { dst[i] = src[i]; }
    bus_compiler_barrier();
    st_release_u32(&r->tail, next);
    b->packets_pushed++;
    if ((pkt->flags & HOLLE_PKT_F_HISA_BURST) != 0u) { b->hisa_bursts++; }
    return 0;
}

/* Single-consumer pop: only the consumer updates head. */
int holle_bus_pop(uint32_t ring, HollePacket64 *pkt)
{
    HolleSharedBus *b = bus_ptr();
    HolleSpscRing *r;
    uint32_t head, next, tail;
    uint32_t i;
    const uint8_t *src;
    uint8_t *dst;
    if (!holle_bus_valid() || ring >= HOLLE_BUS_RINGS || pkt == 0) { return -1; }
    r = &b->rings[ring];
    head = ld_acquire_u32(&r->head);
    tail = ld_acquire_u32(&r->tail);
    if (head == tail) {
        b->spsc_empty++;
        return -1;
    }
    src = (const uint8_t *)&r->slots[head];
    dst = (uint8_t *)pkt;
    for (i = 0; i < sizeof(HollePacket64); i++) { dst[i] = src[i]; }
    bus_compiler_barrier();
    next = (head + 1u) % HOLLE_RING_SLOTS;
    st_release_u32(&r->head, next);
    b->packets_popped++;
    return 0;
}

static void finish_packet_crc(HollePacket64 *pkt)
{
    const uint8_t *raw = (const uint8_t *)pkt;
    uint32_t c = 0xFFFFFFFFu;
    uint32_t i, k;
    for (i = 0; i < 60u; i++) {
        c ^= raw[i];
        for (k = 0; k < 8u; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
    }
    pkt->crc32 = c ^ 0xFFFFFFFFu;
}

static uint32_t finish_packet_crc_check(const HollePacket64 *pkt)
{
    const uint8_t *raw = (const uint8_t *)pkt;
    uint32_t c = 0xFFFFFFFFu;
    uint32_t i, k;
    for (i = 0; i < 60u; i++) {
        c ^= raw[i];
        for (k = 0; k < 8u; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
    }
    return c ^ 0xFFFFFFFFu;
}

void holle_bus_make_payload_packet(HollePacket64 *pkt, uint32_t seq,
                                   uint8_t src, uint8_t dst, uint32_t epoch,
                                   uint8_t variant)
{
    uint32_t i;
    uint8_t *raw = (uint8_t *)pkt;
    if (pkt == 0) { return; }
    for (i = 0; i < sizeof(*pkt); i++) { raw[i] = 0; }
    pkt->magic = HOLLE_PACKET_MAGIC;
    pkt->version = HOLLE_PACKET_VERSION;
    pkt->src = src;
    pkt->dst = dst;
    pkt->seq = seq;
    pkt->len = 36u;
    pkt->epoch = epoch;
    pkt->flags = HOLLE_PKT_F_PAYLOAD;
    for (i = 0; i < 36u; i++) {
        pkt->payload[i] = (uint8_t)((seq * 17u + i * 7u + 3u + variant * 29u) & 0xFFu);
    }
    pkt->crc32 = 0;
    finish_packet_crc(pkt);
}

void holle_bus_make_hisa_burst(HollePacket64 *pkt, uint32_t seq,
                               uint8_t src, uint8_t dst, uint32_t epoch,
                               const uint64_t *words, uint32_t word_count)
{
    uint32_t i, j;
    uint8_t *raw = (uint8_t *)pkt;
    if (pkt == 0 || words == 0 || word_count == 0u) { return; }
    if (word_count > HOLLE_HISA_BURST_MAX) { word_count = HOLLE_HISA_BURST_MAX; }
    for (i = 0; i < sizeof(*pkt); i++) { raw[i] = 0; }
    pkt->magic = HOLLE_PACKET_MAGIC;
    pkt->version = HOLLE_PACKET_VERSION;
    pkt->src = src;
    pkt->dst = dst;
    pkt->seq = seq;
    pkt->len = (uint32_t)(1u + word_count * 8u);
    pkt->epoch = epoch;
    pkt->flags = HOLLE_PKT_F_HISA_BURST;
    pkt->payload[0] = (uint8_t)word_count;
    for (i = 0; i < word_count; i++) {
        for (j = 0; j < 8u; j++) {
            pkt->payload[1u + i * 8u + j] = (uint8_t)(words[i] >> (8u * j));
        }
    }
    pkt->crc32 = 0;
    finish_packet_crc(pkt);
}

int holle_bus_packet_valid(const HollePacket64 *pkt)
{
    uint32_t computed;
    if (pkt == 0) { return 0; }
    if (pkt->magic != HOLLE_PACKET_MAGIC) { return 0; }
    if (pkt->version != HOLLE_PACKET_VERSION) { return 0; }
    if (pkt->src >= 4u || pkt->dst >= 4u) { return 0; }
    if (pkt->len > 36u) { return 0; }
    computed = finish_packet_crc_check(pkt);
    return computed == pkt->crc32;
}

int holle_bus_hisa_extract(const HollePacket64 *pkt,
                           uint64_t words[HOLLE_HISA_BURST_MAX],
                           uint32_t *word_count)
{
    uint32_t count, i, j;
    if (pkt == 0 || words == 0 || word_count == 0) { return -1; }
    if (!holle_bus_packet_valid(pkt)) { return -1; }
    if ((pkt->flags & HOLLE_PKT_F_HISA_BURST) == 0u) { return -1; }
    count = pkt->payload[0];
    if (count == 0u || count > HOLLE_HISA_BURST_MAX) { return -1; }
    if (pkt->len != 1u + count * 8u) { return -1; }
    for (i = 0; i < count; i++) {
        uint64_t v = 0;
        for (j = 0; j < 8u; j++) {
            v |= (uint64_t)pkt->payload[1u + i * 8u + j] << (8u * j);
        }
        words[i] = v;
    }
    *word_count = count;
    return 0;
}

static void fault_store(uint32_t domain, uint32_t vector, uint32_t error,
                        uint32_t pc, uint32_t cr2, uint32_t old_epoch,
                        uint32_t new_epoch)
{
    HolleSharedBus *b = bus_ptr();
    uint32_t slot = b->fault_next % HOLLE_FAULT_RECORDS;
    FaultRecord *f = &b->faults[slot];
    f->valid = 1u;
    f->domain = domain;
    f->vector = vector;
    f->error = error;
    f->pc = pc;
    f->cr2 = cr2;
    f->old_epoch = old_epoch;
    f->new_epoch = new_epoch;
    b->fault_next++;
}

uint32_t holle_bus_epoch_advance(uint32_t domain)
{
    HolleSharedBus *b = bus_ptr();
    uint32_t old_epoch, new_epoch;
    if (domain >= 4u) { return 0; }
    old_epoch = b->domain_epochs[domain];
    new_epoch = old_epoch + 1u;
    st_release_u32(&b->domain_epochs[domain], new_epoch);
    return new_epoch;
}

uint32_t holle_bus_domain_epoch(uint32_t domain)
{
    HolleSharedBus *b = bus_ptr();
    if (domain >= 4u) { return 0; }
    return ld_acquire_u32(&b->domain_epochs[domain]);
}

void holle_bus_record_fault(uint32_t domain, uint32_t vector, uint32_t error,
                            uint32_t pc, uint32_t cr2)
{
    uint32_t old_epoch = (domain < 4u) ? holle_bus_domain_epoch(domain) : 0u;
    uint32_t new_epoch = (domain < 4u) ? holle_bus_epoch_advance(domain) : 0u;
    fault_store(domain, vector, error, pc, cr2, old_epoch, new_epoch);
}

void holle_bus_record_recovery(uint32_t domain, uint32_t old_epoch)
{
    uint32_t new_epoch = (domain < 4u) ? holle_bus_epoch_advance(domain)
                                       : (old_epoch + 1u);
    /* Recovery entry uses vector 0 as a software-containment marker. */
    fault_store(domain, 0u, 0x52454356u, 0u, 0u, old_epoch, new_epoch);
}

uint32_t holle_bus_fault_total(void)
{
    return bus_ptr()->fault_next;
}

const FaultRecord *holle_bus_fault_at(uint32_t logical_index)
{
    HolleSharedBus *b = bus_ptr();
    uint32_t total = b->fault_next;
    if (logical_index >= total || logical_index >= HOLLE_FAULT_RECORDS) { return 0; }
    /* Logical order is preserved while total <= capacity; afterwards only
     * the newest HOLLE_FAULT_RECORDS entries remain addressable. */
    if (total <= HOLLE_FAULT_RECORDS) {
        return &b->faults[logical_index];
    }
    return &b->faults[(b->fault_next - HOLLE_FAULT_RECORDS + logical_index) %
                      HOLLE_FAULT_RECORDS];
}
