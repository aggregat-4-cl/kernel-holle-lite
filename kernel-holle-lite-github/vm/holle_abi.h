/* Kernel HOLLE Lite - Internal Kernel ABI
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 */
#ifndef HOLLE_ABI_H
#define HOLLE_ABI_H

#include <stdint.h>

/* Physical 8 MiB arena reserved by the Multiboot stub. */
#define HOLLE_ARENA_START       0x00100000u
#define HOLLE_ARENA_END         0x00900000u
#define HOLLE_ARENA_BYTES       (8u * 1024u * 1024u)
#define HOLLE_CLUSTER_SRAM_BYTES (2u * 1024u * 1024u)
#define HOLLE_PAGE_BYTES        0x00010000u
#define HOLLE_PACKET_BYTES      64u

/* Decision/telemetry anchors emitted by the Othila compiler. */
#define HOLLE_SRAM_DATA_BASE    0x00010000u
#define HOLLE_SRAM_TELEM_BUF    0x00028000u
#define HOLLE_SRAM_NOC_BUF      0x00030000u
#define HOLLE_SRAM_NOC_TAG      0x00032000u
#define HOLLE_SRAM_COPY_BUF     0x00038000u
#define HOLLE_SRAM_CODE_BASE    0x00180000u

/* BIOS_BRICK_MASK for the portable four-cluster silicon topology. */
#define HOLLE_BIOS_MASK         0x000000000000140Fu

/* Telemetry service selectors (hw::telem_read(sel)). */
#define HOLLE_SEL_DISCOVERY     0x0001u /* BIOS_BRICK_MASK, 1-cycle read    */
#define HOLLE_SEL_MEM_BICAMERAL 0x0002u /* bicameral arena + stacks + WP    */
#define HOLLE_SEL_INJECT_FAULT  0x000Fu /* autotest anomaly injection       */
#define HOLLE_SEL_CRC_AUDIT     0x0010u /* CRC32 proprioception audit       */
#define HOLLE_SEL_AUDIT_STATUS  0x0011u /* 0x77-prefixed tensor if anomaly  */
#define HOLLE_SEL_RECOVER_EPOCH 0x0012u /* epoch = epoch + 1                */
#define HOLLE_SEL_MEM_HOMEOSTAT 0x0013u /* memory homeostasis report        */
#define HOLLE_SEL_WIPE_ARM      0x0014u /* secure wipe at shutdown          */
#define HOLLE_SEL_HIMG_BLOCK0   0x0020u /* controlled .himg reads (0..3)    */
#define HOLLE_SEL_QUEUE_INIT    0x0030u /* HollePacket64 queues reset       */
#define HOLLE_SEL_QUEUE_PUSH    0x0031u /* enqueue deterministic packet     */
#define HOLLE_SEL_QUEUE_DRAIN   0x0032u /* dequeue + CRC + order check      */
#define HOLLE_SEL_K3_INTENT_IN  0x0040u /* bicameral INTENT_IN boundary     */
#define HOLLE_SEL_K3_ACTION_OUT 0x0041u /* bicameral ACTION_OUT boundary    */
#define HOLLE_SEL_FAULTBOX_AUDIT 0x0042u /* IDT/fault_box readiness audit   */
#define HOLLE_SEL_VAULT_TEST    0x0044u /* engram vault self-test (K1)      */
#define HOLLE_SEL_QHAL_DEGRADE  0x0045u /* NullQpuTransport degradation (K2)*/

/* K3 bicameral boundary mailbox located in the External Chamber. */
#define HOLLE_INTENT_MAGIC      0x494E5445u /* "INTE" */
#define HOLLE_ACTION_MAGIC      0x4143544Eu /* "ACTN" */
#define HOLLE_INTENT_MAILBOX_PHYS 0x00708000u
#define HOLLE_ACTION_MAILBOX_PHYS 0x00708100u

typedef struct {
    uint32_t magic;
    uint32_t kind;
    uint32_t flags;
    uint32_t epoch;
    uint8_t  payload[44];
    uint32_t crc32;
} HolleIntentIn;

typedef struct {
    uint32_t magic;
    uint32_t intent_kind;
    uint32_t action;
    uint32_t status;
    uint32_t epoch;
    uint8_t  detail[40];
    uint32_t crc32;
} HolleActionOut;

/* NoC event tags: class in bits [31:24], event in bits [15:0]. */
#define HOLLE_TAG(cls, ev)      (((uint32_t)(cls) << 24) | ((uint32_t)(ev) & 0xFFFFu))
#define HOLLE_CLASS_K0          0x0Au
#define HOLLE_CLASS_K1          0x0Bu
#define HOLLE_CLASS_K2          0x0Cu
#define HOLLE_CLASS_K3          0x0Du
#define HOLLE_CLASS_TEST        0x0Eu

#define HOLLE_K0_BOOT           HOLLE_TAG(HOLLE_CLASS_K0, 0x0001u)
#define HOLLE_K0_TOPO_OK        HOLLE_TAG(HOLLE_CLASS_K0, 0x0002u)
#define HOLLE_K0_TOPO_FAIL      HOLLE_TAG(HOLLE_CLASS_K0, 0x0003u)
#define HOLLE_K0_MEMBRANE       HOLLE_TAG(HOLLE_CLASS_K0, 0x0004u)
#define HOLLE_K0_KICK_K1        HOLLE_TAG(HOLLE_CLASS_K0, 0x0011u)
#define HOLLE_K0_KICK_K2        HOLLE_TAG(HOLLE_CLASS_K0, 0x0012u)
#define HOLLE_K0_KICK_K3        HOLLE_TAG(HOLLE_CLASS_K0, 0x0013u)
#define HOLLE_K0_ORCH_DONE      HOLLE_TAG(HOLLE_CLASS_K0, 0x00FFu)

#define HOLLE_K1_QUEUE_READY    HOLLE_TAG(HOLLE_CLASS_K1, 0x0010u)
#define HOLLE_K1_QUEUE_DONE     HOLLE_TAG(HOLLE_CLASS_K1, 0x0011u)
#define HOLLE_K1_ENGRAM_OK      HOLLE_TAG(HOLLE_CLASS_K1, 0x00F0u)
#define HOLLE_K1_DONE           HOLLE_TAG(HOLLE_CLASS_K1, 0x00FFu)
#define HOLLE_K1_PARTITION(i)   (HOLLE_TAG(HOLLE_CLASS_K1, 0x0100u) | ((uint32_t)(i) & 0xFFu))

#define HOLLE_K2_VDOT_I8        HOLLE_TAG(HOLLE_CLASS_K2, 0x0001u)
#define HOLLE_K2_I4_RMS         HOLLE_TAG(HOLLE_CLASS_K2, 0x0002u)
#define HOLLE_K2_T2_TERNARY     HOLLE_TAG(HOLLE_CLASS_K2, 0x0003u)
#define HOLLE_K2_QHAL_CLASSICAL HOLLE_TAG(HOLLE_CLASS_K2, 0x0004u)
#define HOLLE_K2_DONE           HOLLE_TAG(HOLLE_CLASS_K2, 0x00FFu)

#define HOLLE_K3_ANOMALY        HOLLE_TAG(HOLLE_CLASS_K3, 0x0001u)
#define HOLLE_K3_RECOVERED      HOLLE_TAG(HOLLE_CLASS_K3, 0x0002u)
#define HOLLE_K3_AUDIT_OK       HOLLE_TAG(HOLLE_CLASS_K3, 0x0003u)
#define HOLLE_K3_MEM_OK         HOLLE_TAG(HOLLE_CLASS_K3, 0x0004u)
#define HOLLE_K3_WIPE_ARMED     HOLLE_TAG(HOLLE_CLASS_K3, 0x0005u)
#define HOLLE_K3_INTENT_ACTION  HOLLE_TAG(HOLLE_CLASS_K3, 0x0006u)
#define HOLLE_K3_FAULTBOX_READY HOLLE_TAG(HOLLE_CLASS_K3, 0x0007u)
#define HOLLE_K3_RECOVERY_FAIL  HOLLE_TAG(HOLLE_CLASS_K3, 0x00EFu)
#define HOLLE_K3_SHUTDOWN       HOLLE_TAG(HOLLE_CLASS_K3, 0x00FFu)

#define HOLLE_TEST_BOOT         HOLLE_TAG(HOLLE_CLASS_TEST, 0x0001u)
#define HOLLE_TEST_RMS          HOLLE_TAG(HOLLE_CLASS_TEST, 0x0002u)
#define HOLLE_TEST_TELEM        HOLLE_TAG(HOLLE_CLASS_TEST, 0x0003u)
#define HOLLE_TEST_DONE         HOLLE_TAG(HOLLE_CLASS_TEST, 0x00FFu)

/* Native tensor dtype codes used by the compact holle-vm bridge. */
#define HOLLE_DT_FP8            1u
#define HOLLE_DT_I8             2u
#define HOLLE_DT_I4             3u
#define HOLLE_DT_T2             4u
#define HOLLE_DT_CI8            5u
#define HOLLE_DT_CFP16          6u

/* 64-byte HollePacket64 unit transported by SPSC HolleSharedBus rings.
 * Flags in kernel/holle_bus.h select opaque payload or inline HISA burst. */
typedef struct {
    uint32_t magic;        /* 'HP64' = 0x34365048 */
    uint16_t version;      /* 1 */
    uint8_t  src;          /* source logical domain 0..3 */
    uint8_t  dst;          /* destination logical domain 0..3 */
    uint32_t seq;          /* monotonic per-queue sequence */
    uint32_t len;          /* payload bytes, 0..36 */
    uint32_t epoch;        /* K3 containment epoch */
    uint32_t flags;        /* ABI flags */
    uint8_t  payload[36];  /* opaque domain payload */
    uint32_t crc32;        /* IEEE CRC32 over bytes [0..59] */
} __attribute__((packed, aligned(64))) HollePacket64;

_Static_assert(sizeof(HollePacket64) == HOLLE_PACKET_BYTES,
               "HollePacket64 must be exactly 64 bytes");

#define HOLLE_PACKET_MAGIC      0x34365048u
#define HOLLE_PACKET_VERSION    1u

_Static_assert(sizeof(HolleIntentIn) == HOLLE_PACKET_BYTES,
               "HolleIntentIn must be exactly 64 bytes");
_Static_assert(sizeof(HolleActionOut) == HOLLE_PACKET_BYTES,
               "HolleActionOut must be exactly 64 bytes");

#endif /* HOLLE_ABI_H */
