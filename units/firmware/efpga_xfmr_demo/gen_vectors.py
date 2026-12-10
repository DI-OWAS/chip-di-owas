#!/usr/bin/env python3
"""
Generate packed INT8 matrix/weight/quant/LUT tensors and bit-exact golden
references for units/firmware/efpga_xfmr_demo/demo_vectors.h.

Workload: 1-tile 8x16x8 INT8 GEMM + per-channel bias + fixed-point requantization,
executed twice:
  - Pass 1: Linear GEMM (lut_en=0, skip_act_load=0)
  - Pass 2: GELU LUT GEMM (lut_en=1, skip_act_load=1, reuses pinned A in SRAM)
"""

import sys
from pathlib import Path
import numpy as np

DEMO_DIR = Path(__file__).resolve().parent
SW_TOOLS = DEMO_DIR.parents[2] / "vendor" / "efpga_subsystem" / "SW_TOOLS"
sys.path.insert(0, str(SW_TOOLS))

import npu_pack as npu


def main():
    rng = np.random.default_rng(1337)
    m_dim, k_dim, n_dim = 8, 16, 8

    a = rng.integers(-24, 25, size=(m_dim, k_dim), dtype=np.int8)
    b = rng.integers(-20, 21, size=(k_dim, n_dim), dtype=np.int8)
    bias = rng.integers(-500, 501, size=(n_dim,), dtype=np.int32)

    acc = a.astype(np.int64) @ b.astype(np.int64) + bias.astype(np.int64)[None, :]
    m0 = np.zeros(n_dim, dtype=np.int16)
    sh = np.zeros(n_dim, dtype=np.int64)
    zp = np.array([-10, -5, 0, 5, 10, -3, 3, 7], dtype=np.int8)
    for j in range(n_dim):
        peak = max(int(np.max(np.abs(acc[:, j]))), 1)
        m0[j], sh[j], _ = npu.choose_quant_params(96.0 / peak, max_shift=20)

    lut = npu.make_gelu_lut(in_scale=0.05, out_scale=0.05)
    gold_lin = npu.ref_xfmr_gemm(a, b, bias, m0, sh, zp, lut=None)
    gold_lut = npu.ref_xfmr_gemm(a, b, bias, m0, sh, zp, lut=lut)

    act_words = npu.pack_xfmr_mat(a)
    w_words, _, _ = npu.pack_xfmr_weights(b, m_dim=m_dim)
    b_words = npu.pack_xfmr_bias(bias).view(np.uint32)
    q_words = npu.pack_xfmr_quant(m0, sh, zp)
    lut_words = npu.pack_lut(lut)
    lin_words = npu.pack_xfmr_mat(gold_lin)
    gelu_words = npu.pack_xfmr_mat(gold_lut)

    out_path = DEMO_DIR / "demo_vectors.h"
    npu.emit_c_header(
        out_path,
        guard="EFPGA_XFMR_DEMO_VECTORS_H",
        defines={
            "DEMO_M_DIM": m_dim,
            "DEMO_K_DIM": k_dim,
            "DEMO_N_DIM": n_dim,
            "DEMO_M_STRIDE": 32,
            "DEMO_ACT_WORDS": len(act_words),
            "DEMO_WEIGHT_WORDS": len(w_words),
            "DEMO_BIAS_WORDS": len(b_words),
            "DEMO_QUANT_WORDS": len(q_words),
            "DEMO_LUT_WORDS": len(lut_words),
            "DEMO_OUT_WORDS": len(lin_words),
        },
        arrays={
            "demo_act_init": (act_words, 4, True),
            "demo_weight_init": (w_words, 4, True),
            "demo_bias_init": (b_words, 4, True),
            "demo_quant_init": (q_words, 4, True),
            "demo_lut_init": (lut_words, 4, True),
            "demo_out_lin_gold": (lin_words, 4, True),
            "demo_out_lut_gold": (gelu_words, 4, True),
        },
    )
    print(f"[OK] Wrote {out_path} (act={len(act_words)}w, w={len(w_words)}w, out={len(lin_words)}w)")


if __name__ == "__main__":
    main()
