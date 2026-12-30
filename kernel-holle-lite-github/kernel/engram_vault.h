/* Kernel HOLLE Lite - bicameral engram vault (double-buffered 4 KiB pages)
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#ifndef HOLLE_ENGRAM_VAULT_H
#define HOLLE_ENGRAM_VAULT_H

#include <stdint.h>

#define ENGRAM_PAGE_BYTES       4096u
#define ENGRAM_SIGNATURE_LEN    20u
#define ENGRAM_VECTOR_LEN       32u
#define ENGRAM_PAYLOAD_BYTES    4032u
#define ENGRAM_CRC32Q_POLY      0x814141ABu
#define ENGRAM_VAULT_MAGIC      0x484F4C4C45564C54ULL /* "HOLLEVLT" */

/* Full public signature constant is KERNEL_HOLLE_ENGRAME_. Its first 20
 * bytes occupy the on-page signature field; the remaining byte is the
 * implicit record separator, keeping EngramPage at exactly 4096 bytes:
 * 20 signature + 32 INT8 vector + 8 hash64 + 4 CRC32Q + 4032 payload. */
#define ENGRAM_SIGNATURE        "KERNEL_HOLLE_ENGRAME_"

typedef struct __attribute__((packed)) {
    char signature[ENGRAM_SIGNATURE_LEN];
    int8_t vector[ENGRAM_VECTOR_LEN];
    uint64_t hash64;
    uint32_t crc32q;
    uint8_t payload[ENGRAM_PAYLOAD_BYTES];
} EngramPage;

_Static_assert(sizeof(EngramPage) == ENGRAM_PAGE_BYTES,
               "EngramPage must be exactly 4096 bytes");

typedef struct __attribute__((aligned(64))) {
    uint64_t magic;
    uint32_t active_slot;
    uint32_t tx_seq;
    uint64_t writes;
    uint64_t commits;
    uint64_t searches;
    uint64_t crc_rejects;
    uint32_t last_slot;
    uint32_t reserved;
    EngramPage slots[2]; /* Slot A = 0, Slot B = 1 */
} EngramVault;

typedef struct {
    uint32_t active_slot;
    uint32_t tx_seq;
    uint32_t crc_ok_a;
    uint32_t crc_ok_b;
    uint32_t hash_ok_a;
    uint32_t hash_ok_b;
    uint32_t crc32q_a;
    uint32_t crc32q_b;
    uint64_t hash64_a;
    uint64_t hash64_b;
    int32_t dot_to_a;
    int32_t dot_to_b;
    uint32_t search_slot;
} EngramVaultStatus;

int  holle_vault_init(void);
int  holle_vault_write_transaction(const int8_t vector[ENGRAM_VECTOR_LEN],
                                   const uint8_t *payload, uint32_t payload_len,
                                   uint8_t fill_seed);
int  holle_vault_verify_slot(uint32_t slot);
int  holle_vault_active_slot(void);
uint32_t holle_vault_tx_seq(void);

uint32_t holle_engram_crc32q(const void *data, uint32_t len);
uint64_t holle_engram_hash64(const void *data, uint32_t len);
int32_t  cognitive_dot_product_int8(const int8_t *a, const int8_t *b, uint32_t n);
int  holle_vault_search(const int8_t query[ENGRAM_VECTOR_LEN],
                        uint32_t *slot_out, int32_t *score_out);
int  holle_vault_self_test(EngramVaultStatus *status);
int  holle_vault_corrupt_test(void);

#endif /* HOLLE_ENGRAM_VAULT_H */
