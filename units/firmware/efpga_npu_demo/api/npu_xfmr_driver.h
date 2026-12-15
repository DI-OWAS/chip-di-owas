/* ===============================================================================================
 * units/firmware/efpga_npu_demo/api/npu_xfmr_driver.h
 * Bare-Metal C99 Driver & Multi-Layer Network Runner for Transformer / GEMM (transformer.bin)
 * =============================================================================================== */

#ifndef NPU_XFMR_DRIVER_H
#define NPU_XFMR_DRIVER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "npu_xfmr_regs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NPU_XFMR_OK                       0
#define NPU_XFMR_ERR_PARAM               -1
#define NPU_XFMR_ERR_ALIGN               -2
#define NPU_XFMR_ERR_WINDOW              -3
#define NPU_XFMR_ERR_DIM                 -4

typedef int (*npu_xfmr_wait_fn_t)(void *ctx);

/* Single GEMM job descriptor: C[M, N] = requant(A[M, K] @ B[K, N] + bias[N]) */
typedef struct {
    uint32_t act_base;     /* 4B-aligned A[M, K] base (owns shared 32 MB window [31:25]) */
    uint32_t weight_base;  /* 4B-aligned packed B[K, N] base (same 32 MB window) */
    uint32_t out_base;     /* 4B-aligned C[M, N] base (same 32 MB window) */
    uint32_t bias_base;    /* 4B-aligned INT32 bias base (set 0 to enable ZERO_BIAS) */
    uint32_t quant_base;   /* 4B-aligned reversed-order requant words (same 32 MB window) */
    uint32_t lut_base;     /* 4B-aligned 256-entry LUT base (ignored when lut_en=false) */
    uint16_t m_dim;        /* Matrix rows M */
    uint16_t k_dim;        /* Inner dimension K */
    uint16_t n_dim;        /* Output columns N */
    bool     lut_en;       /* Enable 256-entry INT8 LUT (e.g. GELU / SiLU / Exp) */
    bool     causal_mask;  /* Force output = -128 where col > row (pre-LUT) */
    bool     skip_act_load;/* Reuse matrix A pinned in SRAM (single M-tile & K-chunk only) */
    bool     compact_m1;   /* Compact stride-1 decode layout when M == 1 */
} npu_xfmr_gemm_t;

/* Per-layer entry for npu_xfmr_run_net() (act_base / out_base ping-pong automatically). */
typedef struct {
    uint32_t weight_base;
    uint32_t bias_base;
    uint32_t quant_base;
    uint32_t lut_base;
    uint16_t m_dim;
    uint16_t k_dim;
    uint16_t n_dim;
    bool     lut_en;
    bool     causal_mask;
    bool     compact_m1;
} npu_xfmr_net_layer_t;

static inline uint32_t npu_xfmr_k_chunk_max(uint32_t m_dim) {
    if (m_dim <= NPU_XFMR_K_CHUNK_M_TIER1) { return NPU_XFMR_K_CHUNK_M_LE_4;  }
    if (m_dim <= NPU_XFMR_K_CHUNK_M_TIER2) { return NPU_XFMR_K_CHUNK_M_LE_8;  }
    if (m_dim <= NPU_XFMR_K_CHUNK_M_TIER3) { return NPU_XFMR_K_CHUNK_M_LE_16; }
    return NPU_XFMR_K_CHUNK_M_GT_16;
}

static inline int npu_xfmr_validate_gemm(const npu_xfmr_gemm_t *g) {
    if (g == NULL) {
        return NPU_XFMR_ERR_PARAM;
    }
    if ((g->m_dim == 0U) || (g->k_dim == 0U) || (g->n_dim == 0U)) {
        return NPU_XFMR_ERR_DIM;
    }
    if (g->compact_m1 && (g->m_dim != 1U)) {
        return NPU_XFMR_ERR_PARAM;
    }
    if (((g->act_base    & NPU_XFMR_ALIGN_MASK) != 0U) ||
        ((g->weight_base & NPU_XFMR_ALIGN_MASK) != 0U) ||
        ((g->out_base    & NPU_XFMR_ALIGN_MASK) != 0U) ||
        ((g->quant_base  & NPU_XFMR_ALIGN_MASK) != 0U)) {
        return NPU_XFMR_ERR_ALIGN;
    }
    if ((g->bias_base != 0U) && ((g->bias_base & NPU_XFMR_ALIGN_MASK) != 0U)) {
        return NPU_XFMR_ERR_ALIGN;
    }
    if (g->lut_en && ((g->lut_base & NPU_XFMR_ALIGN_MASK) != 0U)) {
        return NPU_XFMR_ERR_ALIGN;
    }

    uint32_t w32 = g->act_base & NPU_XFMR_32MB_WINDOW_MASK;
    if (((g->weight_base & NPU_XFMR_32MB_WINDOW_MASK) != w32) ||
        ((g->out_base    & NPU_XFMR_32MB_WINDOW_MASK) != w32) ||
        ((g->quant_base  & NPU_XFMR_32MB_WINDOW_MASK) != w32)) {
        return NPU_XFMR_ERR_WINDOW;
    }
    if ((g->bias_base != 0U) && ((g->bias_base & NPU_XFMR_32MB_WINDOW_MASK) != w32)) {
        return NPU_XFMR_ERR_WINDOW;
    }
    if (g->lut_en && ((g->lut_base & NPU_XFMR_32MB_WINDOW_MASK) != w32)) {
        return NPU_XFMR_ERR_WINDOW;
    }
    return NPU_XFMR_OK;
}

/* Execute one complete INT8 GEMM across all M-tiles, N-tiles, and adaptive K-chunks. */
static inline int npu_xfmr_run_gemm(uintptr_t slot_base,
                                    const npu_xfmr_gemm_t *g,
                                    npu_xfmr_wait_fn_t wait_fn,
                                    void *wait_ctx) {
    int rc = npu_xfmr_validate_gemm(g);
    if (rc != NPU_XFMR_OK) {
        return rc;
    }
    if (wait_fn == NULL) {
        return NPU_XFMR_ERR_PARAM;
    }

    npu_xfmr_mmio_t *regs = NPU_XFMR_REGS(slot_base);
    uint32_t k_chunk_max = npu_xfmr_k_chunk_max(g->m_dim);
    uint32_t num_tm = (g->m_dim + (NPU_XFMR_TILE_M_SIZE - 1U)) / NPU_XFMR_TILE_M_SIZE;
    uint32_t num_tn = (g->n_dim + (NPU_XFMR_TILE_N_SIZE - 1U)) / NPU_XFMR_TILE_N_SIZE;
    uint32_t num_kc = (g->k_dim + (k_chunk_max - 1U)) / k_chunk_max;
    bool zero_bias  = (g->bias_base == 0U);

    regs->DIM_MN     = npu_xfmr_pack_dim_mn(g->m_dim, g->n_dim);
    regs->ACT_BASE   = g->act_base;
    regs->OUT_BASE   = g->out_base;
    if (!zero_bias) {
        regs->BIAS_BASE = g->bias_base;
    }
    regs->QUANT_BASE = g->quant_base;
    if (g->lut_en) {
        regs->LUT_BASE = g->lut_base;
    }

    uint32_t base_flags = (g->lut_en      ? NPU_XFMR_CTRL_LUT_EN          : 0U) |
                          (g->causal_mask ? NPU_XFMR_CTRL_CAUSAL_MASK_EN  : 0U) |
                          (zero_bias      ? NPU_XFMR_CTRL_ZERO_BIAS       : 0U) |
                          (g->compact_m1  ? NPU_XFMR_CTRL_COMPACT_M1_EN   : 0U);

    for (uint32_t tm = 0U; tm < num_tm; tm++) {
        uint32_t w_cursor = g->weight_base;

        for (uint32_t tn = 0U; tn < num_tn; tn++) {
            uint32_t n_start = tn * NPU_XFMR_TILE_N_SIZE;
            uint32_t n_rem   = g->n_dim - n_start;
            uint32_t n_tile  = (n_rem < NPU_XFMR_TILE_N_SIZE) ? n_rem : NPU_XFMR_TILE_N_SIZE;
            uint32_t n_blks  = (n_tile + (NPU_XFMR_N_BLOCK_COLS - 1U)) / NPU_XFMR_N_BLOCK_COLS;

            for (uint32_t kc = 0U; kc < num_kc; kc++) {
                uint32_t k_start     = kc * k_chunk_max;
                uint32_t k_chunk_idx = k_start / NPU_XFMR_K_CHUNK_M_GT_16;
                uint32_t k_rem       = g->k_dim - k_start;
                uint32_t k_valid     = (k_rem < k_chunk_max) ? k_rem : k_chunk_max;
                uint32_t k_passes    = (k_valid + (NPU_XFMR_K_PASS_SIZE - 1U)) / NPU_XFMR_K_PASS_SIZE;
                uint32_t chunk_w_bytes = k_passes * n_blks * NPU_XFMR_PASS_BLOCK_WEIGHT_BYTES;

                bool is_first_kc = (kc == 0U);
                bool is_last_kc  = (kc == (num_kc - 1U));
                bool skip_act    = (num_kc == 1U) && (g->skip_act_load || (tn > 0U));

                uint32_t ctrl = NPU_XFMR_CTRL_START |
                                base_flags |
                                (is_last_kc   ? NPU_XFMR_CTRL_AUTO_DRAIN    : 0U) |
                                (!is_first_kc ? NPU_XFMR_CTRL_ACC_CONT      : 0U) |
                                (skip_act     ? NPU_XFMR_CTRL_SKIP_ACT_LOAD : 0U) |
                                (((n_blks - 1U)   & NPU_XFMR_CTRL_N_BLKS_M1_MASK)   << NPU_XFMR_CTRL_N_BLKS_M1_SHIFT) |
                                (((k_passes - 1U) & NPU_XFMR_CTRL_K_PASSES_M1_MASK) << NPU_XFMR_CTRL_K_PASSES_M1_SHIFT) |
                                (((k_valid >> 8U) & NPU_XFMR_CTRL_K_VALID_HI_MASK)  << NPU_XFMR_CTRL_K_VALID_HI_SHIFT);

                regs->WEIGHT_BASE = w_cursor;
                regs->DIM_KTILE   = npu_xfmr_pack_dim_ktile(k_valid, k_chunk_idx, tm, tn);
                __asm__ volatile("fence" ::: "memory");
                regs->CTRL = ctrl;

                rc = wait_fn(wait_ctx);
                if (rc != NPU_XFMR_OK) {
                    return rc;
                }
                w_cursor += chunk_w_bytes;
            }
        }
    }
    return NPU_XFMR_OK;
}

/* Execute a sequential multi-layer Transformer / MLP network, ping-ponging buf_a <-> buf_b.
 * Input matrix must be preloaded in buf_a. On return, *out_final_buf points to whichever
 * buffer holds the final layer's output.
 */
static inline int npu_xfmr_run_net(uintptr_t slot_base,
                                   const npu_xfmr_net_layer_t *layers,
                                   size_t num_layers,
                                   uint32_t buf_a,
                                   uint32_t buf_b,
                                   npu_xfmr_wait_fn_t wait_fn,
                                   void *wait_ctx,
                                   uint32_t *out_final_buf,
                                   uint32_t *out_layer_cycles) {
    if ((layers == NULL) || (num_layers == 0U)) {
        return NPU_XFMR_ERR_PARAM;
    }

    uint32_t cur_in  = buf_a;
    uint32_t cur_out = buf_b;

    for (size_t i = 0U; i < num_layers; i++) {
        npu_xfmr_gemm_t job = {
            .act_base      = cur_in,
            .weight_base   = layers[i].weight_base,
            .out_base      = cur_out,
            .bias_base     = layers[i].bias_base,
            .quant_base    = layers[i].quant_base,
            .lut_base      = layers[i].lut_base,
            .m_dim         = layers[i].m_dim,
            .k_dim         = layers[i].k_dim,
            .n_dim         = layers[i].n_dim,
            .lut_en        = layers[i].lut_en,
            .causal_mask   = layers[i].causal_mask,
            .skip_act_load = false,
            .compact_m1    = layers[i].compact_m1,
        };

        uint32_t t0 = 0U;
        if (out_layer_cycles != NULL) {
            __asm__ volatile("csrr %0, mcycle" : "=r"(t0));
        }

        int rc = npu_xfmr_run_gemm(slot_base, &job, wait_fn, wait_ctx);
        if (rc != NPU_XFMR_OK) {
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
    return NPU_XFMR_OK;
}

#ifdef __cplusplus
}
#endif

#endif /* NPU_XFMR_DRIVER_H */
