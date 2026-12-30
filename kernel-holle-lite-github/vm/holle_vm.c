/* Kernel HOLLE Lite - compact holle-vm x86 bridge
 * Signature: Aggregat 4 - Chile
 * License: Apache-2.0
 *
 * This file translates the portable #![no_std] holle-vm model into a
 * freestanding 32-bit x86 interpreter. It decodes the binary Hölle-ISA
 * words stored in the .himg images produced by hipatia-64, executes them
 * against a demand-paged 2 MiB SRAM image per cluster, and exposes the
 * native integer tensor kernels (VDOT_I8, I4, T2, fused RMSNorm) used by
 * the cognitive domain.
 */
#include "holle_vm.h"

#define SRAM_SIZE       HOLLE_VM_SRAM_BYTES
#define PAGE_BYTES      HOLLE_VM_PAGE_BYTES
#define PAGE_COUNT      HOLLE_VM_PAGE_COUNT
#define POOL_PAGES      HOLLE_VM_POOL_PAGES
#define TENSOR_N        HOLLE_VM_TENSOR_ELEMS

#define OP_NOP          0x00u
#define OP_MOV          0x01u
#define OP_ADD          0x02u
#define OP_SUB          0x03u
#define OP_CMP          0x04u
#define OP_JMP          0x05u
#define OP_BEQ          0x06u
#define OP_BNE          0x07u
#define OP_LD64         0x08u
#define OP_ST64         0x09u
#define OP_IRET         0x0Au
#define OP_HALT         0x0Bu

#define OP_TLOAD        0x11u
#define OP_TSTORE       0x12u
#define OP_SYSH_MMUL    0x13u
#define OP_SYS_FUSED    0x14u
#define OP_SYNC_MEM     0x16u
#define OP_SYNC_SYS     0x17u
#define OP_NOC_TX       0x20u
#define OP_NOC_RX       0x21u
#define OP_SYNC_NOC     0x22u
#define OP_TELEM_RD     0x23u
#define OP_KRN_ACT_IF   0x24u
#define OP_MMU_SEAL     0x25u
#define OP_CLK_GATE     0x26u
#define OP_L_BRANCH_LIQUID 0x27u

#define DT_NONE         0u
#define DT_FP8          1u
#define DT_I8           2u
#define DT_I4           3u
#define DT_T2           4u
#define DT_CI8          5u
#define DT_CFP16        6u

#define TRAP_ILLEGAL_ENCODING  1u
#define TRAP_ILLEGAL_DATA      2u
#define TRAP_ILLEGAL_OPERAND   3u
#define TRAP_ALIGNMENT         4u
#define TRAP_SRAM_BOUNDS       5u
#define TRAP_MEMORY_FAULT      6u
#define TRAP_PRIV_VIOLATION    7u
#define TRAP_ILLEGAL_STATE     8u
#define TRAP_ILLEGAL_INSTR     11u

#define REG_IMM                0x3Fu

#define PERM_FREE              0u
#define PERM_SEALED            1u
#define PERM_ISOLATED          2u

typedef struct {
    uint64_t r[16];
    uint32_t sp[8];
    int16_t  t[8][TENSOR_N];
    int32_t  acc[TENSOR_N]; /* ACC0; compact bridge aliases ACC1..ACC3 */
    uint8_t  tag[8];
    uint8_t *pages[PAGE_COUNT];
    uint8_t  perm[PAGE_COUNT];
    uint32_t pc;
    uint32_t cycles;
    uint32_t noc_tx_count;
    uint8_t  zf;
    uint8_t  halted;
    uint8_t  trap_code;
    uint8_t  prev_tload;
    uint8_t  prev_tload_dst;
    uint8_t  gate_clocks;
    uint8_t  noc_pending;
    uint8_t  noc_last_dest;
    uint8_t  loaded;
    uint8_t  noc_last_frame[128];
    uint32_t pages_used;
} VmCluster;

typedef struct {
    const char *name;
    int (*submit)(uint32_t op, const uint64_t *words, uint32_t count);
} QHalTransport;

typedef struct {
    uint32_t mode;
    uint32_t qpu_present;
    uint32_t liquid_branches;
    uint32_t classical_fallbacks;
    uint32_t last_branch_taken;
    uint64_t last_rdtsc_delta;
    uint64_t total_rdtsc_delta;
    const QHalTransport *transport;
} QHalRuntime;

static VmCluster g_clusters[HOLLE_VM_MAX_CLUSTERS];
static uint32_t g_pool_used;
static uint32_t g_physical_end;
static uint64_t g_bios_mask;
static uint32_t g_epoch;
static uint32_t g_total_steps;
static uint8_t  g_initialized;
static QHalRuntime g_qhal;

static uint64_t vm_rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

/* NullQpuTransport: the portable 8 MiB profile exposes no physical QPU.
 * Every offload request is deterministically rejected. */
static int null_qpu_submit(uint32_t op, const uint64_t *words, uint32_t count)
{
    (void)op; (void)words; (void)count;
    return -1;
}

static const QHalTransport g_null_qpu = {
    "NullQpuTransport",
    null_qpu_submit
};

static void vm_qhal_reset(void)
{
    g_qhal.mode = HOLLE_QHAL_MODE_CLASSICAL;
    g_qhal.qpu_present = 0u;
    g_qhal.liquid_branches = 0u;
    g_qhal.classical_fallbacks = 0u;
    g_qhal.last_branch_taken = 0u;
    g_qhal.last_rdtsc_delta = 0u;
    g_qhal.total_rdtsc_delta = 0u;
    g_qhal.transport = &g_null_qpu;
}

/* Platform hooks implemented by the kernel runtime. */
extern void holle_platform_trap(uint32_t cluster, uint32_t trap_code,
                                uint32_t pc, uint32_t word);
extern void holle_platform_fatal(const char *message);
extern void holle_platform_telem(uint32_t cluster, uint32_t selector,
                                 uint8_t *buffer_2k);
extern void holle_platform_noc_tx(uint32_t source_cluster, uint32_t dest_cluster,
                                  uint64_t tag, const uint8_t frame[128]);
extern void holle_platform_mmu(uint32_t cluster, uint32_t page_addr,
                               uint32_t policy);
extern void holle_platform_clk(uint32_t cluster, uint32_t target,
                               uint32_t mask);

static void vm_zero(void *dst, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    uint32_t i;
    for (i = 0; i < n; i++) { d[i] = 0; }
}

static void vm_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    uint32_t i;
    for (i = 0; i < n; i++) { d[i] = s[i]; }
}

static uint32_t vm_min_u32(uint32_t a, uint32_t b)
{
    return a < b ? a : b;
}

static uint64_t vm_read_u64_le(const uint8_t *b)
{
    return (uint64_t)b[0] |
           ((uint64_t)b[1] << 8) |
           ((uint64_t)b[2] << 16) |
           ((uint64_t)b[3] << 24) |
           ((uint64_t)b[4] << 32) |
           ((uint64_t)b[5] << 40) |
           ((uint64_t)b[6] << 48) |
           ((uint64_t)b[7] << 56);
}

static void vm_write_u64_le(uint8_t *b, uint64_t v)
{
    b[0] = (uint8_t)(v);
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
    b[4] = (uint8_t)(v >> 32);
    b[5] = (uint8_t)(v >> 40);
    b[6] = (uint8_t)(v >> 48);
    b[7] = (uint8_t)(v >> 56);
}

static uint8_t *vm_ensure_page(VmCluster *c, uint32_t page, int write)
{
    uint8_t *base;
    uint32_t n, cluster, arena_end, phys_end;
    if (page >= PAGE_COUNT) { return 0; }
    if (c->perm[page] == PERM_ISOLATED) { return 0; }
    if (write && c->perm[page] == PERM_SEALED) { return 0; }
    if (c->pages[page] != 0) { return c->pages[page]; }
    cluster = (uint32_t)(c - g_clusters);
    if (cluster >= HOLLE_VM_MAX_CLUSTERS) { return 0; }
    if (c->pages_used >= HOLLE_VM_DOMAIN_PAGES) { return 0; }
    /* Strict private-arena allocation: each domain commits only from its
     * own disjoint [pool_base, arena_end) range. */
    base = (uint8_t *)(uintptr_t)(HOLLE_DOMAIN_POOL_BASE(cluster) +
                                  c->pages_used * PAGE_BYTES);
    arena_end = HOLLE_DOMAIN_ARENA_END(cluster);
    phys_end = g_physical_end;
    if (phys_end > arena_end) { phys_end = arena_end; }
    if ((uint32_t)(uintptr_t)base + PAGE_BYTES > phys_end) { return 0; }
    if (!holle_mem_arena_contains(cluster, (uint32_t)(uintptr_t)base,
                                  PAGE_BYTES)) { return 0; }
    c->pages_used++;
    g_pool_used++;
    if (g_pool_used > POOL_PAGES) { return 0; }
    for (n = 0; n < PAGE_BYTES; n++) { base[n] = 0; }
    c->pages[page] = base;
    return base;
}

static uint32_t vm_read_bytes(VmCluster *c, uint32_t addr, uint8_t *dst, uint32_t len)
{
    uint32_t p, off, chunk, i;
    uint8_t *pg;
    if (addr > SRAM_SIZE || len > SRAM_SIZE - addr) { return TRAP_SRAM_BOUNDS; }
    for (i = 0; i < len; ) {
        p = addr >> 16;
        off = addr & (PAGE_BYTES - 1u);
        chunk = vm_min_u32(len - i, PAGE_BYTES - off);
        pg = vm_ensure_page(c, p, 0);
        if (pg == 0) { return TRAP_MEMORY_FAULT; }
        vm_copy(dst + i, pg + off, chunk);
        addr += chunk;
        i += chunk;
    }
    return 0;
}

static uint32_t vm_write_bytes(VmCluster *c, uint32_t addr, const uint8_t *src, uint32_t len)
{
    uint32_t p, off, chunk, i;
    uint8_t *pg;
    if (addr > SRAM_SIZE || len > SRAM_SIZE - addr) { return TRAP_SRAM_BOUNDS; }
    for (i = 0; i < len; ) {
        p = addr >> 16;
        off = addr & (PAGE_BYTES - 1u);
        chunk = vm_min_u32(len - i, PAGE_BYTES - off);
        pg = vm_ensure_page(c, p, 1);
        if (pg == 0) { return TRAP_MEMORY_FAULT; }
        vm_copy(pg + off, src + i, chunk);
        addr += chunk;
        i += chunk;
    }
    return 0;
}

static uint32_t vm_read_u64(VmCluster *c, uint32_t addr, uint64_t *out)
{
    uint8_t b[8];
    uint32_t t;
    if ((addr & 7u) != 0) { return TRAP_ALIGNMENT; }
    t = vm_read_bytes(c, addr, b, 8);
    if (t != 0) { return t; }
    *out = vm_read_u64_le(b);
    return 0;
}

static uint32_t vm_write_u64(VmCluster *c, uint32_t addr, uint64_t v)
{
    uint8_t b[8];
    if ((addr & 7u) != 0) { return TRAP_ALIGNMENT; }
    vm_write_u64_le(b, v);
    return vm_write_bytes(c, addr, b, 8);
}

static uint32_t vm_dt_bytes(uint32_t dt)
{
    switch (dt) {
    case DT_I4: return 2048u;
    case DT_T2: return 1024u;
    case DT_I8: return 4096u;
    case DT_FP8: return 4096u;
    case DT_CI8: return 8192u;
    case DT_CFP16: return 8192u;
    default: return 0u;
    }
}

static int vm_dt_supported(uint32_t dt)
{
    return dt == DT_I4 || dt == DT_I8 || dt == DT_T2;
}

static uint32_t vm_decode_tile(VmCluster *c, uint32_t ea, uint32_t dt, int16_t *out)
{
    uint8_t buf[4096];
    uint32_t n, t, r, col;
    int8_t sv;
    if ((ea & 255u) != 0) { return TRAP_ALIGNMENT; }
    if (!vm_dt_supported(dt)) { return TRAP_ILLEGAL_DATA; }
    n = vm_dt_bytes(dt);
    if (n > sizeof(buf)) { return TRAP_ILLEGAL_DATA; }
    t = vm_read_bytes(c, ea, buf, n);
    if (t != 0) { return t; }
    if (dt == DT_I8) {
        for (r = 0; r < TENSOR_N; r++) { out[r] = (int16_t)((int8_t)buf[r]); }
    } else if (dt == DT_I4) {
        for (r = 0; r < 64u; r++) {
            for (col = 0; col < 64u; col++) {
                uint8_t b = buf[r * 32u + (col >> 1)];
                uint8_t nib = (col & 1u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
                sv = (nib & 0x08u) ? (int8_t)((int8_t)nib - 16) : (int8_t)nib;
                out[r * 64u + col] = (int16_t)sv;
            }
        }
    } else { /* DT_T2 */
        for (r = 0; r < 64u; r++) {
            for (col = 0; col < 64u; col++) {
                uint8_t b = buf[r * 16u + (col >> 2)];
                uint8_t code = (uint8_t)((b >> (2u * (col & 3u))) & 0x03u);
                if (code == 0u) { out[r * 64u + col] = 0; }
                else if (code == 1u) { out[r * 64u + col] = 1; }
                else if (code == 3u) { out[r * 64u + col] = -1; }
                else { return TRAP_ILLEGAL_DATA; }
            }
        }
    }
    return 0;
}

static int16_t vm_clamp_i4(int32_t v)
{
    if (v > 7) { return 7; }
    if (v < -8) { return -8; }
    return (int16_t)v;
}

static int16_t vm_clamp_i8(int32_t v)
{
    if (v > 127) { return 127; }
    if (v < -128) { return -128; }
    return (int16_t)v;
}

static int16_t vm_clamp_t2(int32_t v)
{
    if (v > 0) { return 1; }
    if (v < 0) { return -1; }
    return 0;
}

static int16_t vm_quantize(uint32_t dt, int32_t v)
{
    switch (dt) {
    case DT_I4: return vm_clamp_i4(v);
    case DT_I8: return vm_clamp_i8(v);
    case DT_T2: return vm_clamp_t2(v);
    default: return 0;
    }
}

static uint32_t vm_encode_tile(const int16_t *in, uint32_t dt, uint8_t *out, uint32_t *out_len)
{
    uint32_t r, col;
    if (dt == DT_I8) {
        for (r = 0; r < TENSOR_N; r++) { out[r] = (uint8_t)(int8_t)vm_clamp_i8(in[r]); }
        *out_len = 4096u;
        return 0;
    }
    if (dt == DT_I4) {
        for (r = 0; r < 64u; r++) {
            for (col = 0; col < 64u; col += 2u) {
                int16_t v0 = vm_clamp_i4(in[r * 64u + col]);
                int16_t v1 = vm_clamp_i4(in[r * 64u + col + 1u]);
                uint8_t n0 = (uint8_t)((uint8_t)v0 & 0x0Fu);
                uint8_t n1 = (uint8_t)((uint8_t)v1 & 0x0Fu);
                out[r * 32u + (col >> 1)] = (uint8_t)(n0 | (uint8_t)(n1 << 4));
            }
        }
        *out_len = 2048u;
        return 0;
    }
    if (dt == DT_T2) {
        for (r = 0; r < 64u; r++) {
            for (col = 0; col < 64u; col += 4u) {
                uint8_t b = 0;
                uint32_t k;
                for (k = 0; k < 4u; k++) {
                    int16_t v = vm_clamp_t2(in[r * 64u + col + k]);
                    uint8_t code = (v > 0) ? 1u : ((v < 0) ? 3u : 0u);
                    b |= (uint8_t)(code << (2u * k));
                }
                out[r * 16u + (col >> 2)] = b;
            }
        }
        *out_len = 1024u;
        return 0;
    }
    return TRAP_ILLEGAL_DATA;
}

/* Native integer tensor kernel: VDOT_I8 signed dot-product accumulation
 * (the inner loop of the 64x64x64 i8/i4/t2 matmul engines). Four independent
 * accumulators hide integer multiply latency; exact integer arithmetic is
 * unchanged across I8, I4 and T2 tiles. */
static void vm_gemm(VmCluster *c, uint32_t a_idx, uint32_t b_idx)
{
    uint32_t i, j, k;
    const int16_t *a = c->t[a_idx & 7u];
    const int16_t *b = c->t[b_idx & 7u];
    for (i = 0; i < 64u; i++) {
        const int16_t *arow = a + i * 64u;
        for (j = 0; j < 64u; j++) {
            const int16_t *bp = b + j;
            int32_t s0 = 0, s1 = 0, s2 = 0, s3 = 0;
            for (k = 0; k < 64u; k += 4u) {
                s0 += (int32_t)arow[k] * (int32_t)bp[k * 64u];
                s1 += (int32_t)arow[k + 1u] * (int32_t)bp[(k + 1u) * 64u];
                s2 += (int32_t)arow[k + 2u] * (int32_t)bp[(k + 2u) * 64u];
                s3 += (int32_t)arow[k + 3u] * (int32_t)bp[(k + 3u) * 64u];
            }
            c->acc[i * 64u + j] = s0 + s1 + s2 + s3;
        }
    }
}

static uint32_t vm_isqrt32(uint32_t x)
{
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > x) { bit >>= 2; }
    while (bit != 0) {
        if (x >= res + bit) {
            x -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static void vm_apply_epilogue(VmCluster *c, uint32_t act, uint32_t norm)
{
    uint32_t row, j;
    int32_t v;
    if (act != 0u) {
        for (j = 0; j < TENSOR_N; j++) {
            v = c->acc[j];
            if (act == 1u) {
                if (v < 0) { v = 0; }
            } else if (act == 2u) {
                /* Integer SiLU approximation: x * sigmoid(x) ~= x + x/4 sign. */
                if (v > 0) { v -= (v >> 2); }
                else if (v < 0) { v += (v >> 2); }
            } else if (act == 3u) {
                /* Integer GELU approximation: smooth ReLU-like window. */
                if (v < 0) { v = 0; }
                else { v -= (v >> 3); }
            }
            c->acc[j] = v;
        }
    }
    if (norm == 1u) { /* RMSNorm */
        for (row = 0; row < 64u; row++) {
            uint32_t base = row * 64u;
            int32_t sumsq = 0;
            int32_t inv_q16;
            uint32_t root;
            for (j = 0; j < 64u; j++) {
                v = c->acc[base + j];
                if (v > 2047) { v = 2047; }
                if (v < -2047) { v = -2047; }
                c->acc[base + j] = v;
                sumsq += v * v;
            }
            root = vm_isqrt32((uint32_t)sumsq + 1u);
            if (root == 0u) { root = 1u; }
            inv_q16 = (int32_t)(524288u / root);
            for (j = 0; j < 64u; j++) {
                v = c->acc[base + j];
                c->acc[base + j] = (int32_t)((v * inv_q16) >> 16);
            }
        }
    } else if (norm == 2u) { /* LayerNorm integer companion */
        for (row = 0; row < 64u; row++) {
            uint32_t base = row * 64u;
            int32_t mean = 0;
            int32_t var = 0;
            int32_t inv_q16;
            uint32_t root;
            for (j = 0; j < 64u; j++) { mean += c->acc[base + j]; }
            mean = mean >> 6;
            for (j = 0; j < 64u; j++) {
                int32_t d = c->acc[base + j] - mean;
                if (d > 2047) { d = 2047; }
                if (d < -2047) { d = -2047; }
                c->acc[base + j] = d;
                var += d * d;
            }
            root = vm_isqrt32((uint32_t)var + 1u);
            if (root == 0u) { root = 1u; }
            inv_q16 = (int32_t)(524288u / root);
            for (j = 0; j < 64u; j++) {
                v = c->acc[base + j];
                c->acc[base + j] = (int32_t)((v * inv_q16) >> 16);
            }
        }
    }
}

static void vm_trap(VmCluster *c, uint32_t cluster, uint32_t code,
                    uint32_t pc, uint32_t word)
{
    c->trap_code = (uint8_t)code;
    c->halted = 1;
    holle_platform_trap(cluster, code, pc, word);
}

static int32_t vm_sext29(uint32_t imm)
{
    uint32_t v = imm & 0x1FFFFFFFu;
    if ((v & 0x10000000u) != 0u) { v |= 0xE0000000u; }
    return (int32_t)v;
}

static uint32_t vm_branch_target(uint32_t pc, uint32_t imm)
{
    int32_t off = vm_sext29(imm);
    return (uint32_t)((int32_t)pc + 8 + (off * 8));
}

/* Execute one instruction. Returns 0 on normal step, negative on trap. */
static int vm_execute(VmCluster *c, uint32_t cluster, uint32_t pc, uint64_t word)
{
    uint32_t op    = (uint32_t)((word >> 58) & 0x3Fu);
    uint32_t dt    = (uint32_t)((word >> 54) & 0x0Fu);
    uint32_t act   = (uint32_t)((word >> 50) & 0x0Fu);
    uint32_t norm  = (uint32_t)((word >> 47) & 0x07u);
    uint32_t dst   = (uint32_t)((word >> 41) & 0x3Fu);
    uint32_t src1  = (uint32_t)((word >> 35) & 0x3Fu);
    uint32_t src2  = (uint32_t)((word >> 29) & 0x3Fu);
    uint32_t imm   = (uint32_t)(word & 0x1FFFFFFFu);
    uint32_t next_pc = pc + 8u;
    uint32_t t;

    switch (op) {
    case OP_NOP:
        break;
    case OP_MOV: {
        uint64_t val;
        int have = 0;
        if (src2 == REG_IMM) { val = (uint64_t)imm; have = 1; }
        else if (src1 <= 0x0Fu) { val = c->r[src1]; have = 1; }
        else if (src1 >= 0x10u && src1 <= 0x17u) { val = (uint64_t)c->sp[src1 & 7u]; have = 1; }
        else if (src1 >= 0x30u && src1 <= 0x33u) { val = (uint64_t)(src1 - 0x30u); have = 1; }
        else if (src1 == 0x04u) { val = 4u; have = 1; }
        if (!have) { vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1; }
        if (dst >= 0x10u && dst <= 0x17u) {
            if (val > 0x1FFFFFu) { vm_trap(c, cluster, TRAP_SRAM_BOUNDS, pc, (uint32_t)word); return -1; }
            c->sp[dst & 7u] = (uint32_t)val;
        } else if (dst <= 0x0Fu) {
            c->r[dst] = val;
        } else {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        break;
    }
    case OP_ADD:
    case OP_SUB: {
        uint64_t a, b;
        if (dst > 0x0Fu || src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        a = c->r[src1];
        if (src2 == REG_IMM) { b = (uint64_t)imm; }
        else if (src2 <= 0x0Fu) { b = c->r[src2]; }
        else { vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1; }
        c->r[dst] = (op == OP_ADD) ? (a + b) : (a - b);
        break;
    }
    case OP_CMP: {
        uint64_t a, b;
        if (src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        a = c->r[src1];
        if (src2 == REG_IMM) { b = (uint64_t)imm; }
        else if (src2 <= 0x0Fu) { b = c->r[src2]; }
        else { vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1; }
        c->zf = (a == b) ? 1u : 0u;
        break;
    }
    case OP_JMP:
        next_pc = vm_branch_target(pc, imm);
        break;
    case OP_BEQ:
        if (c->zf) { next_pc = vm_branch_target(pc, imm); }
        break;
    case OP_BNE:
        if (!c->zf) { next_pc = vm_branch_target(pc, imm); }
        break;
    case OP_LD64: {
        uint64_t v;
        uint32_t ea;
        if (dst > 0x0Fu || src1 < 0x10u || src1 > 0x17u) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        ea = c->sp[src1 & 7u] + imm;
        t = vm_read_u64(c, ea, &v);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        c->r[dst] = v;
        break;
    }
    case OP_ST64: {
        uint32_t ea;
        if (dst < 0x10u || dst > 0x17u || src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        ea = c->sp[dst & 7u] + imm;
        t = vm_write_u64(c, ea, c->r[src1]);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        break;
    }
    case OP_IRET:
        vm_trap(c, cluster, TRAP_ILLEGAL_STATE, pc, (uint32_t)word); return -1;
    case OP_HALT:
        c->halted = 1;
        c->prev_tload = 0;
        return 0;
    case OP_TLOAD: {
        uint32_t ea;
        int16_t tmp[TENSOR_N];
        if (dt == DT_NONE || dst < 0x18u || dst > 0x1Fu || src1 < 0x10u || src1 > 0x17u) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        ea = c->sp[src1 & 7u] + imm;
        t = vm_decode_tile(c, ea, dt, tmp);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        vm_copy(c->t[dst & 7u], tmp, sizeof(tmp));
        c->tag[dst & 7u] = (uint8_t)dt;
        c->cycles += 16u;
        c->prev_tload = 1;
        c->prev_tload_dst = (uint8_t)(dst & 7u);
        break;
    }
    case OP_TSTORE: {
        uint8_t out[4096];
        uint32_t n = 0;
        uint32_t ea;
        if (dt == DT_NONE || dst < 0x10u || dst > 0x17u || src1 < 0x18u || src1 > 0x1Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        if (c->tag[src1 & 7u] != (uint8_t)dt) {
            vm_trap(c, cluster, TRAP_ILLEGAL_DATA, pc, (uint32_t)word); return -1;
        }
        t = vm_encode_tile(c->t[src1 & 7u], dt, out, &n);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        ea = c->sp[dst & 7u] + imm;
        if ((ea & 255u) != 0) {
            vm_trap(c, cluster, TRAP_ALIGNMENT, pc, (uint32_t)word); return -1;
        }
        t = vm_write_bytes(c, ea, out, n);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        c->cycles += 16u;
        c->prev_tload = 0;
        break;
    }
    case OP_SYSH_MMUL: {
        if (dt == DT_NONE || !vm_dt_supported(dt) ||
            src1 < 0x18u || src1 > 0x1Fu || src2 < 0x18u || src2 > 0x1Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        vm_gemm(c, src1 & 7u, src2 & 7u);
        if (dst >= 0x18u && dst <= 0x1Fu) {
            uint32_t i;
            for (i = 0; i < TENSOR_N; i++) {
                c->t[dst & 7u][i] = vm_quantize(dt, c->acc[i]);
            }
            c->tag[dst & 7u] = (uint8_t)dt;
        } else if (!(dst >= 0x20u && dst <= 0x23u)) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        c->cycles += 64u;
        c->prev_tload = 0;
        break;
    }
    case OP_SYS_FUSED: {
        uint32_t i;
        if (dt == DT_NONE || !vm_dt_supported(dt) ||
            dst < 0x18u || dst > 0x1Fu || src1 < 0x18u || src1 > 0x1Fu ||
            src2 < 0x18u || src2 > 0x1Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        vm_gemm(c, src1 & 7u, src2 & 7u);
        vm_apply_epilogue(c, act, norm);
        for (i = 0; i < TENSOR_N; i++) {
            c->t[dst & 7u][i] = vm_quantize(dt, c->acc[i]);
        }
        c->tag[dst & 7u] = (uint8_t)dt;
        c->cycles += 68u;
        c->prev_tload = 0;
        break;
    }
    case OP_SYNC_MEM:
        c->cycles += 4u;
        c->prev_tload = 0;
        break;
    case OP_SYNC_SYS:
        c->cycles += 8u;
        c->prev_tload = 0;
        break;
    case OP_NOC_TX: {
        uint32_t ea, dest;
        uint64_t tagv = 0;
        if (!(dst == 0x04u || (dst >= 0x30u && dst <= 0x33u)) ||
            src1 < 0x10u || src1 > 0x17u) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        ea = c->sp[src1 & 7u] + imm;
        if ((ea & 127u) != 0) {
            vm_trap(c, cluster, TRAP_ALIGNMENT, pc, (uint32_t)word); return -1;
        }
        t = vm_read_bytes(c, ea, c->noc_last_frame, 128u);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        t = vm_read_u64(c, HOLLE_SRAM_NOC_TAG, &tagv);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        c->noc_pending++;
        c->noc_tx_count++;
        c->noc_last_dest = (uint8_t)(dst == 0x04u ? 4u : (dst - 0x30u));
        dest = c->noc_last_dest;
        c->cycles += 32u;
        c->prev_tload = 0;
        /* The platform hook may synchronously dispatch another cluster. */
        holle_platform_noc_tx(cluster, dest, tagv, c->noc_last_frame);
        break;
    }
    case OP_SYNC_NOC:
        c->noc_pending = 0;
        c->cycles += 16u;
        c->prev_tload = 0;
        break;
    case OP_TELEM_RD: {
        uint8_t buf[2048];
        uint32_t ea, i;
        uint64_t sel;
        if (dst < 0x10u || dst > 0x17u || src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        sel = c->r[src1];
        if ((sel >> 16) != 0) {
            vm_trap(c, cluster, TRAP_ILLEGAL_DATA, pc, (uint32_t)word); return -1;
        }
        ea = c->sp[dst & 7u] + imm;
        if ((ea & 255u) != 0) {
            vm_trap(c, cluster, TRAP_ALIGNMENT, pc, (uint32_t)word); return -1;
        }
        for (i = 0; i < 2048u; i++) { buf[i] = 0; }
        holle_platform_telem(cluster, (uint32_t)sel, buf);
        t = vm_write_bytes(c, ea, buf, 2048u);
        if (t != 0) { vm_trap(c, cluster, t, pc, (uint32_t)word); return -1; }
        c->cycles += (sel == HOLLE_SEL_DISCOVERY) ? 1u : 8u;
        c->prev_tload = 0;
        break;
    }
    case OP_KRN_ACT_IF: {
        int32_t mx = 0;
        int32_t thr;
        uint32_t i;
        const int16_t *tv;
        if (dst < 0x18u || dst > 0x1Fu || src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        tv = c->t[dst & 7u];
        for (i = 0; i < TENSOR_N; i++) {
            int32_t v = (int32_t)tv[i];
            if (v < 0) { v = -v; }
            if (v > mx) { mx = v; }
        }
        thr = (int32_t)c->r[src1];
        if (mx > thr) { next_pc = vm_branch_target(pc, imm); }
        c->cycles += 1u;
        c->prev_tload = 0;
        break;
    }
    case OP_MMU_SEAL: {
        uint32_t ea, policy, pg;
        if (cluster != 3u) {
            vm_trap(c, cluster, TRAP_PRIV_VIOLATION, pc, (uint32_t)word); return -1;
        }
        if (dst < 0x10u || dst > 0x17u || src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        policy = (uint32_t)c->r[src1];
        if ((policy >> 3) != 0u) {
            vm_trap(c, cluster, TRAP_ILLEGAL_DATA, pc, (uint32_t)word); return -1;
        }
        if (((policy & 1u) != 0u) == ((policy & 2u) != 0u)) {
            vm_trap(c, cluster, TRAP_ILLEGAL_DATA, pc, (uint32_t)word); return -1;
        }
        ea = c->sp[dst & 7u] + imm;
        if ((ea & (PAGE_BYTES - 1u)) != 0u) {
            vm_trap(c, cluster, TRAP_ALIGNMENT, pc, (uint32_t)word); return -1;
        }
        if (ea + PAGE_BYTES > SRAM_SIZE) {
            vm_trap(c, cluster, TRAP_SRAM_BOUNDS, pc, (uint32_t)word); return -1;
        }
        pg = ea >> 16;
        if ((policy & 1u) != 0u) {
            if (c->perm[pg] != PERM_ISOLATED) { c->perm[pg] = PERM_SEALED; }
        } else {
            c->perm[pg] = PERM_ISOLATED;
        }
        holle_platform_mmu(cluster, ea, policy);
        c->cycles += 32u;
        c->prev_tload = 0;
        break;
    }
    case OP_L_BRANCH_LIQUID: {
        uint64_t t0, t1, delta;
        uint32_t take;
        int trc;
        if (src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        if (!g_qhal.qpu_present) { g_qhal.mode = HOLLE_QHAL_MODE_CLASSICAL; }
        t0 = vm_rdtsc();
        trc = g_qhal.transport ? g_qhal.transport->submit(OP_TELEM_RD, 0, 0) : -1;
        t1 = vm_rdtsc();
        delta = t1 - t0;
        if (trc != 0 || !g_qhal.qpu_present) {
            g_qhal.mode = HOLLE_QHAL_MODE_CLASSICAL;
            g_qhal.classical_fallbacks++;
        }
        if (g_qhal.mode == HOLLE_QHAL_MODE_LIQUID) {
            take = (c->r[src1] != 0u) ? 1u : 0u;
        } else {
            /* Classical deterministic path uses the architectural zero flag. */
            take = c->zf;
        }
        g_qhal.liquid_branches++;
        g_qhal.last_branch_taken = take;
        g_qhal.last_rdtsc_delta = delta;
        g_qhal.total_rdtsc_delta += delta;
        if (take != 0u) { next_pc = vm_branch_target(pc, imm); }
        c->cycles += 4u;
        c->prev_tload = 0;
        break;
    }
    case OP_CLK_GATE: {
        uint32_t mask;
        if (src1 > 0x0Fu) {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        mask = (uint32_t)c->r[src1];
        if ((mask >> 4) != 0u || (mask & 0x0Fu) == 0u) {
            vm_trap(c, cluster, TRAP_ILLEGAL_DATA, pc, (uint32_t)word); return -1;
        }
        if (dst >= 0x30u && dst <= 0x33u) {
            uint32_t target = dst - 0x30u;
            if (cluster != 3u && target != cluster) {
                vm_trap(c, cluster, TRAP_PRIV_VIOLATION, pc, (uint32_t)word); return -1;
            }
            if (target == cluster) { c->gate_clocks = 1; }
            holle_platform_clk(cluster, target, mask);
        } else if (dst == 0x04u) {
            if (cluster != 3u) {
                vm_trap(c, cluster, TRAP_PRIV_VIOLATION, pc, (uint32_t)word); return -1;
            }
            holle_platform_clk(cluster, 4u, mask);
        } else {
            vm_trap(c, cluster, TRAP_ILLEGAL_ENCODING, pc, (uint32_t)word); return -1;
        }
        c->cycles += 8u;
        c->prev_tload = 0;
        break;
    }
    default:
        vm_trap(c, cluster, TRAP_ILLEGAL_INSTR, pc, (uint32_t)word);
        return -1;
    }

    if (!c->halted) { c->pc = next_pc; }
    if (op != OP_TLOAD) { c->prev_tload = 0; }
    return 0;
}

int holle_vm_init(uint32_t physical_arena_end, uint32_t bios_mask)
{
    uint32_t i, p;
    vm_zero(g_clusters, sizeof(g_clusters));
    g_pool_used = 0;
    g_physical_end = physical_arena_end;
    g_bios_mask = (uint64_t)bios_mask;
    g_epoch = 0;
    g_total_steps = 0;
    vm_qhal_reset();
    g_initialized = 1;
    if (g_physical_end > HOLLE_ARENA_END) { g_physical_end = HOLLE_ARENA_END; }
    if (g_physical_end < HOLLE_ARENA_START + PAGE_BYTES) {
        holle_platform_fatal("physical arena below one page");
        return -1;
    }
    for (i = 0; i < HOLLE_VM_MAX_CLUSTERS; i++) {
        for (p = 24u; p < PAGE_COUNT; p++) {
            g_clusters[i].perm[p] = PERM_SEALED;
        }
        g_clusters[i].pc = 0;
    }
    return 0;
}

static uint64_t vm_get_u64_le(const uint8_t *b)
{
    return vm_read_u64_le(b);
}

static uint32_t vm_get_u32_le(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

int holle_vm_load_image(uint32_t cluster, const uint8_t *bytes, uint32_t len)
{
    VmCluster *c;
    uint32_t entry_pc, code_base, code_words, weight_addr, weight_len;
    uint32_t code_off, code_bytes, w_off, t;
    if (!g_initialized || cluster >= HOLLE_VM_MAX_CLUSTERS || bytes == 0 || len < 80u) {
        return -1;
    }
    if (bytes[0] != 'H' || bytes[1] != 'O' || bytes[2] != 'L' || bytes[3] != 'L') { return -1; }
    if ((uint32_t)bytes[4] | ((uint32_t)bytes[5] << 8) || (uint32_t)bytes[6] != 80u) {
        /* version must be 1 and header size must be 80 */
        if (((uint32_t)bytes[4] | ((uint32_t)bytes[5] << 8)) != 1u) { return -1; }
    }
    if (((uint32_t)bytes[4] | ((uint32_t)bytes[5] << 8)) != 1u) { return -1; }
    if (((uint32_t)bytes[6] | ((uint32_t)bytes[7] << 8)) != 80u) { return -1; }
    entry_pc = (uint32_t)vm_get_u64_le(bytes + 40);
    code_base = (uint32_t)vm_get_u64_le(bytes + 48);
    code_words = vm_get_u32_le(bytes + 56);
    weight_addr = (uint32_t)vm_get_u64_le(bytes + 64);
    weight_len = (uint32_t)vm_get_u64_le(bytes + 72);
    if (code_words > 4096u) { return -1; }
    code_off = 80u;
    code_bytes = code_words * 8u;
    if (code_off + code_bytes + 16u > len) { return -1; }
    if (bytes[code_off + code_bytes] != 'R' || bytes[code_off + code_bytes + 1] != 'O' ||
        bytes[code_off + code_bytes + 2] != '_') { return -1; }
    if (vm_get_u32_le(bytes + code_off + code_bytes + 12u) != weight_len) { return -1; }
    w_off = code_off + code_bytes + 16u;
    if (w_off + weight_len > len) { return -1; }
    if (code_base > SRAM_SIZE || code_bytes > SRAM_SIZE - code_base) { return -1; }
    if (weight_addr > SRAM_SIZE || weight_len > SRAM_SIZE - weight_addr) { return -1; }

    c = &g_clusters[cluster];
    /* The loader writes the .himg code and weight bytes through the same
     * demand-paged SRAM model; temporarily reopen the target pages and seal
     * code pages 24..31 again after the image is resident. */
    {
        uint32_t p;
        uint32_t code_first = code_base >> 16;
        uint32_t code_last = (code_base + code_bytes - 1u) >> 16;
        for (p = code_first; p <= code_last && p < PAGE_COUNT; p++) {
            c->perm[p] = PERM_FREE;
        }
        if (weight_len > 0u) {
            uint32_t wf = weight_addr >> 16;
            uint32_t wl = (weight_addr + weight_len - 1u) >> 16;
            for (p = wf; p <= wl && p < PAGE_COUNT; p++) {
                if (p < 24u) { c->perm[p] = PERM_FREE; }
            }
        }
    }
    t = vm_write_bytes(c, code_base, bytes + code_off, code_bytes);
    if (t != 0) { return -1; }
    if (weight_len > 0u) {
        t = vm_write_bytes(c, weight_addr, bytes + w_off, weight_len);
        if (t != 0) { return -1; }
    }
    {
        uint32_t p;
        for (p = 24u; p < PAGE_COUNT; p++) { c->perm[p] = PERM_SEALED; }
        if (weight_addr >= PAGE_BYTES && (weight_addr < 0x00180000u)) {
            /* Keep RO_WEIGHTS/RO_TOPOLOGY pages immutable once loaded. */
            uint32_t wf = weight_addr >> 16;
            uint32_t wl = (weight_addr + (weight_len > 0u ? weight_len - 1u : 0u)) >> 16;
            for (p = wf; p <= wl && p < 24u; p++) {
                if (p >= 1u) { c->perm[p] = PERM_SEALED; }
            }
        }
    }
    c->pc = entry_pc;
    c->halted = 0;
    c->trap_code = 0;
    c->loaded = 1;
    return 0;
}

static int vm_run_cluster_internal(uint32_t cluster)
{
    VmCluster *c;
    uint64_t word;
    uint8_t b[8];
    uint32_t pc, t, steps = 0;
    if (!g_initialized || cluster >= HOLLE_VM_MAX_CLUSTERS) { return -1; }
    c = &g_clusters[cluster];
    if (!c->loaded) { return -1; }
    if (c->halted) { return c->trap_code == 0u ? 0 : -1; }
    while (!c->halted) {
        if (steps >= 4000000u) {
            holle_platform_fatal("VM step limit exceeded");
            c->halted = 1;
            c->trap_code = TRAP_ILLEGAL_STATE;
            return -1;
        }
        pc = c->pc;
        if ((pc & 7u) != 0u) {
            vm_trap(c, cluster, TRAP_ALIGNMENT, pc, 0);
            return -1;
        }
        if (pc > SRAM_SIZE - 8u) {
            vm_trap(c, cluster, TRAP_SRAM_BOUNDS, pc, 0);
            return -1;
        }
        t = vm_read_bytes(c, pc, b, 8u);
        if (t != 0) { vm_trap(c, cluster, t, pc, 0); return -1; }
        word = vm_get_u64_le(b);
        steps++;
        g_total_steps++;
        if (vm_execute(c, cluster, pc, word) != 0) { return -1; }
    }
    return c->trap_code == 0u ? 0 : -1;
}

int holle_vm_run_cluster(uint32_t cluster)
{
    return vm_run_cluster_internal(cluster);
}

uint32_t holle_vm_epoch(void) { return g_epoch; }
uint32_t holle_vm_pool_pages(void) { return g_pool_used; }

uint32_t holle_vm_cluster_cycles(uint32_t cluster)
{
    if (cluster >= HOLLE_VM_MAX_CLUSTERS) { return 0; }
    return g_clusters[cluster].cycles;
}

void holle_vm_set_epoch(uint32_t epoch) { g_epoch = epoch; }
uint32_t holle_vm_steps(void) { return g_total_steps; }

uint32_t holle_vm_cluster_pages(uint32_t cluster)
{
    if (cluster >= HOLLE_VM_MAX_CLUSTERS) { return 0; }
    return g_clusters[cluster].pages_used;
}

void holle_vm_qhal_stats(HolleQhalStats *out)
{
    if (out == 0) { return; }
    out->mode = g_qhal.mode;
    out->qpu_present = g_qhal.qpu_present;
    out->liquid_branches = g_qhal.liquid_branches;
    out->classical_fallbacks = g_qhal.classical_fallbacks;
    out->last_branch_taken = g_qhal.last_branch_taken;
    out->reserved = 0u;
    out->last_rdtsc_delta = g_qhal.last_rdtsc_delta;
    out->total_rdtsc_delta = g_qhal.total_rdtsc_delta;
}

const char *holle_vm_qhal_transport(void)
{
    return g_qhal.transport ? g_qhal.transport->name : "none";
}

int holle_vm_probe_liquid_branch(uint32_t condition)
{
    VmCluster *c;
    uint64_t saved_r0, word;
    uint32_t saved_pc, saved_cycles;
    uint8_t saved_halted, saved_trap, saved_zf, saved_prev;
    uint32_t expected_pc;
    if (!g_initialized) { return -1; }
    c = &g_clusters[0];
    saved_r0 = c->r[0];
    saved_pc = c->pc;
    saved_cycles = c->cycles;
    saved_halted = c->halted;
    saved_trap = c->trap_code;
    saved_zf = c->zf;
    saved_prev = c->prev_tload;
    c->r[0] = condition ? 1u : 0u;
    c->zf = condition ? 1u : 0u;
    c->halted = 0;
    c->trap_code = 0;
    c->pc = 0;
    word = ((uint64_t)OP_L_BRANCH_LIQUID << 58) |
           ((uint64_t)0x00u << 35) | /* src1 = r0 */
           ((uint64_t)1u);           /* branch offset */
    if (vm_execute(c, 0u, 0u, word) != 0) {
        c->r[0] = saved_r0; c->pc = saved_pc; c->cycles = saved_cycles;
        c->halted = saved_halted; c->trap_code = saved_trap;
        c->zf = saved_zf; c->prev_tload = saved_prev;
        return -1;
    }
    expected_pc = condition ? 16u : 8u;
    if (c->pc != expected_pc || g_qhal.mode != HOLLE_QHAL_MODE_CLASSICAL) {
        c->r[0] = saved_r0; c->pc = saved_pc; c->cycles = saved_cycles;
        c->halted = saved_halted; c->trap_code = saved_trap;
        c->zf = saved_zf; c->prev_tload = saved_prev;
        return -1;
    }
    c->r[0] = saved_r0; c->pc = saved_pc; c->cycles = saved_cycles;
    c->halted = saved_halted; c->trap_code = saved_trap;
    c->zf = saved_zf; c->prev_tload = saved_prev;
    return 0;
}

int holle_vm_qhal_self_test(HolleQhalStats *out)
{
    int rc = 0;
    if (holle_vm_probe_liquid_branch(1u) != 0) { rc = -1; }
    if (holle_vm_probe_liquid_branch(0u) != 0) { rc = -1; }
    if (g_qhal.mode != HOLLE_QHAL_MODE_CLASSICAL) { rc = -1; }
    if (g_qhal.classical_fallbacks < 2u || g_qhal.liquid_branches < 2u) { rc = -1; }
    if (g_qhal.transport != &g_null_qpu) { rc = -1; }
    if (out != 0) { holle_vm_qhal_stats(out); }
    return rc;
}

void holle_vm_wipe_state(void)
{
    /* Wipe cluster tensors, registers and page tables after the arena pages
     * have been scrubbed by secure_ram_wipe(). */
    vm_zero(g_clusters, sizeof(g_clusters));
    vm_zero(&g_qhal, sizeof(g_qhal));
    g_pool_used = 0;
    g_initialized = 0;
}
