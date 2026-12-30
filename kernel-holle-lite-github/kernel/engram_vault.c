/* Kernel HOLLE Lite - bicameral engram vault implementation
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * The vault lives in the shared External Chamber portal. Every write fills
 * the inactive Slot (A or B) completely, seals it with hash64 + CRC32Q, then
 * atomically flips active_slot. A torn write can never replace the committed
 * page. Associative lookup evaluates the INT8 dot product against both slots.
 */
#include "engram_vault.h"
#include "mem_bicameral.h"

static EngramVault *vault_ptr(void)
{
    return (EngramVault *)(uintptr_t)HOLLE_VAULT_PHYS;
}

static void vcopy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;
    for (i = 0; i < n; i++) { d[i] = s[i]; }
}

static void vzero(void *dst, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t i;
    for (i = 0; i < n; i++) { d[i] = 0; }
}

/* CRC-32Q, polynomial 0x814141AB, init 0, refin/refout false, xorout 0.
 * Standard check value for "123456789" is 0x3010BF7F. */
static uint32_t crc32q_byte(uint32_t crc, uint8_t byte)
{
    uint32_t i;
    crc ^= (uint32_t)byte << 24;
    for (i = 0; i < 8u; i++) {
        if ((crc & 0x80000000u) != 0u) {
            crc = (crc << 1) ^ ENGRAM_CRC32Q_POLY;
        } else {
            crc <<= 1;
        }
    }
    return crc;
}

uint32_t holle_engram_crc32q(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0;
    uint32_t i;
    for (i = 0; i < len; i++) { crc = crc32q_byte(crc, p[i]); }
    return crc;
}

uint64_t holle_engram_hash64(const void *data, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = 0xCBF29CE484222325ULL;
    uint32_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 0x00000100000001B3ULL;
    }
    return h;
}

int32_t cognitive_dot_product_int8(const int8_t *a, const int8_t *b, uint32_t n)
{
    int32_t acc = 0;
    uint32_t i;
    for (i = 0; i < n; i++) {
        acc += (int32_t)a[i] * (int32_t)b[i];
    }
    return acc;
}

static uint32_t crc32q_page(const EngramPage *page)
{
    const uint8_t *raw = (const uint8_t *)page;
    uint32_t crc = 0;
    uint32_t i;
    /* CRC field sits at offset 60..63; treat it as four zero bytes. */
    for (i = 0; i < 60u; i++) { crc = crc32q_byte(crc, raw[i]); }
    for (i = 0; i < 4u; i++) { crc = crc32q_byte(crc, 0u); }
    for (i = 64u; i < ENGRAM_PAGE_BYTES; i++) { crc = crc32q_byte(crc, raw[i]); }
    return crc;
}

static void seal_page(EngramPage *page)
{
    uint32_t i;
    for (i = 0; i < ENGRAM_SIGNATURE_LEN; i++) {
        page->signature[i] = ENGRAM_SIGNATURE[i];
    }
    page->hash64 = holle_engram_hash64(page->payload, ENGRAM_PAYLOAD_BYTES);
    page->crc32q = 0;
    page->crc32q = crc32q_page(page);
}

static int signature_valid(const EngramPage *page)
{
    uint32_t i;
    for (i = 0; i < ENGRAM_SIGNATURE_LEN; i++) {
        if (page->signature[i] != ENGRAM_SIGNATURE[i]) { return 0; }
    }
    return 1;
}

int holle_vault_init(void)
{
    EngramVault *v = vault_ptr();
    uint8_t *raw = (uint8_t *)v;
    uint32_t i;
    if (!holle_mem_chamber_contains(HOLLE_VAULT_PHYS,
                                    (uint32_t)sizeof(EngramVault))) {
        return -1;
    }
    if ((HOLLE_VAULT_PHYS & 63u) != 0u) { return -1; }
    for (i = 0; i < (uint32_t)sizeof(EngramVault); i++) { raw[i] = 0; }
    v->magic = ENGRAM_VAULT_MAGIC;
    v->active_slot = 0xFFFFFFFFu; /* empty until first transaction commits */
    v->tx_seq = 0;
    return 0;
}

int holle_vault_verify_slot(uint32_t slot)
{
    EngramVault *v = vault_ptr();
    EngramPage *page;
    uint32_t expected;
    uint64_t hash;
    if (slot > 1u) { return 0; }
    page = &v->slots[slot];
    if (!signature_valid(page)) { return 0; }
    expected = crc32q_page(page);
    if (expected != page->crc32q) { return 0; }
    hash = holle_engram_hash64(page->payload, ENGRAM_PAYLOAD_BYTES);
    return hash == page->hash64;
}

int holle_vault_write_transaction(const int8_t vector[ENGRAM_VECTOR_LEN],
                                  const uint8_t *payload, uint32_t payload_len,
                                  uint8_t fill_seed)
{
    EngramVault *v = vault_ptr();
    uint32_t active, target, i;
    EngramPage *page;
    if (v->magic != ENGRAM_VAULT_MAGIC || vector == 0) { return -1; }
    if (payload_len > ENGRAM_PAYLOAD_BYTES) { return -1; }
    active = v->active_slot;
    target = (active == 0u) ? 1u : 0u; /* alternate A/B transactionally */
    page = &v->slots[target];
    vzero(page, ENGRAM_PAGE_BYTES);
    vcopy(page->vector, vector, ENGRAM_VECTOR_LEN);
    for (i = 0; i < ENGRAM_PAYLOAD_BYTES; i++) {
        if (payload != 0 && i < payload_len) {
            page->payload[i] = payload[i];
        } else {
            page->payload[i] = (uint8_t)((i * 13u + fill_seed * 29u + 7u) & 0xFFu);
        }
    }
    seal_page(page);
    v->writes++;
    if (!holle_vault_verify_slot(target)) { return -1; }
    v->active_slot = target;
    v->tx_seq++;
    v->commits++;
    v->last_slot = target;
    return (int)target;
}

int holle_vault_active_slot(void) { return (int)vault_ptr()->active_slot; }
uint32_t holle_vault_tx_seq(void) { return vault_ptr()->tx_seq; }

int holle_vault_search(const int8_t query[ENGRAM_VECTOR_LEN],
                       uint32_t *slot_out, int32_t *score_out)
{
    EngramVault *v = vault_ptr();
    uint32_t slot;
    int best_slot = -1;
    int32_t best_score = -2147483647;
    if (query == 0) { return -1; }
    for (slot = 0; slot < 2u; slot++) {
        int32_t score;
        if (!holle_vault_verify_slot(slot)) {
            v->crc_rejects++;
            continue;
        }
        score = cognitive_dot_product_int8(query, v->slots[slot].vector,
                                           ENGRAM_VECTOR_LEN);
        if (score > best_score) {
            best_score = score;
            best_slot = (int)slot;
        }
    }
    v->searches++;
    if (best_slot < 0) { return -1; }
    if (slot_out != 0) { *slot_out = (uint32_t)best_slot; }
    if (score_out != 0) { *score_out = best_score; }
    return best_slot;
}

static void fill_vectors(int8_t *vec, int8_t high)
{
    uint32_t i;
    for (i = 0; i < ENGRAM_VECTOR_LEN; i++) {
        int32_t v = (int32_t)high + ((int32_t)(i * 3u) % 11) - 5;
        if (v > 100) { v = 100; }
        if (v < -100) { v = -100; }
        vec[i] = (int8_t)v;
    }
}

int holle_vault_self_test(EngramVaultStatus *status)
{
    EngramVault *v = vault_ptr();
    int8_t vec_a[ENGRAM_VECTOR_LEN], vec_b[ENGRAM_VECTOR_LEN];
    int8_t query_a[ENGRAM_VECTOR_LEN], query_b[ENGRAM_VECTOR_LEN];
    uint32_t slot;
    int32_t score, score_a = 0, score_b = 0;
    int rc_a, rc_b;
    uint32_t i;

    if (holle_vault_init() != 0) { return -1; }
    fill_vectors(vec_a, 12);
    fill_vectors(vec_b, -22);
    /* Make the two prototypes nearly orthogonal in INT8 space. */
    for (i = 0; i < ENGRAM_VECTOR_LEN; i++) {
        if ((i & 1u) == 0u) { vec_b[i] = (int8_t)(-vec_a[i] / 2); }
    }
    for (i = 0; i < ENGRAM_VECTOR_LEN; i++) {
        query_a[i] = vec_a[i];
        query_b[i] = vec_b[i];
    }
    rc_a = holle_vault_write_transaction(vec_a, (const uint8_t *)"ENGRAM-A",
                                         8u, 0x11u);
    rc_b = holle_vault_write_transaction(vec_b, (const uint8_t *)"ENGRAM-B",
                                         8u, 0x22u);
    if (rc_a < 0 || rc_b < 0) { return -1; }
    if (!holle_vault_verify_slot(0u) || !holle_vault_verify_slot(1u)) { return -1; }

    if (holle_vault_search(query_a, &slot, &score) < 0) { return -1; }
    score_a = score;
    if (slot != 0u) { return -1; }
    if (holle_vault_search(query_b, &slot, &score) < 0) { return -1; }
    score_b = score;
    if (slot != 1u) { return -1; }

    /* Torn-write containment: corrupt inactive slot, search must reject it
     * and still return the valid active slot. */
    v->slots[0].payload[17] ^= 0x5Au;
    if (holle_vault_verify_slot(0u) != 0) { return -1; }
    if (holle_vault_search(query_b, &slot, &score) != 1) { return -1; }
    if (v->crc_rejects == 0u) { return -1; }
    /* Restore Slot A with a clean transaction; active slot becomes 0. */
    if (holle_vault_write_transaction(vec_a, (const uint8_t *)"ENGRAM-A",
                                      8u, 0x11u) != 0) { return -1; }
    if (!holle_vault_verify_slot(0u) || !holle_vault_verify_slot(1u)) { return -1; }

    if (status != 0) {
        status->active_slot = v->active_slot;
        status->tx_seq = v->tx_seq;
        status->crc_ok_a = holle_vault_verify_slot(0u);
        status->crc_ok_b = holle_vault_verify_slot(1u);
        status->hash_ok_a = status->crc_ok_a;
        status->hash_ok_b = status->crc_ok_b;
        status->crc32q_a = v->slots[0].crc32q;
        status->crc32q_b = v->slots[1].crc32q;
        status->hash64_a = v->slots[0].hash64;
        status->hash64_b = v->slots[1].hash64;
        status->dot_to_a = score_a;
        status->dot_to_b = score_b;
        status->search_slot = (uint32_t)holle_vault_search(query_b, &slot,
                                                           &score);
    }
    return 0;
}

int holle_vault_corrupt_test(void)
{
    EngramVaultStatus st;
    if (holle_vault_self_test(&st) != 0) { return -1; }
    return 0;
}
