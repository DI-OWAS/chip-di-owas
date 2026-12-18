/* ===============================================================================================
 * units/firmware/efpga_npu_demo/api/npu_xfmr_regs.h
 * Transformer / GEMM Soft-Logic (transformer.bin) — AXI4-Lite Register Map & Pointer Contract
 *
 * Base address on DI-OWAS: OWAS_EFPGA_SLOT_BASE (0xF100_0000).
 *
 * AXI4-Lite CSR Layout (9 x 32-bit registers):
 *   Offset | Register        | Mode | Pointer / Field Ownership
 *   -------+-----------------+------+------------------------------------------------------------
 *   0x00   | REG_CTRL        | RW   | Write: flags/tiling/START[0]; Read: {DONE[31], BUSY[30], 0}
 *   0x04   | REG_DIM_MN      | WO   | [15:0] CFG_M, [31:16] CFG_N
 *   0x08   | REG_DIM_KTILE   | WO   | [7:0] K_VALID[7:0], [15:8] K_CHUNK_IDX, [23:16] TILE_M, [31:24] TILE_N
 *   0x0C   | REG_ACT_BASE    | WO   | [31:2] 4B-aligned matrix A base; OWNS shared [31:25] (32 MB)
 *   0x10   | REG_WEIGHT_BASE | WO   | [24:2] 4B-aligned matrix B base (upper [31:25] from ACT_BASE)
 *   0x14   | REG_OUT_BASE    | WO   | [24:2] 4B-aligned matrix C base (upper [31:25] from ACT_BASE)
 *   0x18   | REG_BIAS_BASE   | WO   | [24:2] 4B-aligned bias base     (upper [31:25] from ACT_BASE; 0 = ZERO_BIAS)
 *   0x1C   | REG_QUANT_BASE  | WO   | [24:2] 4B-aligned quant base    (upper [31:25] from ACT_BASE)
 *   0x20   | REG_LUT_BASE    | WO   | [24:2] 4B-aligned LUT base      (upper [31:25] from ACT_BASE)
 *
 * Shared Upper-Address Window Rule (hardware reconstructs full 32-bit DMA addresses):
 *   - WEIGHT/OUT/BIAS/QUANT/LUT DMA addr = { ACT_BASE[31:25], REG_x_BASE[24:2], 2'b00 }
 *   - All active pointers must lie inside the same 32 MB aligned window as ACT_BASE.
 * =============================================================================================== */

#ifndef NPU_XFMR_REGS_H
#define NPU_XFMR_REGS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* AXI4-Lite byte offsets relative to slot_base (0xF100_0000) */
#define NPU_XFMR_REG_CTRL                0x00U
#define NPU_XFMR_REG_DIM_MN              0x04U
#define NPU_XFMR_REG_DIM_KTILE           0x08U
#define NPU_XFMR_REG_ACT_BASE            0x0CU
#define NPU_XFMR_REG_WEIGHT_BASE         0x10U
#define NPU_XFMR_REG_OUT_BASE            0x14U
#define NPU_XFMR_REG_BIAS_BASE           0x18U
#define NPU_XFMR_REG_QUANT_BASE          0x1CU
#define NPU_XFMR_REG_LUT_BASE            0x20U

/* Typed MMIO view for direct AXI-Lite register access */
typedef volatile struct __attribute__((packed, aligned(4))) {
    uint32_t CTRL;         /* 0x00 (RW): Control/tiling/start write; DONE[31]/BUSY[30] read */
    uint32_t DIM_MN;       /* 0x04 (WO): [15:0] M, [31:16] N */
    uint32_t DIM_KTILE;    /* 0x08 (WO): K_VALID[7:0], K_CHUNK_IDX, TILE_M, TILE_N */
    uint32_t ACT_BASE;     /* 0x0C (WO): [31:2] 4B-aligned A base (owns shared [31:25]) */
    uint32_t WEIGHT_BASE;  /* 0x10 (WO): [24:2] 4B-aligned B base (32 MB window) */
    uint32_t OUT_BASE;     /* 0x14 (WO): [24:2] 4B-aligned C base (32 MB window) */
    uint32_t BIAS_BASE;    /* 0x18 (WO): [24:2] 4B-aligned bias base (0 = ZERO_BIAS) */
    uint32_t QUANT_BASE;   /* 0x1C (WO): [24:2] 4B-aligned requant config base */
    uint32_t LUT_BASE;     /* 0x20 (WO): [24:2] 4B-aligned 256-entry LUT base */
} npu_xfmr_mmio_t;

#define NPU_XFMR_REGS(slot_base)         ((npu_xfmr_mmio_t *)(uintptr_t)(slot_base))

/* -----------------------------------------------------------------------------------------------
 * Pointer Alignment & Shared Upper-Address Window Constants
 * ----------------------------------------------------------------------------------------------- */
#define NPU_XFMR_ALIGN_BYTES             4U
#define NPU_XFMR_ALIGN_MASK              (NPU_XFMR_ALIGN_BYTES - 1U)
#define NPU_XFMR_32MB_WINDOW_MASK        0xFE000000U  /* Shared bits [31:25] from ACT_BASE */

/* -----------------------------------------------------------------------------------------------
 * REG_CTRL (0x00) Bitfields
 * ----------------------------------------------------------------------------------------------- */
#define NPU_XFMR_CTRL_START              (1U << 0)    /* Launch GEMM chunk/tile (W1P) */
#define NPU_XFMR_CTRL_START_DRAIN        (1U << 1)    /* Manual drain trigger when AUTO_DRAIN=0 */
#define NPU_XFMR_CTRL_AUTO_DRAIN         (1U << 2)    /* Drain & requantize automatically on final K chunk */
#define NPU_XFMR_CTRL_ACC_CONT           (1U << 3)    /* Keep accumulating partial sums from prior K chunk */
#define NPU_XFMR_CTRL_SKIP_ACT_LOAD      (1U << 4)    /* Reuse matrix A already pinned in activation SRAM */
#define NPU_XFMR_CTRL_LUT_EN             (1U << 5)    /* Enable 256-entry INT8 post-requant LUT (GELU/SiLU) */
#define NPU_XFMR_CTRL_CAUSAL_MASK_EN     (1U << 6)    /* Force output to -128 where col > row (pre-LUT) */
#define NPU_XFMR_CTRL_ZERO_BIAS          (1U << 7)    /* Skip bias DMA fetch and inject 0 */
#define NPU_XFMR_CTRL_N_BLKS_M1_SHIFT    8U           /* [10:8]  (N_blocks_in_tile - 1), 0..7 */
#define NPU_XFMR_CTRL_N_BLKS_M1_MASK     0x7U
#define NPU_XFMR_CTRL_AUTO_TN_EN         (1U << 11)   /* Auto-step N-tiles in hardware */
#define NPU_XFMR_CTRL_K_PASSES_M1_SHIFT  12U          /* [18:12] (ceil(k_valid/8) - 1), 0..127 */
#define NPU_XFMR_CTRL_K_PASSES_M1_MASK   0x7FU
#define NPU_XFMR_CTRL_FORCE_FULL_N       (1U << 19)
#define NPU_XFMR_CTRL_K_VALID_HI_SHIFT   20U          /* [22:20] K_VALID[10:8] */
#define NPU_XFMR_CTRL_K_VALID_HI_MASK    0x7U
#define NPU_XFMR_CTRL_COMPACT_M1_EN      (1U << 23)   /* Stride-1 decode layout when M == 1 */

#define NPU_XFMR_STATUS_BUSY             (1U << 30)   /* Read bit 30 */
#define NPU_XFMR_STATUS_DONE             (1U << 31)   /* Read bit 31 */

/* -----------------------------------------------------------------------------------------------
 * REG_DIM_MN (0x04) & REG_DIM_KTILE (0x08) Bitfields
 * ----------------------------------------------------------------------------------------------- */
#define NPU_XFMR_DIM_M_SHIFT             0U
#define NPU_XFMR_DIM_N_SHIFT             16U
#define NPU_XFMR_DIM_16B_MASK            0xFFFFU

#define NPU_XFMR_KTILE_K_LO_SHIFT        0U
#define NPU_XFMR_KTILE_K_IDX_SHIFT       8U
#define NPU_XFMR_KTILE_TILE_M_SHIFT      16U
#define NPU_XFMR_KTILE_TILE_N_SHIFT      24U
#define NPU_XFMR_BYTE_MASK               0xFFU

/* Tiling & Adaptive K-Chunk Geometry Constants */
#define NPU_XFMR_WORD_BYTES              4U
#define NPU_XFMR_TILE_M_SIZE             32U          /* Max rows per M-tile */
#define NPU_XFMR_TILE_N_SIZE             64U          /* Max cols per N-tile (8 blocks x 8 cols) */
#define NPU_XFMR_N_BLOCK_COLS            8U           /* Systolic array width */
#define NPU_XFMR_K_PASS_SIZE             8U           /* Systolic array height */
#define NPU_XFMR_PASS_BLOCK_WEIGHT_BYTES 64U          /* 16 words per (k_pass, n_block) */
#define NPU_XFMR_NTILE_BIAS_BYTES        (NPU_XFMR_TILE_N_SIZE * NPU_XFMR_WORD_BYTES)  /* 256 B */
#define NPU_XFMR_NTILE_QUANT_BYTES       (NPU_XFMR_TILE_N_SIZE * NPU_XFMR_WORD_BYTES)  /* 256 B */

#define NPU_XFMR_K_CHUNK_M_TIER1         4U
#define NPU_XFMR_K_CHUNK_M_TIER2         8U
#define NPU_XFMR_K_CHUNK_M_TIER3         16U
#define NPU_XFMR_K_CHUNK_M_LE_4          1024U
#define NPU_XFMR_K_CHUNK_M_LE_8          512U
#define NPU_XFMR_K_CHUNK_M_LE_16         256U
#define NPU_XFMR_K_CHUNK_M_GT_16         128U

/* Bitfield packing helpers */
static inline uint32_t npu_xfmr_pack_dim_mn(uint32_t m_dim, uint32_t n_dim) {
    return ((m_dim & NPU_XFMR_DIM_16B_MASK) << NPU_XFMR_DIM_M_SHIFT) |
           ((n_dim & NPU_XFMR_DIM_16B_MASK) << NPU_XFMR_DIM_N_SHIFT);
}

static inline uint32_t npu_xfmr_pack_dim_ktile(uint32_t k_valid, uint32_t k_chunk_idx,
                                               uint32_t tile_m, uint32_t tile_n) {
    return ((k_valid     & NPU_XFMR_BYTE_MASK) << NPU_XFMR_KTILE_K_LO_SHIFT)   |
           ((k_chunk_idx & NPU_XFMR_BYTE_MASK) << NPU_XFMR_KTILE_K_IDX_SHIFT)  |
           ((tile_m      & NPU_XFMR_BYTE_MASK) << NPU_XFMR_KTILE_TILE_M_SHIFT) |
           ((tile_n      & NPU_XFMR_BYTE_MASK) << NPU_XFMR_KTILE_TILE_N_SHIFT);
}

#ifdef __cplusplus
}
#endif

#endif /* NPU_XFMR_REGS_H */
