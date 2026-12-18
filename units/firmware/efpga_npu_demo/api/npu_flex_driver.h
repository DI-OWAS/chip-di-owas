/* ===============================================================================================
 * units/firmware/efpga_npu_demo/api/npu_flex_driver.h
 * Bare-Metal C99 Driver & Multi-Layer Network Runner for Flex CNN (flex.bin)
 * =============================================================================================== */

#ifndef NPU_FLEX_DRIVER_H
#define NPU_FLEX_DRIVER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "npu_flex_regs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NPU_FLEX_OK                       0
#define NPU_FLEX_ERR_PARAM               -1
#define NPU_FLEX_ERR_ALIGN               -2
#define NPU_FLEX_ERR_WINDOW              -3
#define NPU_FLEX_ERR_DIM                 -4

typedef int (*npu_flex_wait_fn_t)(void *ctx);

/* Single-layer descriptor with explicit input and output buffer pointers. */
typedef struct {
    uint32_t act_base;     /* 64B-aligned input tensor (owns 4 MB / 32 MB upper-bit windows) */
    uint32_t out_base;     /* 64B-aligned output tensor (same 4 MB window as act_base) */
    uint32_t weight_base;  /* 32B-aligned packed weights (same 32 MB window as act_base) */
    uint32_t bias_base;    /* 32B-aligned INT32 bias array (same 4 MB window as act_base) */
    uint32_t quant_base;   /* 32B-aligned reversed-order requant words (same 4 MB window) */
    uint32_t lut_base;     /* 256B-aligned 256-entry LUT (same 4 MB window; 0 if LUT_EN=0) */
    uint16_t img_h;        /* Input height (1..511) */
    uint16_t img_w;        /* Input width  (1..511) */
    uint16_t cin;          /* Input channels (1..2047) */
    uint16_t cout_groups;  /* Output channel groups (cout = cout_groups * 8) */
    uint32_t mode_flags;   /* OR of NPU_FLEX_CFG_{MODE_1X1, LUT_EN, POOL_S2, POOL_S1} */
} npu_flex_layer_t;

/* Per-layer entry for npu_flex_run_net() (act_base / out_base ping-pong automatically). */
typedef struct {
    uint32_t weight_base;
    uint32_t bias_base;
    uint32_t quant_base;
    uint32_t lut_base;
    uint16_t img_h;
    uint16_t img_w;
    uint16_t cin;
    uint16_t cout_groups;
    uint32_t mode_flags;
} npu_flex_net_layer_t;

static inline uint32_t npu_flex_w_stride(uint32_t width) {
    uint32_t s = NPU_FLEX_MIN_W_STRIDE;
    while (s < width) {
        s <<= 1U;
    }
    return s;
}

static inline uint32_t npu_flex_total_passes(uint32_t cin, uint32_t mode_flags) {
    if ((mode_flags & NPU_FLEX_CFG_MODE_1X1) != 0U) {
        return (cin + (NPU_FLEX_1X1_CH_PER_PASS - 1U)) / NPU_FLEX_1X1_CH_PER_PASS;
    }
    return ((NPU_FLEX_3X3_TAPS * cin) + (NPU_FLEX_3X3_TAPS_PER_PASS - 1U)) /
           NPU_FLEX_3X3_TAPS_PER_PASS;
}

static inline uint32_t npu_flex_weight_group_bytes(uint32_t cin, uint32_t mode_flags) {
    uint32_t passes = npu_flex_total_passes(cin, mode_flags);
    uint32_t bpp = ((mode_flags & NPU_FLEX_CFG_MODE_1X1) != 0U)
                       ? NPU_FLEX_1X1_PASS_WEIGHT_BYTES
                       : NPU_FLEX_3X3_PASS_WEIGHT_BYTES;
    return passes * bpp;
}

static inline uint32_t npu_flex_out_ch_stride_bytes(uint32_t img_h, uint32_t img_w,
                                                    uint32_t mode_flags) {
    uint32_t out_h = ((mode_flags & NPU_FLEX_CFG_POOL_S2) != 0U) ? ((img_h + 1U) >> 1U) : img_h;
    uint32_t out_w = ((mode_flags & NPU_FLEX_CFG_POOL_S2) != 0U) ? ((img_w + 1U) >> 1U) : img_w;
    uint32_t strips = (out_h + (NPU_FLEX_STRIP_ROWS - 1U)) / NPU_FLEX_STRIP_ROWS;
    return strips * npu_flex_w_stride(out_w) * NPU_FLEX_WORD_BYTES;
}

static inline int npu_flex_validate_layer(const npu_flex_layer_t *l) {
    if (l == NULL) {
        return NPU_FLEX_ERR_PARAM;
    }
    if ((l->img_h == 0U) || (l->img_w == 0U) || (l->cin == 0U) || (l->cout_groups == 0U) ||
        (l->img_h > NPU_FLEX_MAX_IMG_DIM) || (l->img_w > NPU_FLEX_MAX_IMG_DIM) ||
        (l->cin > NPU_FLEX_MAX_CIN)) {
        return NPU_FLEX_ERR_DIM;
    }
    if (((l->act_base    & NPU_FLEX_ACT_ALIGN_MASK)    != 0U) ||
        ((l->out_base    & NPU_FLEX_OUT_ALIGN_MASK)    != 0U) ||
        ((l->weight_base & NPU_FLEX_WEIGHT_ALIGN_MASK) != 0U) ||
        ((l->bias_base   & NPU_FLEX_BIAS_ALIGN_MASK)   != 0U) ||
        ((l->quant_base  & NPU_FLEX_QUANT_ALIGN_MASK)  != 0U)) {
        return NPU_FLEX_ERR_ALIGN;
    }
    if (((l->mode_flags & NPU_FLEX_CFG_LUT_EN) != 0U) &&
        ((l->lut_base & NPU_FLEX_LUT_ALIGN_MASK) != 0U)) {
        return NPU_FLEX_ERR_ALIGN;
    }

    uint32_t w4  = l->act_base & NPU_FLEX_4MB_WINDOW_MASK;
    uint32_t w32 = l->act_base & NPU_FLEX_32MB_WINDOW_MASK;
    if (((l->weight_base & NPU_FLEX_32MB_WINDOW_MASK) != w32) ||
        ((l->out_base    & NPU_FLEX_4MB_WINDOW_MASK)  != w4)  ||
        ((l->bias_base   & NPU_FLEX_4MB_WINDOW_MASK)  != w4)  ||
        ((l->quant_base  & NPU_FLEX_4MB_WINDOW_MASK)  != w4)) {
        return NPU_FLEX_ERR_WINDOW;
    }
    if (((l->mode_flags & NPU_FLEX_CFG_LUT_EN) != 0U) &&
        ((l->lut_base & NPU_FLEX_4MB_WINDOW_MASK) != w4)) {
        return NPU_FLEX_ERR_WINDOW;
    }
    return NPU_FLEX_OK;
}

/* Execute one complete Flex CNN layer across all spatial 16x16 tiles and output channel groups. */
static inline int npu_flex_run_layer(uintptr_t slot_base,
                                     const npu_flex_layer_t *l,
                                     npu_flex_wait_fn_t wait_fn,
                                     void *wait_ctx) {
    int rc = npu_flex_validate_layer(l);
    if (rc != NPU_FLEX_OK) {
        return rc;
    }
    if (wait_fn == NULL) {
        return NPU_FLEX_ERR_PARAM;
    }

    npu_flex_mmio_t *regs = NPU_FLEX_REGS(slot_base);
    uint32_t passes = npu_flex_total_passes(l->cin, l->mode_flags);
    uint32_t w_grp_bytes = npu_flex_weight_group_bytes(l->cin, l->mode_flags);
    uint32_t out_grp_bytes = npu_flex_out_ch_stride_bytes(l->img_h, l->img_w, l->mode_flags) *
                             NPU_FLEX_OUT_GROUP_CH;
    uint32_t tiles_x = (l->img_w + (NPU_FLEX_TILE_SIZE - 1U)) / NPU_FLEX_TILE_SIZE;
    uint32_t tiles_y = (l->img_h + (NPU_FLEX_TILE_SIZE - 1U)) / NPU_FLEX_TILE_SIZE;
    if ((tiles_x > (NPU_FLEX_MAX_TILE_IDX + 1U)) || (tiles_y > (NPU_FLEX_MAX_TILE_IDX + 1U))) {
        return NPU_FLEX_ERR_DIM;
    }

    /* Program static base addresses once per layer */
    regs->ACT_BASE = l->act_base;
    if ((l->mode_flags & NPU_FLEX_CFG_LUT_EN) != 0U) {
        regs->LUT_BASE = l->lut_base;
    }

    for (uint32_t ty = 0U; ty < tiles_y; ty++) {
        for (uint32_t tx = 0U; tx < tiles_x; tx++) {
            uint32_t geom = npu_flex_pack_geom(tx, ty, l->img_w, l->img_h, l->cin);
            uint32_t cfg  = npu_flex_pack_config(l->mode_flags, passes,
                                                 tx, ty, l->img_w, l->img_h, l->cin);
            regs->GEOM = geom;

            for (uint32_t cg = 0U; cg < l->cout_groups; cg++) {
                regs->WEIGHT_BASE = l->weight_base + (cg * w_grp_bytes);
                regs->OUT_BASE    = l->out_base    + (cg * out_grp_bytes);
                regs->BIAS_BASE   = l->bias_base   + (cg * NPU_FLEX_GROUP_BIAS_BYTES);
                regs->QUANT_BASE  = l->quant_base  + (cg * NPU_FLEX_GROUP_QUANT_BYTES);
                __asm__ volatile("fence" ::: "memory");
                regs->CONFIG = cfg;

                rc = wait_fn(wait_ctx);
                if (rc != NPU_FLEX_OK) {
                    return rc;
                }
            }
        }
    }
    return NPU_FLEX_OK;
}

/* Execute a sequential multi-layer Flex CNN network, automatically ping-ponging buf_a <-> buf_b.
 * Input tensor must be preloaded in buf_a. On return, *out_final_buf points to the buffer
 * holding the final layer's output (buf_b for odd num_layers, buf_a for even num_layers).
 */
static inline int npu_flex_run_net(uintptr_t slot_base,
                                   const npu_flex_net_layer_t *layers,
                                   size_t num_layers,
                                   uint32_t buf_a,
                                   uint32_t buf_b,
                                   npu_flex_wait_fn_t wait_fn,
                                   void *wait_ctx,
                                   uint32_t *out_final_buf,
                                   uint32_t *out_layer_cycles) {
    if ((layers == NULL) || (num_layers == 0U)) {
        return NPU_FLEX_ERR_PARAM;
    }

    uint32_t cur_in  = buf_a;
    uint32_t cur_out = buf_b;

    for (size_t i = 0U; i < num_layers; i++) {
        npu_flex_layer_t l = {
            .act_base    = cur_in,
            .out_base    = cur_out,
            .weight_base = layers[i].weight_base,
            .bias_base   = layers[i].bias_base,
            .quant_base  = layers[i].quant_base,
            .lut_base    = layers[i].lut_base,
            .img_h       = layers[i].img_h,
            .img_w       = layers[i].img_w,
            .cin         = layers[i].cin,
            .cout_groups = layers[i].cout_groups,
            .mode_flags  = layers[i].mode_flags,
        };

        uint32_t t0 = 0U;
        if (out_layer_cycles != NULL) {
            __asm__ volatile("csrr %0, mcycle" : "=r"(t0));
        }

        int rc = npu_flex_run_layer(slot_base, &l, wait_fn, wait_ctx);
        if (rc != NPU_FLEX_OK) {
            return rc;
        }

        if (out_layer_cycles != NULL) {
            uint32_t t1 = 0U;
            __asm__ volatile("csrr %0, mcycle" : "=r"(t1));
            out_layer_cycles[i] = t1 - t0;
        }

        uint32_t tmp = cur_in;
        cur_in = cur_out;
        cur_out = tmp;
    }

    if (out_final_buf != NULL) {
        *out_final_buf = cur_in;
    }
    return NPU_FLEX_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* NPU_FLEX_DRIVER_H */
