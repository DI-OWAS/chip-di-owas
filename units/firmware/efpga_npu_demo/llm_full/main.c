/* ===============================================================================================
 * units/firmware/efpga_npu_demo/llm_full/main.c
 * Bare-Metal Full 15.7M Pretrained Llama Chatbot (Veyra2-Mango-15M-Instruct, NEORV32 + OCTRAM)
 *
 * Executes the unpruned 8-layer GQA + SwiGLU Llama model (d_model=384, 6Q/2KV, head_dim=64,
 * d_ffn=1024, vocab=8192) on the Transformer NPU (transformer.bin) out of 64 MB OCTRAM:
 *   - PMP Region 0 (RW): 0x2008_0000 .. 0x2015_0000 (NPU activation arena)
 *   - PMP Region 1 (RO): 0x2015_0000 .. 0x210E_1000 (KV cache, SiLU LUTs, quant tables, 15 MB weights)
 *   - CPU-only arena:    0x210E_1000 .. 0x2180_0000 (embeddings, RMSNorm/RoPE/Exp, residual, work buf)
 *   - Real-silicon bitstream staging slot: BITSTREAM_ADDR=0x21800000 (outside both PMP regions)
 * =============================================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <owas_efpga_npu.h>
#include <npu_xfmr_regs.h>

#define DEMO_UART_FAST_BAUD        2500000
#define DEMO_UART_STD_BAUD         19200
#if SIM_FAST_UART
#define DEMO_BAUD_RATE             DEMO_UART_FAST_BAUD
#else
#define DEMO_BAUD_RATE             DEMO_UART_STD_BAUD
#endif

#ifndef BITSTREAM_ADDR
#define BITSTREAM_ADDR             0U
#endif
#ifndef BITSTREAM_BYTES
#define BITSTREAM_BYTES            0U
#endif
#ifndef MAX_NEW_TOKENS
#define MAX_NEW_TOKENS             0U
#endif

/* Veyra2-Mango-15M-Instruct architecture dimensions */
#define GPT_NUM_LAYERS             8U
#define GPT_D_MODEL                384U
#define GPT_N_HEADS                6U
#define GPT_N_KV                   2U
#define GPT_HEADS_PER_KV           (GPT_N_HEADS / GPT_N_KV)
#define GPT_HEAD_DIM               64U
#define GPT_D_QKV                  640U
#define GPT_D_FFN                  1024U
#define GPT_VOCAB_SIZE             8192U
#define GPT_MAX_SEQ                192U
#define GPT_EOS_TOK_0              0U
#define GPT_EOS_TOK_2              2U

/* Unified 24 MB OCTRAM memory map (all NPU pointers share the 32 MB window [31:25]) */
#define GPT_ACT_XN_BASE            (OWAS_OCTRAM_BASE + 0x00080000UL)
#define GPT_ACT_QKV_BASE           (OWAS_OCTRAM_BASE + 0x00092000UL)
#define GPT_ACT_SCORE_BASE         (OWAS_OCTRAM_BASE + 0x000B3000UL)
#define GPT_ACT_PROB_BASE          (OWAS_OCTRAM_BASE + 0x000BC000UL)
#define GPT_ACT_CTX_BASE           (OWAS_OCTRAM_BASE + 0x000C8000UL)
#define GPT_ACT_O_BASE             (OWAS_OCTRAM_BASE + 0x000DA800UL)
#define GPT_ACT_GATE_BASE          (OWAS_OCTRAM_BASE + 0x000EC000UL)
#define GPT_ACT_UP_BASE            (OWAS_OCTRAM_BASE + 0x0011C800UL)
#define GPT_ACT_GU_BASE            (OWAS_OCTRAM_BASE + 0x00093000UL)
#define GPT_ACT_DOWN_BASE          (OWAS_OCTRAM_BASE + 0x000C3800UL)
#define GPT_ACT_LOGITS_BASE        (OWAS_OCTRAM_BASE + 0x00092000UL)

#define GPT_DYN_KT_BASE            (OWAS_OCTRAM_BASE + 0x00150000UL)
#define GPT_DYN_V_BASE             (OWAS_OCTRAM_BASE + 0x00180000UL)
#define GPT_KV_SLOT_STRIDE         0x00003000UL
#define GPT_LUT_BASE               (OWAS_OCTRAM_BASE + 0x001B0000UL)
#define GPT_QUANT_BASE             (OWAS_OCTRAM_BASE + 0x001B1000UL)
#define GPT_WEIGHT_BASE            (OWAS_OCTRAM_BASE + 0x001E1000UL)

#define GPT_PMP0_RW_BASE           (OWAS_OCTRAM_BASE + 0x00080000UL)
#define GPT_PMP0_RW_LIMIT          (OWAS_OCTRAM_BASE + 0x00150000UL)
#define GPT_PMP1_RO_BASE           (OWAS_OCTRAM_BASE + 0x00150000UL)
#define GPT_PMP1_RO_LIMIT          (OWAS_OCTRAM_BASE + 0x010E1000UL)

/* CPU-only OCTRAM regions (outside eFPGA PMP aperture) */
#define GPT_EMBED_BASE             (OWAS_OCTRAM_BASE + 0x010E1000UL)
#define GPT_CPU_PARAM_BASE         (OWAS_OCTRAM_BASE + 0x016E1000UL)
#define GPT_RESIDUAL_BASE          (OWAS_OCTRAM_BASE + 0x01709000UL)
#define GPT_META_BASE              (OWAS_OCTRAM_BASE + 0x01751000UL) /* [0]=prompt_len, [1]=max_new */
#define GPT_PROMPT_BASE            (OWAS_OCTRAM_BASE + 0x01751010UL) /* uint32_t prompt token IDs */
#define GPT_GEN_OUT_BASE           (OWAS_OCTRAM_BASE + 0x01751800UL) /* uint32_t generated token IDs */
#define GPT_CPU_WORK_BASE          (OWAS_OCTRAM_BASE + 0x01752000UL) /* Working arena (zero SRAM1 use) */

/* Intra-arena strides & offsets matching TEST/GoldenReference/gpt_chat/2_generate_chat_mem.py */
#define GPT_LAYER_W_STRIDE         0x00180000UL
#define GPT_W_QKV_OFF              0x00000000UL
#define GPT_W_O_OFF                0x0003C000UL
#define GPT_W_GATE_OFF             0x00060000UL
#define GPT_W_UP_OFF               0x000C0000UL
#define GPT_W_DOWN_OFF             0x00120000UL
#define GPT_LM_HEAD_W_ADDR         (GPT_WEIGHT_BASE + 0x00C00000UL)
#define GPT_W_KC_STRIDE_128        8192U
#define GPT_W_TN_STRIDE_384        (3U * GPT_W_KC_STRIDE_128)
#define GPT_W_TN_STRIDE_1024       (8U * GPT_W_KC_STRIDE_128)
#define GPT_W_TN_STRIDE_KT         0x1000U
#define GPT_W_KC_STRIDE_PV         0x2000U

#define GPT_LAYER_Q_STRIDE         0x00005000UL
#define GPT_Q_QKV_OFF              0x00000000UL
#define GPT_Q_SC_OFF_BASE          0x00000A00UL
#define GPT_Q_SC_HEAD_STRIDE       0x00000300UL
#define GPT_Q_PV_OFF_BASE          0x00001C00UL
#define GPT_Q_PV_HEAD_STRIDE       0x00000100UL
#define GPT_Q_O_OFF                0x00002200UL
#define GPT_Q_GATE_OFF             0x00002800UL
#define GPT_Q_UP_OFF               0x00003800UL
#define GPT_Q_DOWN_OFF             0x00004800UL
#define GPT_LM_HEAD_Q_ADDR         (GPT_QUANT_BASE + 0x00028000UL)

#define GPT_LAYER_CPU_STRIDE       0x00002800UL
#define GPT_CPU_LN1_OFF            0x00000000UL
#define GPT_CPU_LN2_OFF            0x00000600UL
#define GPT_CPU_OSCALE_OFF         0x00000C00UL
#define GPT_CPU_DSCALE_OFF         0x00001200UL
#define GPT_CPU_GUCFG_OFF          0x00001800UL
#define GPT_CPU_LNF_ADDR           (GPT_CPU_PARAM_BASE + 0x00014000UL)
#define GPT_CPU_ROPE_ADDR          (GPT_CPU_LNF_ADDR   + 0x00000600UL)
#define GPT_CPU_EXP_ADDR           (GPT_CPU_ROPE_ADDR  + 0x00006000UL)

#define GPT_RMS_EPS_Q32            4295ULL
#define GPT_ROPE_Q15_HALF          16384
#define GPT_REP_PENALTY_UNSEEN     72
#define GPT_REP_PENALTY_POS        64
#define GPT_REP_PENALTY_NEG        81
#define GPT_LOGIT_STRIPS_M1        (GPT_VOCAB_SIZE / 4U)

typedef struct {
    int8_t   k_stage[GPT_N_KV * GPT_MAX_SEQ * GPT_HEAD_DIM] __attribute__((aligned(4)));
    int8_t   v_stage[GPT_N_KV * GPT_MAX_SEQ * GPT_HEAD_DIM] __attribute__((aligned(4)));
    int8_t   score_buf[GPT_MAX_SEQ * GPT_MAX_SEQ] __attribute__((aligned(4)));
    uint32_t exps_row[GPT_MAX_SEQ];
    uint32_t rms_row[GPT_MAX_SEQ];
    uint32_t inv_den_row[GPT_MAX_SEQ];
    uint32_t seen_bits[GPT_VOCAB_SIZE / 32U];
} gpt_work_arena_t;

static inline uint32_t calc_m_stride(uint32_t m_dim) {
    return (m_dim == 1U) ? 1U : ((m_dim + (NPU_XFMR_TILE_M_SIZE - 1U)) & ~(NPU_XFMR_TILE_M_SIZE - 1U));
}

static inline int8_t clamp_i8(int32_t v) {
    if (v > 127)  return 127;
    if (v < -128) return -128;
    return (int8_t)v;
}

static uint64_t isqrt64(uint64_t n) {
    uint64_t res = 0ULL;
    uint64_t bit = 1ULL << 62;
    while (bit > n) {
        bit >>= 2;
    }
    while (bit != 0ULL) {
        if (n >= (res + bit)) {
            n -= (res + bit);
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static int run_gpt_gemm(uint32_t act_base, uint32_t w_base, uint32_t out_base,
                        uint32_t q_base, uint32_t lut_base,
                        uint32_t m_dim, uint32_t k_dim, uint32_t n_dim,
                        bool lut_en, bool causal_en,
                        bool act_pinned, bool force_full_n,
                        uint32_t w_kc_stride, uint32_t w_tn_stride) {
    npu_xfmr_mmio_t *regs = NPU_XFMR_REGS(OWAS_EFPGA_SLOT_BASE);
    uint32_t max_kc = (m_dim <= NPU_XFMR_K_CHUNK_M_TIER1) ? NPU_XFMR_K_CHUNK_M_LE_4  :
                      (m_dim <= NPU_XFMR_K_CHUNK_M_TIER2) ? NPU_XFMR_K_CHUNK_M_LE_8  :
                      (m_dim <= NPU_XFMR_K_CHUNK_M_TIER3) ? NPU_XFMR_K_CHUNK_M_LE_16 :
                                                            NPU_XFMR_K_CHUNK_M_GT_16;
    uint32_t num_tm = (m_dim + (NPU_XFMR_TILE_M_SIZE - 1U)) / NPU_XFMR_TILE_M_SIZE;
    uint32_t num_tn = (n_dim + (NPU_XFMR_TILE_N_SIZE - 1U)) / NPU_XFMR_TILE_N_SIZE;
    uint32_t num_kc = (k_dim + max_kc - 1U) / max_kc;
    bool use_auto_tn = (num_kc == 1U);
    bool compact_m1  = (m_dim == 1U);

    __asm__ volatile("fence" ::: "memory");
    regs->ACT_BASE  = act_base;
    regs->OUT_BASE  = out_base;
    regs->BIAS_BASE = 0U;
    regs->QUANT_BASE = q_base;
    regs->LUT_BASE  = lut_base;
    regs->DIM_MN    = npu_xfmr_pack_dim_mn(m_dim, n_dim);

    uint32_t common = NPU_XFMR_CTRL_START | NPU_XFMR_CTRL_ZERO_BIAS |
                      (force_full_n ? NPU_XFMR_CTRL_FORCE_FULL_N : 0U) |
                      (compact_m1   ? NPU_XFMR_CTRL_COMPACT_M1_EN : 0U);

    if (use_auto_tn) {
        uint32_t kp_m1 = ((k_dim + (NPU_XFMR_K_PASS_SIZE - 1U)) / NPU_XFMR_K_PASS_SIZE) - 1U;
        for (uint32_t tm = 0U; tm < num_tm; tm++) {
            uint32_t ctrl = common | NPU_XFMR_CTRL_AUTO_DRAIN | NPU_XFMR_CTRL_AUTO_TN_EN |
                            ((act_pinned && (tm == 0U)) ? NPU_XFMR_CTRL_SKIP_ACT_LOAD : 0U) |
                            (lut_en    ? NPU_XFMR_CTRL_LUT_EN         : 0U) |
                            (causal_en ? NPU_XFMR_CTRL_CAUSAL_MASK_EN : 0U) |
                            (NPU_XFMR_CTRL_N_BLKS_M1_MASK << NPU_XFMR_CTRL_N_BLKS_M1_SHIFT) |
                            ((kp_m1 & NPU_XFMR_CTRL_K_PASSES_M1_MASK) << NPU_XFMR_CTRL_K_PASSES_M1_SHIFT) |
                            (((k_dim >> 8U) & NPU_XFMR_CTRL_K_VALID_HI_MASK) << NPU_XFMR_CTRL_K_VALID_HI_SHIFT);
            regs->WEIGHT_BASE = w_base;
            regs->DIM_KTILE   = npu_xfmr_pack_dim_ktile(k_dim, 0U, tm, 0U);
            regs->CTRL        = ctrl;
            int rc = owas_efpga_wait_done_irq(NULL);
            if (rc != OWAS_EFPGA_OK) {
                return rc;
            }
        }
    } else {
        for (uint32_t tm = 0U; tm < num_tm; tm++) {
            for (uint32_t tn = 0U; tn < num_tn; tn++) {
                uint32_t rem_n = n_dim - (tn * NPU_XFMR_TILE_N_SIZE);
                uint32_t n_cols = (rem_n >= NPU_XFMR_TILE_N_SIZE) ? NPU_XFMR_TILE_N_SIZE : rem_n;
                uint32_t nb_m1 = force_full_n
                                     ? NPU_XFMR_CTRL_N_BLKS_M1_MASK
                                     : (((n_cols + (NPU_XFMR_N_BLOCK_COLS - 1U)) / NPU_XFMR_N_BLOCK_COLS) - 1U);
                for (uint32_t kc = 0U; kc < num_kc; kc++) {
                    uint32_t rem_k = k_dim - (kc * max_kc);
                    uint32_t kv = (rem_k >= max_kc) ? max_kc : rem_k;
                    uint32_t kp_m1 = ((kv + (NPU_XFMR_K_PASS_SIZE - 1U)) / NPU_XFMR_K_PASS_SIZE) - 1U;
                    uint32_t kc128 = (kc * max_kc) / NPU_XFMR_K_CHUNK_M_GT_16;
                    bool last_kc = (kc == (num_kc - 1U));
                    uint32_t ctrl = common |
                                    (last_kc ? NPU_XFMR_CTRL_AUTO_DRAIN : 0U) |
                                    ((kc > 0U) ? NPU_XFMR_CTRL_ACC_CONT : 0U) |
                                    ((lut_en && last_kc) ? NPU_XFMR_CTRL_LUT_EN : 0U) |
                                    ((causal_en && last_kc) ? NPU_XFMR_CTRL_CAUSAL_MASK_EN : 0U) |
                                    ((nb_m1 & NPU_XFMR_CTRL_N_BLKS_M1_MASK) << NPU_XFMR_CTRL_N_BLKS_M1_SHIFT) |
                                    ((kp_m1 & NPU_XFMR_CTRL_K_PASSES_M1_MASK) << NPU_XFMR_CTRL_K_PASSES_M1_SHIFT) |
                                    (((kv >> 8U) & NPU_XFMR_CTRL_K_VALID_HI_MASK) << NPU_XFMR_CTRL_K_VALID_HI_SHIFT);
                    regs->WEIGHT_BASE = w_base + (tn * w_tn_stride) + (kc128 * w_kc_stride);
                    regs->DIM_KTILE   = npu_xfmr_pack_dim_ktile(kv, kc128, tm, tn);
                    regs->CTRL        = ctrl;
                    int rc = owas_efpga_wait_done_irq(NULL);
                    if (rc != OWAS_EFPGA_OK) {
                        return rc;
                    }
                }
            }
        }
    }
    __asm__ volatile("fence" ::: "memory");
    return OWAS_EFPGA_OK;
}

static void embed_tokens(const uint32_t *tok_ids, uint32_t m_cur) {
    const int16_t *emb = (const int16_t *)(uintptr_t)GPT_EMBED_BASE;
    int32_t *res = (int32_t *)(uintptr_t)GPT_RESIDUAL_BASE;
    for (uint32_t r = 0U; r < m_cur; r++) {
        const int16_t *src = emb + (tok_ids[r] * GPT_D_MODEL);
        int32_t *dst = res + (r * GPT_D_MODEL);
        for (uint32_t c = 0U; c < GPT_D_MODEL; c++) {
            dst[c] = ((int32_t)src[c]) << 4;
        }
    }
}

static inline uint8_t rms_quant_elem(int32_t x, int32_t w, uint32_t rms,
                                     uint32_t den, uint32_t inv_den, uint64_t sat) {
    int64_t num = (int64_t)x * (int64_t)w;
    uint64_t abs_n = (num >= 0LL) ? (uint64_t)num : (uint64_t)(-num);
    uint64_t a = abs_n >> 13;
    if (a >= sat) {
        return (num >= 0LL) ? (uint8_t)127 : (uint8_t)(int8_t)(-128);
    }
    uint32_t n32 = (uint32_t)a + rms;
    uint32_t q = (uint32_t)(((uint64_t)n32 * (uint64_t)inv_den) >> 32);
    if ((n32 - q * den) >= den) {
        q++;
    }
    int32_t s = (num >= 0LL) ? ((q > 127U) ? 127 : (int32_t)q)
                             : ((q > 128U) ? -128 : -(int32_t)q);
    return (uint8_t)(int8_t)s;
}

static void rms_norm_to_act_xn(gpt_work_arena_t *wk, uint32_t m_cur, uint32_t ln_w_addr) {
    const int32_t *ln_w = (const int32_t *)(uintptr_t)ln_w_addr;
    const int32_t *res  = (const int32_t *)(uintptr_t)GPT_RESIDUAL_BASE;
    uint32_t *dst       = (uint32_t *)(uintptr_t)GPT_ACT_XN_BASE;
    uint32_t m_stride   = calc_m_stride(m_cur);

    for (uint32_t r = 0U; r < m_cur; r++) {
        const int32_t *rp = res + (r * GPT_D_MODEL);
        uint64_t sum_sq = 0ULL;
        for (uint32_t c = 0U; c < GPT_D_MODEL; c++) {
            int32_t v = rp[c];
            sum_sq += (uint64_t)((int64_t)v * (int64_t)v);
        }
        uint32_t rms = (uint32_t)isqrt64(((sum_sq >> 7) / 3ULL) + GPT_RMS_EPS_Q32);
        if (rms == 0U) {
            rms = 1U;
        }
        wk->rms_row[r] = rms;
        wk->inv_den_row[r] = (uint32_t)((1ULL << 32) / (uint64_t)(rms << 1));
    }

    for (uint32_t s = 0U; s < (GPT_D_MODEL / 4U); s++) {
        uint32_t c0 = s * 4U;
        uint32_t *sp = dst + (s * m_stride);
        for (uint32_t r = 0U; r < m_cur; r++) {
            const int32_t *rp = res + (r * GPT_D_MODEL) + c0;
            uint32_t rms = wk->rms_row[r];
            uint32_t den = rms << 1;
            uint32_t inv = wk->inv_den_row[r];
            uint64_t sat = 255ULL * (uint64_t)rms;
            uint32_t w = ((uint32_t)rms_quant_elem(rp[0], ln_w[c0 + 0U], rms, den, inv, sat)) |
                         ((uint32_t)rms_quant_elem(rp[1], ln_w[c0 + 1U], rms, den, inv, sat) << 8U) |
                         ((uint32_t)rms_quant_elem(rp[2], ln_w[c0 + 2U], rms, den, inv, sat) << 16U) |
                         ((uint32_t)rms_quant_elem(rp[3], ln_w[c0 + 3U], rms, den, inv, sat) << 24U);
            sp[r] = w;
        }
    }
}

static inline void rope_pair(uint32_t w_lo, uint32_t w_hi, const uint32_t *rope4,
                             uint32_t *out_lo, uint32_t *out_hi) {
    uint32_t alo = 0U, ahi = 0U;
    for (uint32_t k = 0U; k < 4U; k++) {
        uint32_t sh = k * 8U;
        uint32_t cs = rope4[k];
        int32_t cv = (int16_t)(cs & 0xFFFFU);
        int32_t sv = (int16_t)(cs >> 16U);
        int32_t x1 = (int8_t)((w_lo >> sh) & 0xFFU);
        int32_t x2 = (int8_t)((w_hi >> sh) & 0xFFU);
        alo |= ((uint32_t)(uint8_t)clamp_i8((x1 * cv - x2 * sv + GPT_ROPE_Q15_HALF) >> 15)) << sh;
        ahi |= ((uint32_t)(uint8_t)clamp_i8((x2 * cv + x1 * sv + GPT_ROPE_Q15_HALF) >> 15)) << sh;
    }
    *out_lo = alo;
    *out_hi = ahi;
}

static void process_qkv_and_kv_cache(gpt_work_arena_t *wk, uint32_t layer_id,
                                     uint32_t cur_len, uint32_t m_cur) {
    const uint32_t *rope = (const uint32_t *)(uintptr_t)GPT_CPU_ROPE_ADDR;
    uint32_t *qkv = (uint32_t *)(uintptr_t)GPT_ACT_QKV_BASE;
    uint32_t m_stride = calc_m_stride(m_cur);

    for (uint32_t h = 0U; h < GPT_N_HEADS; h++) {
        uint32_t h_s = h * 16U;
        for (uint32_t u = 0U; u < 8U; u++) {
            uint32_t *s_lo = qkv + (h_s + u) * m_stride;
            uint32_t *s_hi = qkv + (h_s + u + 8U) * m_stride;
            for (uint32_t r = 0U; r < m_cur; r++) {
                uint32_t nlo, nhi;
                rope_pair(s_lo[r], s_hi[r], rope + ((cur_len + r) * 32U) + (u * 4U), &nlo, &nhi);
                s_lo[r] = nlo;
                s_hi[r] = nhi;
            }
        }
    }

    for (uint32_t kv_h = 0U; kv_h < GPT_N_KV; kv_h++) {
        uint32_t k_s = 96U + (kv_h * 16U);
        uint32_t v_s = 128U + (kv_h * 16U);
        uint32_t stg = kv_h * GPT_MAX_SEQ * GPT_HEAD_DIM;

        for (uint32_t u = 0U; u < 8U; u++) {
            const uint32_t *klo = qkv + (k_s + u) * m_stride;
            const uint32_t *khi = qkv + (k_s + u + 8U) * m_stride;
            for (uint32_t r = 0U; r < m_cur; r++) {
                uint32_t *kd = (uint32_t *)(void *)&wk->k_stage[stg + (r * GPT_HEAD_DIM)];
                uint32_t nlo, nhi;
                rope_pair(klo[r], khi[r], rope + ((cur_len + r) * 32U) + (u * 4U), &nlo, &nhi);
                kd[u] = nlo;
                kd[u + 8U] = nhi;
            }
        }
        for (uint32_t u = 0U; u < 16U; u++) {
            const uint32_t *vs = qkv + (v_s + u) * m_stride;
            for (uint32_t r = 0U; r < m_cur; r++) {
                uint32_t *vd = (uint32_t *)(void *)&wk->v_stage[stg + (r * GPT_HEAD_DIM)];
                vd[u] = vs[r];
            }
        }

        uint32_t kv_slot = (layer_id * GPT_N_KV) + kv_h;
        uint32_t *kt_w = (uint32_t *)(uintptr_t)(GPT_DYN_KT_BASE + (kv_slot * GPT_KV_SLOT_STRIDE));
        uint32_t *v_w  = (uint32_t *)(uintptr_t)(GPT_DYN_V_BASE  + (kv_slot * GPT_KV_SLOT_STRIDE));

        for (uint32_t r = 0U; r < m_cur; r++) {
            uint32_t p_idx = cur_len + r;
            uint32_t tn   = p_idx >> 6;
            uint32_t nb   = (p_idx & 63U) >> 3;
            uint32_t beat = 7U - (p_idx & 7U);
            uint32_t *kt_t = kt_w + (tn << 10);
            if ((p_idx & 63U) == 0U) {
                memset(kt_t, 0, 4096U);
            }
            const uint32_t *kr = (const uint32_t *)(const void *)&wk->k_stage[stg + (r * GPT_HEAD_DIM)];
            for (uint32_t p = 0U; p < 8U; p++) {
                uint32_t bo = ((p << 3) + nb) << 4;
                kt_t[bo + beat] = kr[(p << 1) + 0U];
                kt_t[bo + 8U + beat] = kr[(p << 1) + 1U];
            }

            uint32_t pv = p_idx >> 3;
            uint32_t hv = (p_idx & 7U) >> 2;
            uint32_t sv = (p_idx & 3U) << 3;
            uint32_t mv = ~(0xFFUL << sv);
            uint32_t *vp = v_w + (pv << 7);
            if ((p_idx & 7U) == 0U) {
                memset(vp, 0, 512U);
            }
            const uint8_t *vr = (const uint8_t *)&wk->v_stage[stg + (r * GPT_HEAD_DIM)];
            for (uint32_t nb_v = 0U; nb_v < 8U; nb_v++) {
                for (uint32_t b_v = 0U; b_v < 8U; b_v++) {
                    uint32_t col_d = (nb_v << 3) + (7U - b_v);
                    uint32_t wi = (nb_v << 4) + (hv << 3) + b_v;
                    vp[wi] = (vp[wi] & mv) | (((uint32_t)vr[col_d]) << sv);
                }
            }
        }
    }
}

static void softmax_scores_to_prob(gpt_work_arena_t *wk, uint32_t layer_id, uint32_t head_id,
                                   uint32_t cur_len, uint32_t m_cur, uint32_t t_tot) {
    const uint32_t *exp_tbl = (const uint32_t *)(uintptr_t)(GPT_CPU_EXP_ADDR + (((layer_id * GPT_N_HEADS) + head_id) << 10));
    const uint32_t *src = (const uint32_t *)(uintptr_t)GPT_ACT_SCORE_BASE;
    uint32_t *dst       = (uint32_t *)(uintptr_t)GPT_ACT_PROB_BASE;
    uint32_t m_stride   = calc_m_stride(m_cur);
    uint32_t n_strips   = (t_tot + 3U) >> 2;

    for (uint32_t s = 0U; s < n_strips; s++) {
        uint32_t cb = s << 2;
        const uint32_t *sp = src + (s * m_stride);
        for (uint32_t r = 0U; r < m_cur; r++) {
            uint32_t w = sp[r];
            int8_t *rp = wk->score_buf + (r * t_tot);
            for (uint32_t b = 0U; (b < 4U) && ((cb + b) < t_tot); b++) {
                rp[cb + b] = (int8_t)((w >> (b * 8U)) & 0xFFU);
            }
        }
    }

    for (uint32_t r = 0U; r < m_cur; r++) {
        int8_t *rp = wk->score_buf + (r * t_tot);
        uint32_t max_c = cur_len + r;
        int32_t rmax = -128;
        for (uint32_t c = 0U; c <= max_c; c++) {
            if ((int32_t)rp[c] > rmax) {
                rmax = (int32_t)rp[c];
            }
        }
        uint32_t esum = 0U;
        for (uint32_t c = 0U; c <= max_c; c++) {
            int32_t d = rmax - (int32_t)rp[c];
            uint32_t idx = (d < 0) ? 0U : ((d > 255) ? 255U : (uint32_t)d);
            uint32_t ev = exp_tbl[idx];
            wk->exps_row[c] = ev;
            esum += ev;
        }
        if (esum == 0U) {
            esum = 1U;
        }
        uint32_t half = esum >> 1;
        uint32_t inv  = (uint32_t)((1ULL << 32) / (uint64_t)esum);
        for (uint32_t c = 0U; c <= max_c; c++) {
            uint32_t n32 = (wk->exps_row[c] * 127U) + half;
            uint32_t pv  = (uint32_t)(((uint64_t)n32 * (uint64_t)inv) >> 32);
            if ((n32 - pv * esum) >= esum) {
                pv++;
            }
            rp[c] = (pv > 127U) ? 127 : (int8_t)pv;
        }
        for (uint32_t c = max_c + 1U; c < t_tot; c++) {
            rp[c] = 0;
        }
    }

    for (uint32_t s = 0U; s < n_strips; s++) {
        uint32_t cb = s << 2;
        uint32_t *dp = dst + (s * m_stride);
        for (uint32_t r = 0U; r < m_cur; r++) {
            const int8_t *rp = wk->score_buf + (r * t_tot);
            uint32_t w = 0U;
            for (uint32_t b = 0U; (b < 4U) && ((cb + b) < t_tot); b++) {
                w |= ((uint32_t)(uint8_t)rp[cb + b]) << (b * 8U);
            }
            dp[r] = w;
        }
    }
}

static void residual_add(uint32_t act_addr, uint32_t scale_addr, uint32_t m_cur) {
    const int32_t  *sc  = (const int32_t *)(uintptr_t)scale_addr;
    const uint32_t *src = (const uint32_t *)(uintptr_t)act_addr;
    int32_t        *res = (int32_t *)(uintptr_t)GPT_RESIDUAL_BASE;
    uint32_t m_stride   = calc_m_stride(m_cur);

    for (uint32_t s = 0U; s < (GPT_D_MODEL / 4U); s++) {
        uint32_t c0 = s * 4U;
        const uint32_t *sp = src + (s * m_stride);
        for (uint32_t r = 0U; r < m_cur; r++) {
            uint32_t w = sp[r];
            int32_t *rp = res + (r * GPT_D_MODEL) + c0;
            for (uint32_t b = 0U; b < 4U; b++) {
                rp[b] += ((int32_t)(int8_t)((w >> (b * 8U)) & 0xFFU)) * sc[c0 + b];
            }
        }
    }
}

static void swiglu_product(uint32_t layer_id, uint32_t m_cur) {
    const uint32_t *cfg = (const uint32_t *)(uintptr_t)(GPT_CPU_PARAM_BASE + (layer_id * GPT_LAYER_CPU_STRIDE) + GPT_CPU_GUCFG_OFF);
    const uint32_t *gp  = (const uint32_t *)(uintptr_t)GPT_ACT_GATE_BASE;
    const uint32_t *up  = (const uint32_t *)(uintptr_t)GPT_ACT_UP_BASE;
    uint32_t       *dp  = (uint32_t *)(uintptr_t)GPT_ACT_GU_BASE;
    uint32_t m_stride   = calc_m_stride(m_cur);

    for (uint32_t s = 0U; s < (GPT_D_FFN / 4U); s++) {
        uint32_t c0 = s * 4U;
        for (uint32_t r = 0U; r < m_cur; r++) {
            uint32_t gw = gp[(s * m_stride) + r];
            uint32_t uw = up[(s * m_stride) + r];
            uint32_t ow = 0U;
            for (uint32_t b = 0U; b < 4U; b++) {
                uint32_t cf = cfg[c0 + b];
                int32_t  m0 = (int16_t)(cf & 0xFFFFU);
                uint32_t sh = (cf >> 16U) & 0x3FU;
                int32_t  pr = ((int32_t)(int8_t)((gw >> (b * 8U)) & 0xFFU)) *
                              ((int32_t)(int8_t)((uw >> (b * 8U)) & 0xFFU)) * m0;
                int32_t  sv = (sh > 0U) ? ((pr + ((1 << (sh - 1U)) - ((pr < 0) ? 1 : 0))) >> sh) : pr;
                ow |= ((uint32_t)(uint8_t)clamp_i8(sv)) << (b * 8U);
            }
            dp[(s * m_stride) + r] = ow;
        }
    }
}

static int run_decoder_layer(gpt_work_arena_t *wk, uint32_t l, uint32_t cur_len, uint32_t m_cur) {
    uint32_t wb = GPT_WEIGHT_BASE    + (l * GPT_LAYER_W_STRIDE);
    uint32_t qb = GPT_QUANT_BASE     + (l * GPT_LAYER_Q_STRIDE);
    uint32_t cb = GPT_CPU_PARAM_BASE + (l * GPT_LAYER_CPU_STRIDE);
    uint32_t lb = GPT_LUT_BASE       + (l << 8);
    uint32_t t_tot = cur_len + m_cur;
    bool hw_causal = (m_cur > 1U) && (cur_len == 0U);
    int rc;

    rms_norm_to_act_xn(wk, m_cur, cb + GPT_CPU_LN1_OFF);
    rc = run_gpt_gemm(GPT_ACT_XN_BASE, wb + GPT_W_QKV_OFF, GPT_ACT_QKV_BASE, qb + GPT_Q_QKV_OFF, lb,
                      m_cur, GPT_D_MODEL, GPT_D_QKV, false, false, false, false,
                      GPT_W_KC_STRIDE_128, GPT_W_TN_STRIDE_384);
    if (rc != OWAS_EFPGA_OK) return rc;

    process_qkv_and_kv_cache(wk, l, cur_len, m_cur);

    uint32_t m_stride = calc_m_stride(m_cur);
    for (uint32_t h = 0U; h < GPT_N_HEADS; h++) {
        uint32_t kv_slot = (l * GPT_N_KV) + (h / GPT_HEADS_PER_KV);
        uint32_t q_addr  = GPT_ACT_QKV_BASE + (h * GPT_HEAD_DIM * m_stride);
        uint32_t c_addr  = GPT_ACT_CTX_BASE + (h * GPT_HEAD_DIM * m_stride);
        rc = run_gpt_gemm(q_addr, GPT_DYN_KT_BASE + (kv_slot * GPT_KV_SLOT_STRIDE), GPT_ACT_SCORE_BASE,
                          qb + GPT_Q_SC_OFF_BASE + (h * GPT_Q_SC_HEAD_STRIDE), lb,
                          m_cur, GPT_HEAD_DIM, t_tot, false, hw_causal, false, true,
                          0U, GPT_W_TN_STRIDE_KT);
        if (rc != OWAS_EFPGA_OK) return rc;

        softmax_scores_to_prob(wk, l, h, cur_len, m_cur, t_tot);

        rc = run_gpt_gemm(GPT_ACT_PROB_BASE, GPT_DYN_V_BASE + (kv_slot * GPT_KV_SLOT_STRIDE), c_addr,
                          qb + GPT_Q_PV_OFF_BASE + (h * GPT_Q_PV_HEAD_STRIDE), lb,
                          m_cur, t_tot, GPT_HEAD_DIM, false, false, false, false,
                          GPT_W_KC_STRIDE_PV, 0U);
        if (rc != OWAS_EFPGA_OK) return rc;
    }

    rc = run_gpt_gemm(GPT_ACT_CTX_BASE, wb + GPT_W_O_OFF, GPT_ACT_O_BASE, qb + GPT_Q_O_OFF, lb,
                      m_cur, GPT_D_MODEL, GPT_D_MODEL, false, false, false, false,
                      GPT_W_KC_STRIDE_128, GPT_W_TN_STRIDE_384);
    if (rc != OWAS_EFPGA_OK) return rc;
    residual_add(GPT_ACT_O_BASE, cb + GPT_CPU_OSCALE_OFF, m_cur);

    rms_norm_to_act_xn(wk, m_cur, cb + GPT_CPU_LN2_OFF);
    rc = run_gpt_gemm(GPT_ACT_XN_BASE, wb + GPT_W_GATE_OFF, GPT_ACT_GATE_BASE, qb + GPT_Q_GATE_OFF, lb,
                      m_cur, GPT_D_MODEL, GPT_D_FFN, true, false, false, false,
                      GPT_W_KC_STRIDE_128, GPT_W_TN_STRIDE_384);
    if (rc != OWAS_EFPGA_OK) return rc;

    rc = run_gpt_gemm(GPT_ACT_XN_BASE, wb + GPT_W_UP_OFF, GPT_ACT_UP_BASE, qb + GPT_Q_UP_OFF, lb,
                      m_cur, GPT_D_MODEL, GPT_D_FFN, false, false, (m_cur <= 4U), false,
                      GPT_W_KC_STRIDE_128, GPT_W_TN_STRIDE_384);
    if (rc != OWAS_EFPGA_OK) return rc;

    swiglu_product(l, m_cur);

    rc = run_gpt_gemm(GPT_ACT_GU_BASE, wb + GPT_W_DOWN_OFF, GPT_ACT_DOWN_BASE, qb + GPT_Q_DOWN_OFF, lb,
                      m_cur, GPT_D_FFN, GPT_D_MODEL, false, false, false, false,
                      GPT_W_KC_STRIDE_128, GPT_W_TN_STRIDE_1024);
    if (rc != OWAS_EFPGA_OK) return rc;
    residual_add(GPT_ACT_DOWN_BASE, cb + GPT_CPU_DSCALE_OFF, m_cur);
    return OWAS_EFPGA_OK;
}

int main(void) {
    hal_cpu_init(DEMO_BAUD_RATE);
    neorv32_uart0_printf("\r\n=== DI-OWAS Full 15.7M Llama Chatbot (NEORV32 Software + OCTRAM) ===\r\n");

#if !SIM_FAST_OCTRAM
    hal_cpu_delay_cycles(OWAS_OCTRAM_INIT_CYCLES);
#endif

    const uint8_t *bs_ptr = (BITSTREAM_ADDR != 0U) ? (const uint8_t *)(uintptr_t)BITSTREAM_ADDR : NULL;
    size_t bs_len = (BITSTREAM_ADDR != 0U)
                        ? ((BITSTREAM_BYTES != 0U) ? (size_t)BITSTREAM_BYTES : (size_t)OWAS_EFPGA_BITSTREAM_BYTES)
                        : 0U;

    int rc = owas_efpga_boot_ex(bs_ptr, bs_len,
                                (uint32_t)GPT_PMP0_RW_BASE, (uint32_t)GPT_PMP0_RW_LIMIT,
                                (uint32_t)GPT_PMP1_RO_BASE, (uint32_t)GPT_PMP1_RO_LIMIT);
    if (rc != OWAS_EFPGA_OK) {
        neorv32_uart0_printf("[LLM] Boot failed (rc=%d)\r\nLLM FULL FAIL\r\n", rc);
        return 1;
    }

    const volatile uint32_t *meta   = (const volatile uint32_t *)(uintptr_t)GPT_META_BASE;
    const uint32_t          *prompt = (const uint32_t *)(uintptr_t)GPT_PROMPT_BASE;
    uint32_t                *gen    = (uint32_t *)(uintptr_t)GPT_GEN_OUT_BASE;
    gpt_work_arena_t        *wk     = (gpt_work_arena_t *)(uintptr_t)GPT_CPU_WORK_BASE;

    uint32_t prompt_len = meta[0];
    uint32_t max_new    = (MAX_NEW_TOKENS > 0U) ? MAX_NEW_TOKENS : meta[1];
    if ((prompt_len == 0U) || (prompt_len >= GPT_MAX_SEQ)) {
        neorv32_uart0_printf("[LLM] Invalid OCTRAM prompt_len=%u\r\nLLM FULL FAIL\r\n", prompt_len);
        return 1;
    }
    if ((prompt_len + max_new) > GPT_MAX_SEQ) {
        max_new = GPT_MAX_SEQ - prompt_len;
    }

    neorv32_uart0_printf("[LLM] OCTRAM ready (prompt_len=%u, max_new=%u), starting Prefill...\r\n",
                         prompt_len, max_new);

    uint32_t cur_len = 0U;
    uint32_t gen_cnt = 0U;

    for (uint32_t step = 0U; step < max_new; step++) {
        uint32_t m_cur = (step == 0U) ? prompt_len : 1U;
        uint64_t c0 = neorv32_cpu_get_cycle();

        embed_tokens((step == 0U) ? prompt : &gen[gen_cnt - 1U], m_cur);

        for (uint32_t l = 0U; l < GPT_NUM_LAYERS; l++) {
            rc = run_decoder_layer(wk, l, cur_len, m_cur);
            if (rc != OWAS_EFPGA_OK) {
                neorv32_uart0_printf("[LLM] Step %u Layer %u failed (rc=%d)\r\nLLM FULL FAIL\r\n", step, l, rc);
                return 1;
            }
            if (step == 0U) {
                neorv32_uart0_printf("[LLM] Prefill Layer %u/%u complete\r\n", l + 1U, GPT_NUM_LAYERS);
            }
        }

        if (m_cur > 1U) {
            int32_t *res = (int32_t *)(uintptr_t)GPT_RESIDUAL_BASE;
            memcpy(res, res + ((m_cur - 1U) * GPT_D_MODEL), GPT_D_MODEL * sizeof(int32_t));
        }
        rms_norm_to_act_xn(wk, 1U, GPT_CPU_LNF_ADDR);

        rc = run_gpt_gemm(GPT_ACT_XN_BASE, GPT_LM_HEAD_W_ADDR, GPT_ACT_LOGITS_BASE,
                          GPT_LM_HEAD_Q_ADDR, GPT_LUT_BASE,
                          1U, GPT_D_MODEL, GPT_VOCAB_SIZE, false, false, false, false,
                          GPT_W_KC_STRIDE_128, GPT_W_TN_STRIDE_384);
        if (rc != OWAS_EFPGA_OK) {
            neorv32_uart0_printf("[LLM] LM-Head failed (rc=%d)\r\nLLM FULL FAIL\r\n", rc);
            return 1;
        }

        memset(wk->seen_bits, 0, sizeof(wk->seen_bits));
        for (uint32_t g = 0U; g < gen_cnt; g++) {
            if (gen[g] < GPT_VOCAB_SIZE) {
                wk->seen_bits[gen[g] >> 5] |= (1UL << (gen[g] & 31U));
            }
        }
        const uint32_t *logits = (const uint32_t *)(uintptr_t)GPT_ACT_LOGITS_BASE;
        int32_t  best_score = -2147483647;
        uint32_t best_tid = 0U;
        for (uint32_t s = 0U; s < GPT_LOGIT_STRIPS_M1; s++) {
            uint32_t lw = logits[s];
            uint32_t v0 = s * 4U;
            uint32_t sw = wk->seen_bits[v0 >> 5];
            uint32_t bb = v0 & 31U;
            for (uint32_t b = 0U; b < 4U; b++) {
                int32_t rl = (int8_t)((lw >> (b * 8U)) & 0xFFU);
                bool seen  = ((sw >> (bb + b)) & 1UL) != 0U;
                int32_t sc = !seen ? (rl * GPT_REP_PENALTY_UNSEEN)
                                   : ((rl > 0) ? (rl * GPT_REP_PENALTY_POS) : (rl * GPT_REP_PENALTY_NEG));
                if (sc > best_score) {
                    best_score = sc;
                    best_tid = v0 + b;
                }
            }
        }

        gen[gen_cnt++] = best_tid;
        cur_len += m_cur;
        uint64_t dt = neorv32_cpu_get_cycle() - c0;
        neorv32_uart0_printf("[LLM] step=%u tok=%u cycles=%u\r\n", step, best_tid, (uint32_t)dt);

        if ((best_tid == GPT_EOS_TOK_0) || (best_tid == GPT_EOS_TOK_2)) {
            break;
        }
    }

    neorv32_uart0_printf("[LLM] Generated %u tokens\r\nLLM FULL PASS\r\n", gen_cnt);
    return 0;
}
