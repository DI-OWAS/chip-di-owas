/* ===============================================================================================
 * units/firmware/efpga_npu_demo/api/npu_flex_regs.h
 * Flex CNN Soft-Logic (flex.bin) — AXI4-Lite Register Map & Pointer Contract
 *
 * Base address on DI-OWAS: OWAS_EFPGA_SLOT_BASE (0xF100_0000), write-only CSRs (read tied off).
 *
 * AXI4-Lite CSR Layout (8 x 32-bit write-only registers):
 *   Offset | Register        | Pointer / Field Ownership
 *   -------+-----------------+-------------------------------------------------------------------
 *   0x00   | REG_CONFIG      | Mode flags, TOTAL_PASSES[18:8], upper geometry MSBs[30:24], START[1]
 *   0x04   | REG_ACT_BASE    | [31:6]  64B-aligned activation base; OWNS shared [31:25] & [31:22]
 *   0x08   | REG_WEIGHT_BASE | [24:5]  32B-aligned weight base (upper [31:25] from REG_ACT_BASE)
 *   0x0C   | REG_OUT_BASE    | [21:6]  64B-aligned output base (upper [31:22] from REG_ACT_BASE)
 *   0x10   | REG_BIAS_BASE   | [21:5]  32B-aligned bias base   (upper [31:22] from REG_ACT_BASE)
 *   0x14   | REG_QUANT_BASE  | [21:5]  32B-aligned quant base  (upper [31:22] from REG_ACT_BASE)
 *   0x18   | REG_LUT_BASE    | [21:8] 256B-aligned LUT base    (upper [31:22] from REG_ACT_BASE)
 *   0x1C   | REG_GEOM        | TILE_X[3:0], TILE_Y[7:4], IMG_W[15:8], IMG_H[23:16], CIN[31:24]
 *
 * Shared Upper-Address Window Rules (hardware reconstructs full 32-bit DMA addresses):
 *   - WEIGHT DMA addr = { ACT_BASE[31:25], WEIGHT_BASE[24:5], 5'b0 }  -> same 32 MB window as ACT
 *   - OUT    DMA addr = { ACT_BASE[31:22], OUT_BASE[21:6],    6'b0 }  -> same  4 MB window as ACT
 *   - BIAS   DMA addr = { ACT_BASE[31:22], BIAS_BASE[21:5],   5'b0 }  -> same  4 MB window as ACT
 *   - QUANT  DMA addr = { ACT_BASE[31:22], QUANT_BASE[21:5],  5'b0 }  -> same  4 MB window as ACT
 *   - LUT    DMA addr = { ACT_BASE[31:22], LUT_BASE[21:8],    8'b0 }  -> same  4 MB window as ACT
 * =============================================================================================== */

#ifndef NPU_FLEX_REGS_H
#define NPU_FLEX_REGS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* AXI4-Lite byte offsets relative to slot_base (0xF100_0000) */
#define NPU_FLEX_REG_CONFIG              0x00U
#define NPU_FLEX_REG_ACT_BASE            0x04U
#define NPU_FLEX_REG_WEIGHT_BASE         0x08U
#define NPU_FLEX_REG_OUT_BASE            0x0CU
#define NPU_FLEX_REG_BIAS_BASE           0x10U
#define NPU_FLEX_REG_QUANT_BASE          0x14U
#define NPU_FLEX_REG_LUT_BASE            0x18U
#define NPU_FLEX_REG_GEOM                0x1CU

/* Typed MMIO view for direct AXI-Lite register writes */
typedef volatile struct __attribute__((packed, aligned(4))) {
    uint32_t CONFIG;       /* 0x00 (WO): Control, mode flags, TOTAL_PASSES, geometry MSBs */
    uint32_t ACT_BASE;     /* 0x04 (WO): [31:6]  64B-aligned input activation base (window owner) */
    uint32_t WEIGHT_BASE;  /* 0x08 (WO): [24:5]  32B-aligned weight base (32 MB window) */
    uint32_t OUT_BASE;     /* 0x0C (WO): [21:6]  64B-aligned output base (4 MB window) */
    uint32_t BIAS_BASE;    /* 0x10 (WO): [21:5]  32B-aligned INT32 bias base (4 MB window) */
    uint32_t QUANT_BASE;   /* 0x14 (WO): [21:5]  32B-aligned requant config base (4 MB window) */
    uint32_t LUT_BASE;     /* 0x18 (WO): [21:8] 256B-aligned 256-entry LUT base (4 MB window) */
    uint32_t GEOM;         /* 0x1C (WO): Tile coordinates and lower geometry bits */
} npu_flex_mmio_t;

#define NPU_FLEX_REGS(slot_base)         ((npu_flex_mmio_t *)(uintptr_t)(slot_base))

/* -----------------------------------------------------------------------------------------------
 * Pointer Alignment & Shared Upper-Address Window Constants
 * ----------------------------------------------------------------------------------------------- */
#define NPU_FLEX_ACT_ALIGN_BYTES         64U
#define NPU_FLEX_OUT_ALIGN_BYTES         64U
#define NPU_FLEX_WEIGHT_ALIGN_BYTES      32U
#define NPU_FLEX_BIAS_ALIGN_BYTES        32U
#define NPU_FLEX_QUANT_ALIGN_BYTES       32U
#define NPU_FLEX_LUT_ALIGN_BYTES         256U

#define NPU_FLEX_ACT_ALIGN_MASK          (NPU_FLEX_ACT_ALIGN_BYTES - 1U)
#define NPU_FLEX_OUT_ALIGN_MASK          (NPU_FLEX_OUT_ALIGN_BYTES - 1U)
#define NPU_FLEX_WEIGHT_ALIGN_MASK       (NPU_FLEX_WEIGHT_ALIGN_BYTES - 1U)
#define NPU_FLEX_BIAS_ALIGN_MASK         (NPU_FLEX_BIAS_ALIGN_BYTES - 1U)
#define NPU_FLEX_QUANT_ALIGN_MASK        (NPU_FLEX_QUANT_ALIGN_BYTES - 1U)
#define NPU_FLEX_LUT_ALIGN_MASK          (NPU_FLEX_LUT_ALIGN_BYTES - 1U)

#define NPU_FLEX_4MB_WINDOW_MASK         0xFFC00000U  /* Shared bits [31:22]: OUT/BIAS/QUANT/LUT */
#define NPU_FLEX_32MB_WINDOW_MASK        0xFE000000U  /* Shared bits [31:25]: WEIGHT */

/* -----------------------------------------------------------------------------------------------
 * REG_CONFIG (0x00) Bitfields
 * ----------------------------------------------------------------------------------------------- */
#define NPU_FLEX_CFG_AUTO_DRAIN          (1U << 0)    /* Automatically drain & requantize after compute */
#define NPU_FLEX_CFG_START               (1U << 1)    /* Launch tile execution (W1P) */
#define NPU_FLEX_CFG_START_DRAIN         (1U << 2)    /* Manual drain trigger when AUTO_DRAIN=0 (W1P) */
#define NPU_FLEX_CFG_MODE_1X1            (1U << 4)    /* 0 = 3x3 same-pad Conv2D, 1 = 1x1 pointwise */
#define NPU_FLEX_CFG_LUT_EN              (1U << 5)    /* Enable 256-entry INT8 post-requant LUT */
#define NPU_FLEX_CFG_POOL_S2             (1U << 6)    /* Fused 2x2 stride-2 MaxPool (halves H, W) */
#define NPU_FLEX_CFG_POOL_S1             (1U << 7)    /* Fused 2x2 stride-1 MaxPool */
#define NPU_FLEX_CFG_MODE_MASK           (NPU_FLEX_CFG_MODE_1X1 | NPU_FLEX_CFG_LUT_EN | \
                                          NPU_FLEX_CFG_POOL_S2  | NPU_FLEX_CFG_POOL_S1)

#define NPU_FLEX_CFG_PASSES_SHIFT        8U
#define NPU_FLEX_CFG_PASSES_MASK         0x7FFU       /* 11-bit TOTAL_PASSES [18:8] */
#define NPU_FLEX_CFG_CIN_HI_SHIFT        24U
#define NPU_FLEX_CFG_CIN_HI_MASK         0x7U         /* CIN[10:8] -> [26:24] */
#define NPU_FLEX_CFG_TILE_X_HI_SHIFT     27U          /* TILE_X[4] -> [27] */
#define NPU_FLEX_CFG_TILE_Y_HI_SHIFT     28U          /* TILE_Y[4] -> [28] */
#define NPU_FLEX_CFG_IMG_W_HI_SHIFT      29U          /* IMG_W[8]  -> [29] */
#define NPU_FLEX_CFG_IMG_H_HI_SHIFT      30U          /* IMG_H[8]  -> [30] */

/* -----------------------------------------------------------------------------------------------
 * REG_GEOM (0x1C) Bitfields
 * ----------------------------------------------------------------------------------------------- */
#define NPU_FLEX_GEOM_TILE_X_SHIFT       0U
#define NPU_FLEX_GEOM_TILE_Y_SHIFT       4U
#define NPU_FLEX_GEOM_TILE_LO_MASK       0xFU
#define NPU_FLEX_GEOM_IMG_W_SHIFT        8U
#define NPU_FLEX_GEOM_IMG_H_SHIFT        16U
#define NPU_FLEX_GEOM_CIN_SHIFT          24U
#define NPU_FLEX_GEOM_BYTE_MASK          0xFFU

/* Hardware geometry constants */
#define NPU_FLEX_TILE_SIZE               16U          /* 16x16 spatial output tile */
#define NPU_FLEX_STRIP_ROWS              4U           /* 4 vertical pixels packed per 32-bit word */
#define NPU_FLEX_MIN_W_STRIDE            16U          /* Minimum power-of-2 activation width stride */
#define NPU_FLEX_OUT_GROUP_CH            8U           /* 8 output channels computed per systolic pass */
#define NPU_FLEX_WORD_BYTES              4U
#define NPU_FLEX_3X3_TAPS                9U
#define NPU_FLEX_3X3_TAPS_PER_PASS       8U
#define NPU_FLEX_3X3_PASS_WEIGHT_BYTES   64U
#define NPU_FLEX_1X1_CH_PER_PASS         4U
#define NPU_FLEX_1X1_PASS_WEIGHT_BYTES   32U
#define NPU_FLEX_GROUP_BIAS_BYTES        (NPU_FLEX_OUT_GROUP_CH * NPU_FLEX_WORD_BYTES) /* 32 B */
#define NPU_FLEX_GROUP_QUANT_BYTES       (NPU_FLEX_OUT_GROUP_CH * NPU_FLEX_WORD_BYTES) /* 32 B */
#define NPU_FLEX_MAX_IMG_DIM             511U
#define NPU_FLEX_MAX_CIN                 2047U
#define NPU_FLEX_MAX_TILE_IDX            31U

/* Bitfield packing helpers */
static inline uint32_t npu_flex_pack_geom(uint32_t tile_x, uint32_t tile_y,
                                          uint32_t img_w, uint32_t img_h, uint32_t cin) {
    return ((tile_x & NPU_FLEX_GEOM_TILE_LO_MASK) << NPU_FLEX_GEOM_TILE_X_SHIFT) |
           ((tile_y & NPU_FLEX_GEOM_TILE_LO_MASK) << NPU_FLEX_GEOM_TILE_Y_SHIFT) |
           ((img_w  & NPU_FLEX_GEOM_BYTE_MASK)    << NPU_FLEX_GEOM_IMG_W_SHIFT)  |
           ((img_h  & NPU_FLEX_GEOM_BYTE_MASK)    << NPU_FLEX_GEOM_IMG_H_SHIFT)  |
           ((cin    & NPU_FLEX_GEOM_BYTE_MASK)    << NPU_FLEX_GEOM_CIN_SHIFT);
}

static inline uint32_t npu_flex_pack_config(uint32_t mode_flags, uint32_t total_passes,
                                            uint32_t tile_x, uint32_t tile_y,
                                            uint32_t img_w, uint32_t img_h, uint32_t cin) {
    return NPU_FLEX_CFG_AUTO_DRAIN |
           NPU_FLEX_CFG_START |
           (mode_flags & NPU_FLEX_CFG_MODE_MASK) |
           ((total_passes & NPU_FLEX_CFG_PASSES_MASK) << NPU_FLEX_CFG_PASSES_SHIFT) |
           (((cin    >> 8U) & NPU_FLEX_CFG_CIN_HI_MASK) << NPU_FLEX_CFG_CIN_HI_SHIFT) |
           (((tile_x >> 4U) & 1U) << NPU_FLEX_CFG_TILE_X_HI_SHIFT) |
           (((tile_y >> 4U) & 1U) << NPU_FLEX_CFG_TILE_Y_HI_SHIFT) |
           (((img_w  >> 8U) & 1U) << NPU_FLEX_CFG_IMG_W_HI_SHIFT) |
           (((img_h  >> 8U) & 1U) << NPU_FLEX_CFG_IMG_H_HI_SHIFT);
}

#ifdef __cplusplus
}
#endif

#endif /* NPU_FLEX_REGS_H */
