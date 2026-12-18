#!/usr/bin/env python3
"""
Generate packed INT8 weights, biases, requant parameters, GELU LUT, input matrix,
and 100% bit-exact hardware golden output from a PyTorch nn.Module multi-tile 2-layer FFN
using explicit W8A8 Post-Training Quantization (PTQ) and custom hardware Q15 math:
  Layer 1 (fc1 + GELU): X[36, 16] @ W1[16, 72] + b1 -> H[36, 72]  (2 M-tiles x 2 N-tiles = 4 tiles)
  Layer 2 (fc2 Linear): H[36, 72] @ W2[72,  8] + b2 -> Y[36,  8]  (2 M-tiles x 1 N-tile  = 2 tiles)

Unlike TensorFlow/Keras (where TFLiteConverter exports Google's native INT8 scales and
zero points directly), PyTorch requires explicit PTQ calibration, per-channel symmetric
weight quantization, asymmetric zero-point bias folding, and Q15 (m0, shift) derivation
to match npu_requantizer_lane.sv bit-exact.
"""

import sys
from pathlib import Path
import numpy as np

try:
    import torch
    import torch.nn as nn
    import torch.nn.functional as F
except ImportError as exc:
    raise SystemExit(
        "PyTorch is required to regenerate net_data.h from transformer_net/gen_net.py "
        "(pre-generated net_data.h is already checked in for firmware builds)."
    ) from exc

NET_DIR = Path(__file__).resolve().parent
TOOLS_DIR = NET_DIR.parent / "tools"
sys.path.insert(0, str(TOOLS_DIR))

import npu_pack as npu

M_DIM = 36
K1_DIM = 16
N1_DIM = 72
N2_DIM = 8


class TwoLayerFFN(nn.Module):
    def __init__(self) -> None:
        super().__init__()
        self.fc1 = nn.Linear(K1_DIM, N1_DIM, bias=True)
        self.fc2 = nn.Linear(N1_DIM, N2_DIM, bias=True)

    def forward(self, x: torch.Tensor):
        h_lin = self.fc1(x)
        h_gelu = F.gelu(h_lin)
        y = self.fc2(h_gelu)
        return h_lin, h_gelu, y


def calibrate_symmetric(tensor: torch.Tensor) -> tuple[float, int]:
    """Symmetric INT8 activation scale (zero-point = 0)."""
    max_abs = float(tensor.abs().max().item())
    return max(max_abs / 127.0, 1e-8), 0


def calibrate_asymmetric(tensor: torch.Tensor) -> tuple[float, int]:
    """Asymmetric INT8 activation scale & zero-point covering [min, max] (ideal for GELU)."""
    tmin = min(float(tensor.min().item()), 0.0)
    tmax = max(float(tensor.max().item()), 0.0)
    scale = max((tmax - tmin) / 255.0, 1e-8)
    zp = int(np.clip(round(-128.0 - tmin / scale), -128, 127))
    return scale, zp


def quantize_linear_per_channel(
    layer: nn.Linear,
    s_in: float,
    zp_in: int,
    s_out: float,
    zp_out: int,
):
    """
    Per-channel symmetric weight quantization + zero-point bias folding + Q15 scale derivation:
      q_w[:, c] = clip(round(W[:, c] / s_w[c]), -127, 127)
      b_folded[c] = round(b[c] / (s_in * s_w[c])) - zp_in * sum_k(q_w[k, c])
      (m0[c], shift[c]) = Q15((s_in * s_w[c]) / s_out)
    """
    w_kn = layer.weight.detach().T.cpu().numpy().astype(np.float64)  # [K, N]
    b_n = layer.bias.detach().cpu().numpy().astype(np.float64)       # [N]

    s_w = np.maximum(np.max(np.abs(w_kn), axis=0) / 127.0, 1e-8)
    w_q = np.clip(np.round(w_kn / s_w[None, :]), -127, 127).astype(np.int8)

    b_int = np.round(b_n / (s_in * s_w)).astype(np.int64)
    b_folded = (b_int - int(zp_in) * np.sum(w_q.astype(np.int64), axis=0)).astype(np.int32)

    m0, shift = npu.compute_q15_from_scales(s_in, s_w, s_out)
    zp = np.full(w_q.shape[1], zp_out, dtype=np.int8)
    return w_q, b_folded, m0, shift, zp


def main() -> None:
    torch.manual_seed(1337)
    np.random.seed(1337)

    model = TwoLayerFFN().eval()
    with torch.no_grad():
        nn.init.uniform_(model.fc1.bias, -0.20, 0.20)
        nn.init.uniform_(model.fc2.bias, -0.20, 0.20)

        # Calibration pass in FP32 to determine activation quantization ranges
        cal_x = torch.empty((256, K1_DIM), dtype=torch.float32).uniform_(-1.5, 1.5)
        cal_h_lin, cal_h_gelu, cal_y = model(cal_x)

        s_in, zp_in = calibrate_symmetric(cal_x)
        s_fc1, zp_fc1 = calibrate_symmetric(cal_h_lin)
        s_gelu, zp_gelu = calibrate_asymmetric(cal_h_gelu)
        s_fc2, zp_fc2 = calibrate_symmetric(cal_y)

        # Quantize both Linear layers and derive exact hardware Q15 parameters
        w1_q, b1_f, m0_1, sh_1, zp_1 = quantize_linear_per_channel(model.fc1, s_in, zp_in, s_fc1, zp_fc1)
        w2_q, b2_f, m0_2, sh_2, zp_2 = quantize_linear_per_channel(model.fc2, s_gelu, zp_gelu, s_fc2, zp_fc2)

        # Build 256-entry hardware GELU LUT directly from torch.nn.functional.gelu
        gelu_lut = npu.make_activation_lut_from_fn(
            lambda rx: float(F.gelu(torch.tensor(rx, dtype=torch.float32)).item()),
            s_fc1, zp_fc1, s_gelu, zp_gelu,
        )

        # Test activation matrix [36, 16] quantized with (s_in, zp_in)
        x_fp32 = torch.empty((M_DIM, K1_DIM), dtype=torch.float32).uniform_(-1.2, 1.2)
        x_q = np.clip(np.round(x_fp32.numpy() / s_in) + zp_in, -128, 127).astype(np.int8)
        x_deq = torch.from_numpy(((x_q.astype(np.float32) - zp_in) * s_in))
        _, _, y_fp32 = model(x_deq)

    # Bit-exact hardware integer execution across both layers
    h1_hw = npu.ref_xfmr_gemm(x_q, w1_q, b1_f, m0_1, sh_1, zp_1, lut=gelu_lut)
    y2_hw = npu.ref_xfmr_gemm(h1_hw, w2_q, b2_f, m0_2, sh_2, zp_2, lut=None)
    assert h1_hw.shape == (M_DIM, N1_DIM) and y2_hw.shape == (M_DIM, N2_DIM)

    # Quantization quality sanity check vs FP32 PyTorch reference
    y_deq = (y2_hw.astype(np.float64) - zp_fc2) * s_fc2
    y_ref = y_fp32.numpy().astype(np.float64)
    cos_sim = float(np.dot(y_deq.ravel(), y_ref.ravel()) / (np.linalg.norm(y_deq) * np.linalg.norm(y_ref) + 1e-12))
    mae = float(np.mean(np.abs(y_deq - y_ref)))
    assert cos_sim > 0.995, f"Unexpected PTQ accuracy drop: cos_sim={cos_sim:.4f}"

    # Pack into hardware DMA layouts
    in_words = npu.pack_xfmr_mat(x_q)
    h1_words = npu.pack_xfmr_mat(h1_hw)
    gold_words = npu.pack_xfmr_mat(y2_hw)
    w1_words, _, _ = npu.pack_xfmr_weights(w1_q, m_dim=M_DIM)
    w2_words, _, _ = npu.pack_xfmr_weights(w2_q, m_dim=M_DIM)
    lut_words = npu.pack_lut(gelu_lut)

    out_path = NET_DIR / "net_data.h"
    npu.emit_c_header(
        out_path,
        guard="XFMR_NET_DATA_H",
        banner=(
            "Auto-generated from PyTorch nn.Module + custom W8A8 PTQ/Q15 math by transformer_net/gen_net.py "
            f"(multi-tile 36x16->36x72->36x8; FP32 vs INT8 cos_sim={cos_sim:.5f}, MAE={mae:.5f})"
        ),
        defines={
            "XFMR_NET_NUM_LAYERS": 2,
            "XFMR_NET_M": M_DIM,
            "XFMR_NET_M_STRIDE": npu.xfmr_m_stride(M_DIM),
            "XFMR_NET_L1_K": K1_DIM, "XFMR_NET_L1_N": N1_DIM,
            "XFMR_NET_L2_K": N1_DIM, "XFMR_NET_L2_N": N2_DIM,
            "XFMR_NET_BUF_WORDS": max(int(in_words.size), int(h1_words.size)),
            "XFMR_NET_IN_WORDS": int(in_words.size),
            "XFMR_NET_OUT_STRIPS": (N2_DIM + npu.LANES_PER_WORD - 1) // npu.LANES_PER_WORD,
            "XFMR_NET_OUT_WORDS": int(gold_words.size),
        },
        arrays={
            # CPU-only ROM data (.rodata in SRAM0)
            "xfmr_net_input":  (in_words, 4, True),
            "xfmr_net_golden": (gold_words, 4, True),
            # DMA-visible network parameters (.data in SRAM1, same 32 MB window as ping-pong buffers)
            "xfmr_l1_weights": (w1_words, 16, False),
            "xfmr_l1_bias":    (npu.pack_xfmr_bias(b1_f), 16, False),
            "xfmr_l1_quant":   (npu.pack_xfmr_quant(m0_1, sh_1, zp_1), 16, False),
            "xfmr_l2_weights": (w2_words, 16, False),
            "xfmr_l2_bias":    (npu.pack_xfmr_bias(b2_f), 16, False),
            "xfmr_l2_quant":   (npu.pack_xfmr_quant(m0_2, sh_2, zp_2), 16, False),
            "xfmr_gelu_lut":   (lut_words, 16, False),
        },
    )
    print(
        f"[OK] Wrote {out_path} from PyTorch custom W8A8 PTQ/Q15 "
        f"(36x16->36x72->36x8; zps: in={zp_in}, fc1={zp_fc1}, gelu={zp_gelu}, fc2={zp_fc2}; "
        f"FP32 vs INT8 cos_sim={cos_sim:.5f}, MAE={mae:.5f})"
    )


if __name__ == "__main__":
    main()
