#!/usr/bin/env python3
"""
Generate packed INT8 input/weight/quant/LUT tensors and bit-exact golden
reference for units/firmware/efpga_flex_demo/demo_vectors.h.

Workload: 1-tile 16x16x4 -> 16x16x8 3x3 Conv2D + per-channel bias + fixed-point
requantization + LeakyReLU 256-entry LUT.
"""

import sys
from pathlib import Path
import numpy as np

DEMO_DIR = Path(__file__).resolve().parent
SW_TOOLS = DEMO_DIR.parents[2] / "vendor" / "efpga_subsystem" / "SW_TOOLS"
sys.path.insert(0, str(SW_TOOLS))

import npu_pack as npu


def main():
    rng = np.random.default_rng(42)
    img_h, img_w, cin, cout = 16, 16, 4, 8

    x = rng.integers(-24, 25, size=(img_h, img_w, cin), dtype=np.int8)
    w = rng.integers(-16, 17, size=(3, 3, cin, cout), dtype=np.int8)
    bias = rng.integers(-400, 401, size=(cout,), dtype=np.int32)

    # Compute raw INT32 accumulators to pick clean signed 16-bit per-channel scales
    x_pad = np.pad(x.astype(np.int32), ((1, 1), (1, 1), (0, 0)), mode="constant")
    acc = np.zeros((img_h, img_w, cout), dtype=np.int64)
    for ky in range(3):
        for kx in range(3):
            patch = x_pad[ky : ky + img_h, kx : kx + img_w, :]
            acc += np.tensordot(patch, w[ky, kx].astype(np.int64), axes=([2], [0]))
    acc += bias.astype(np.int64)[None, None, :]

    m0 = np.zeros(cout, dtype=np.int16)
    sh = np.zeros(cout, dtype=np.int64)
    zp = np.array([-8, -4, 0, 4, 8, -2, 2, 6], dtype=np.int8)
    for c in range(cout):
        peak = max(int(np.max(np.abs(acc[:, :, c]))), 1)
        m0[c], sh[c], _ = npu.choose_quant_params(96.0 / peak, max_shift=20)

    lut = npu.make_leaky_relu_lut(neg_slope=0.25)
    gold = npu.ref_flex_conv(x, w, bias, m0, sh, zp, mode_1x1=False, lut=lut)

    act_words = npu.pack_flex_act(x)
    w_words, _ = npu.pack_flex_weights_3x3(w)
    b_words = bias.view(np.uint32)
    q_words = npu.pack_quant_groups(m0, sh, zp, pad_to=8)
    lut_words = npu.pack_lut(lut)
    gold_words = npu.pack_flex_act(gold)

    out_path = DEMO_DIR / "demo_vectors.h"
    npu.emit_c_header(
        out_path,
        guard="EFPGA_FLEX_DEMO_VECTORS_H",
        defines={
            "DEMO_IMG_H": img_h,
            "DEMO_IMG_W": img_w,
            "DEMO_CIN": cin,
            "DEMO_COUT": cout,
            "DEMO_COUT_GROUPS": cout // 8,
            "DEMO_ACT_WORDS": len(act_words),
            "DEMO_WEIGHT_WORDS": len(w_words),
            "DEMO_BIAS_WORDS": len(b_words),
            "DEMO_QUANT_WORDS": len(q_words),
            "DEMO_LUT_WORDS": len(lut_words),
            "DEMO_OUT_WORDS": len(gold_words),
        },
        arrays={
            "demo_act_init": (act_words, 4, True),
            "demo_weight_init": (w_words, 4, True),
            "demo_bias_init": (b_words, 4, True),
            "demo_quant_init": (q_words, 4, True),
            "demo_lut_init": (lut_words, 4, True),
            "demo_out_gold": (gold_words, 4, True),
        },
    )
    print(f"[OK] Wrote {out_path} (act={len(act_words)}w, w={len(w_words)}w, out={len(gold_words)}w)")


if __name__ == "__main__":
    main()
