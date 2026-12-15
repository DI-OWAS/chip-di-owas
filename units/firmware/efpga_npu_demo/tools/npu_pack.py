#!/usr/bin/env python3
"""
units/firmware/efpga_npu_demo/tools/npu_pack.py
OWAS eFPGA Subsystem — Bit-Exact Tensor Packer & Golden Reference (NumPy-Only)

Provides pure-Python + NumPy (zero PyTorch dependency) packing, unpacking,
quantizer encoding, LUT construction, C header generation, and bit-exact
hardware reference math for both checked-in OWAS eFPGA NPU bitstreams:
  - `flex.bin`        : Dual-mode 3x3 & 1x1 Conv2D + LUT + 2x2 MaxPool
  - `transformer.bin` : Sub-paged 32x64 GEMM + LUT + Causal Masking

Hardware Requantizer Contract (npu_requantizer_lane.sv):
  - `m0` is a SIGNED 16-bit multiplier (`-32768..32767`); positive scales use
    `0..32767` (never >= 32768, which sign-extends negative in hardware).
  - `shift` is an unsigned 6-bit right shift (`0..47`).
  - `zp` is a signed 8-bit zero point (`-128..127`).
  - Rounding is round-half-away-from-zero before arithmetic right-shift and
    int8 saturation clamp `[-128, 127]`.
"""

import argparse
import math
from pathlib import Path
from typing import Dict, Optional, Tuple

import numpy as np


# =============================================================================
# Hardware Architecture & Packing Constants
# =============================================================================

PE_DIM = 8
LANES_PER_WORD = 4
BITS_PER_BYTE = 8
INT8_MIN = -128
INT8_MAX = 127

QUANT_M0_MAX = 32767
QUANT_M0_MASK = 0xFFFF
QUANT_SHIFT_MAX = 47
QUANT_SHIFT_MASK = 0x3F
QUANT_SHIFT_BIT = 16
QUANT_ZP_MASK = 0xFF
QUANT_ZP_BIT = 22

LUT_ENTRIES = 256
LUT_SIGNED_OFFSET = 128

FLEX_KERNEL_3X3_DIM = 3
FLEX_KERNEL_3X3_TAPS = FLEX_KERNEL_3X3_DIM * FLEX_KERNEL_3X3_DIM
FLEX_STRIP_ROWS = 4
FLEX_W_STRIDES = (16, 32, 64, 128, 256, 512)
FLEX_PASS_WORDS_3X3 = 2 * PE_DIM
FLEX_PASS_WORDS_1X1 = PE_DIM
FLEX_POOL_DIM = 2

XFMR_M_TILE = 32
XFMR_N_TILE = 64
XFMR_N_BLKS_MAX = XFMR_N_TILE // PE_DIM
XFMR_WEIGHT_BLK_WORDS = 2 * PE_DIM
XFMR_WEIGHT_BLK_BYTES = PE_DIM * PE_DIM
XFMR_KCHUNK_THRESHOLDS = ((4, 1024), (8, 512), (16, 256))
XFMR_KCHUNK_DEFAULT = 128

C_WORDS_PER_LINE = 8
C_BYTES_PER_LINE = 16


def _pack_u32_le(b0: int, b1: int, b2: int, b3: int) -> np.uint32:
    return np.uint32(
        b0 | (b1 << BITS_PER_BYTE) | (b2 << (2 * BITS_PER_BYTE)) | (b3 << (3 * BITS_PER_BYTE))
    )


# =============================================================================
# Shared Hardware Arithmetic & Quantizer / LUT Packing
# =============================================================================

def hw_requantize_per_channel(
    acc: np.ndarray,
    m0: np.ndarray,
    shift: np.ndarray,
    zp: np.ndarray,
    channel_axis: int = -1,
) -> np.ndarray:
    """Bit-exact model of `npu_requantizer_lane.sv` (round-half-away-from-zero)."""
    acc_i64 = np.asarray(acc, dtype=np.int64)
    m0_arr = np.asarray(m0, dtype=np.int16).astype(np.int64)
    sh_arr = np.asarray(shift, dtype=np.int64)
    zp_arr = np.asarray(zp, dtype=np.int8).astype(np.int64)

    shape = [1] * acc_i64.ndim
    shape[channel_axis] = -1
    m0_b = m0_arr.reshape(shape)
    sh_b = sh_arr.reshape(shape)
    zp_b = zp_arr.reshape(shape)

    prod = acc_i64 * m0_b
    pos_sh = sh_b > 0
    safe_sh = np.where(pos_sh, sh_b, 1)
    rnd = np.where(pos_sh, (np.int64(1) << (safe_sh - 1)) - (prod < 0).astype(np.int64), np.int64(0))
    shifted = np.where(pos_sh, (prod + rnd) >> safe_sh, prod)
    out = np.clip(shifted + zp_b, INT8_MIN, INT8_MAX)
    return out.astype(np.int8)


def choose_quant_params(real_scale: float, zp: int = 0, max_shift: int = 31) -> Tuple[int, int, int]:
    """Converts a positive float scale into a valid hardware `(m0, shift, zp)` triple."""
    if real_scale <= 0.0:
        return 0, 0, int(np.clip(zp, INT8_MIN, INT8_MAX))
    best_m0, best_sh = 1, 0
    for sh in range(max_shift, -1, -1):
        m0 = int(round(real_scale * (1 << sh)))
        if 1 <= m0 <= QUANT_M0_MAX:
            best_m0, best_sh = m0, sh
            break
    return best_m0, best_sh, int(np.clip(zp, INT8_MIN, INT8_MAX))


def compute_q15_from_scales(
    s_in: float,
    s_w_arr: np.ndarray,
    s_out: float,
) -> Tuple[np.ndarray, np.ndarray]:
    """Derives per-channel Q15 `(m0, shift)` directly from TFLite `(s_in, s_w, s_out)` scales."""
    s_w = np.ravel(np.asarray(s_w_arr, dtype=np.float64))
    m0_list, sh_list = [], []
    for sw in s_w:
        real_scale = (float(s_in) * float(sw)) / float(s_out)
        if real_scale <= 0.0:
            m0_list.append(0)
            sh_list.append(0)
            continue
        sig, exp = math.frexp(real_scale)
        m0 = int(round(sig * (1 << 15)))
        if m0 == (1 << 15):
            m0 //= 2
            exp += 1
        shift = -exp + 15
        if shift < 0 or shift > QUANT_SHIFT_MAX:
            m0, shift, _ = choose_quant_params(real_scale, max_shift=QUANT_SHIFT_MAX)
        m0_list.append(m0)
        sh_list.append(shift)
    return np.array(m0_list, dtype=np.int16), np.array(sh_list, dtype=np.int64)


def make_activation_lut_from_fn(
    fn,
    s_in: float,
    zp_in: int,
    s_out: float,
    zp_out: int,
) -> np.ndarray:
    """Builds a 256-entry INT8 hardware LUT matching a TFLite quantized activation."""
    lut = np.zeros(LUT_ENTRIES, dtype=np.int8)
    for addr in range(LUT_ENTRIES):
        q_in = addr - LUT_ENTRIES if addr >= LUT_SIGNED_OFFSET else addr
        real_x = (q_in - int(zp_in)) * float(s_in)
        real_y = float(fn(real_x))
        q_out = int(round(real_y / float(s_out))) + int(zp_out)
        lut[addr] = np.int8(np.clip(q_out, INT8_MIN, INT8_MAX))
    return lut


def pack_quant_word(m0: int, shift: int, zp: int) -> np.uint32:
    """Packs one lane's `(m0, shift, zp)` into the 30-bit hardware quant word."""
    m0_i16 = int(np.int16(m0))
    if not (0 <= shift <= QUANT_SHIFT_MAX):
        raise ValueError(f"shift={shift} out of hardware range [0, {QUANT_SHIFT_MAX}]")
    zp_i8 = int(np.int8(zp))
    word = (
        (m0_i16 & QUANT_M0_MASK)
        | ((shift & QUANT_SHIFT_MASK) << QUANT_SHIFT_BIT)
        | ((zp_i8 & QUANT_ZP_MASK) << QUANT_ZP_BIT)
    )
    return np.uint32(word)


def pack_quant_groups(m0: np.ndarray, shift: np.ndarray, zp: np.ndarray, pad_to: int = PE_DIM) -> np.ndarray:
    """
    Packs per-channel quantizer configs in hardware shift-chain order.
    Within every 8-channel block, channel `g*8 + 7` is emitted first and `g*8 + 0`
    last because `quant_shift_chain.sv` shifts index 0 into lane 7.
    """
    m0 = np.asarray(m0, dtype=np.int16).ravel()
    shift = np.asarray(shift, dtype=np.int64).ravel()
    zp = np.asarray(zp, dtype=np.int8).ravel()
    if not (m0.size == shift.size == zp.size):
        raise ValueError("m0, shift, and zp must have identical length")
    if pad_to % PE_DIM != 0 or pad_to < PE_DIM:
        raise ValueError(f"pad_to must be a positive multiple of {PE_DIM}")

    n_ch = m0.size
    n_pad = ((n_ch + pad_to - 1) // pad_to) * pad_to
    out = np.zeros(n_pad, dtype=np.uint32)
    for g in range(n_pad // PE_DIM):
        for lane in range(PE_DIM):
            ch = g * PE_DIM + ((PE_DIM - 1) - lane)
            if ch < n_ch:
                out[g * PE_DIM + lane] = pack_quant_word(int(m0[ch]), int(shift[ch]), int(zp[ch]))
    return out


def pack_lut(lut_256: np.ndarray) -> np.ndarray:
    """Packs a 256-entry signed INT8 LUT (indexed by uint8(x)) into 64 LE uint32 words."""
    lut = np.asarray(lut_256, dtype=np.int8).ravel()
    if lut.size != LUT_ENTRIES:
        raise ValueError(f"LUT must have exactly {LUT_ENTRIES} entries (got {lut.size})")
    u8 = lut.view(np.uint8)
    return np.frombuffer(u8.tobytes(), dtype="<u4").copy()


def apply_lut(x_i8: np.ndarray, lut_256: np.ndarray) -> np.ndarray:
    """Applies a 256-entry INT8 LUT using hardware unsigned-byte indexing."""
    lut = np.asarray(lut_256, dtype=np.int8).ravel()
    idx = np.asarray(x_i8, dtype=np.int8).view(np.uint8)
    return lut[idx]


def make_relu_lut() -> np.ndarray:
    """Builds a 256-entry INT8 ReLU LUT (`max(0, x)`)."""
    lut = np.zeros(LUT_ENTRIES, dtype=np.int8)
    for i in range(LUT_ENTRIES):
        x = i - LUT_ENTRIES if i >= LUT_SIGNED_OFFSET else i
        lut[i] = np.int8(max(0, x))
    return lut


def make_leaky_relu_lut(neg_slope: float = 0.125) -> np.ndarray:
    """Builds a 256-entry INT8 LeakyReLU LUT."""
    lut = np.zeros(LUT_ENTRIES, dtype=np.int8)
    for i in range(LUT_ENTRIES):
        x = i - LUT_ENTRIES if i >= LUT_SIGNED_OFFSET else i
        y = x if x >= 0 else int(round(x * neg_slope))
        lut[i] = np.int8(np.clip(y, INT8_MIN, INT8_MAX))
    return lut


def make_gelu_lut(in_scale: float = 1.0 / 16.0, out_scale: float = 1.0 / 16.0) -> np.ndarray:
    """Builds a 256-entry INT8 exact-erf GELU LUT."""
    lut = np.zeros(LUT_ENTRIES, dtype=np.int8)
    for i in range(LUT_ENTRIES):
        x_q = i - LUT_ENTRIES if i >= LUT_SIGNED_OFFSET else i
        x_f = x_q * in_scale
        y_f = 0.5 * x_f * (1.0 + math.erf(x_f / math.sqrt(2.0)))
        lut[i] = np.int8(np.clip(round(y_f / out_scale), INT8_MIN, INT8_MAX))
    return lut


def make_silu_lut(in_scale: float = 1.0 / 16.0, out_scale: float = 1.0 / 16.0) -> np.ndarray:
    """Builds a 256-entry INT8 SiLU (`x * sigmoid(x)`) LUT."""
    lut = np.zeros(LUT_ENTRIES, dtype=np.int8)
    for i in range(LUT_ENTRIES):
        x_q = i - LUT_ENTRIES if i >= LUT_SIGNED_OFFSET else i
        x_f = x_q * in_scale
        y_f = x_f / (1.0 + math.exp(-x_f))
        lut[i] = np.int8(np.clip(round(y_f / out_scale), INT8_MIN, INT8_MAX))
    return lut


# =============================================================================
# Flex Soft-Logic (flex.bin) Packers & Bit-Exact Reference
# =============================================================================

def flex_w_stride(w_dim: int) -> int:
    """Power-of-two horizontal word stride enforced by `npu_flex_sequencer`."""
    for stride in FLEX_W_STRIDES:
        if w_dim <= stride:
            return stride
    raise ValueError(f"Unsupported width W={w_dim} (max {FLEX_W_STRIDES[-1]})")


def pack_flex_act(tensor_hwc: np.ndarray) -> np.ndarray:
    """
    Packs `[H, W, C]` INT8 activations into `flex.bin` continuous strip layout:
      `[C][ceil(H/4)][W_stride][4]` where each 32-bit word packs 4 vertical rows
      `{row3, row2, row1, row0}` in little-endian byte order.
    """
    t = np.asarray(tensor_hwc, dtype=np.int8)
    if t.ndim != 3:
        raise ValueError(f"Expected 3D [H, W, C] tensor, got shape {t.shape}")
    h, w, c = t.shape
    num_strips = (h + FLEX_STRIP_ROWS - 1) // FLEX_STRIP_ROWS
    w_stride = flex_w_stride(w)

    buf = np.zeros((c, num_strips, w_stride, FLEX_STRIP_ROWS), dtype=np.uint8)
    u8 = t.view(np.uint8)
    for strip in range(num_strips):
        y0 = strip * FLEX_STRIP_ROWS
        rows = min(FLEX_STRIP_ROWS, h - y0)
        buf[:, strip, :w, :rows] = np.transpose(u8[y0 : y0 + rows, :w, :], (2, 1, 0))
    return np.frombuffer(buf.tobytes(), dtype="<u4").copy()


def unpack_flex_act(words_u32: np.ndarray, h: int, w: int, c: int) -> np.ndarray:
    """Unpacks `flex.bin` `[C][ceil(H/4)][W_stride][4]` words back to `[H, W, C]` INT8."""
    num_strips = (h + FLEX_STRIP_ROWS - 1) // FLEX_STRIP_ROWS
    w_stride = flex_w_stride(w)
    expected = c * num_strips * w_stride
    words = np.asarray(words_u32, dtype="<u4").ravel()
    if words.size < expected:
        raise ValueError(f"Buffer too small: got {words.size} words, need {expected}")

    raw = np.frombuffer(words[:expected].tobytes(), dtype=np.int8).reshape(
        c, num_strips, w_stride, FLEX_STRIP_ROWS
    )
    out = np.zeros((h, w, c), dtype=np.int8)
    for strip in range(num_strips):
        y0 = strip * FLEX_STRIP_ROWS
        rows = min(FLEX_STRIP_ROWS, h - y0)
        out[y0 : y0 + rows, :w, :] = np.transpose(raw[:, strip, :w, :rows], (2, 1, 0))
    return out


def pack_flex_weights_3x3(weights_kh_kw_cin_cout: np.ndarray) -> Tuple[np.ndarray, int]:
    """
    Packs `[3, 3, Cin, Cout]` INT8 weights for `flex.bin` 3x3 mode.
    Returns `(words_u32, num_passes)` where `num_passes = ceil(9 * Cin / 8)`.
    Each pass consumes 16 words (64 bytes), packing 8 systolic rows across 2 halves
    with reversed output columns (`col = 7 - b`).
    """
    w = np.asarray(weights_kh_kw_cin_cout, dtype=np.int8)
    if w.ndim != 4 or w.shape[0] != FLEX_KERNEL_3X3_DIM or w.shape[1] != FLEX_KERNEL_3X3_DIM:
        raise ValueError(f"Expected [3, 3, Cin, Cout] weights, got shape {w.shape}")
    _, _, cin, cout = w.shape
    cout_groups = (cout + PE_DIM - 1) // PE_DIM
    num_passes = (FLEX_KERNEL_3X3_TAPS * cin + PE_DIM - 1) // PE_DIM

    flat_taps = np.zeros((num_passes * PE_DIM, cout_groups * PE_DIM), dtype=np.uint8)
    u8 = w.view(np.uint8)
    for c_in in range(cin):
        for ky in range(FLEX_KERNEL_3X3_DIM):
            for kx in range(FLEX_KERNEL_3X3_DIM):
                g_idx = c_in * FLEX_KERNEL_3X3_TAPS + ky * FLEX_KERNEL_3X3_DIM + kx
                flat_taps[g_idx, :cout] = u8[ky, kx, c_in, :]

    words = np.zeros(cout_groups * num_passes * FLEX_PASS_WORDS_3X3, dtype=np.uint32)
    idx = 0
    for g in range(cout_groups):
        for p in range(num_passes):
            for b in range(PE_DIM):
                col = g * PE_DIM + ((PE_DIM - 1) - b)
                r0, r1, r2, r3 = flat_taps[p * PE_DIM : p * PE_DIM + LANES_PER_WORD, col]
                words[idx + b] = _pack_u32_le(int(r0), int(r1), int(r2), int(r3))
                r4, r5, r6, r7 = flat_taps[p * PE_DIM + LANES_PER_WORD : (p + 1) * PE_DIM, col]
                words[idx + PE_DIM + b] = _pack_u32_le(int(r4), int(r5), int(r6), int(r7))
            idx += FLEX_PASS_WORDS_3X3
    return words, num_passes


def pack_flex_weights_1x1(weights_cin_cout: np.ndarray) -> Tuple[np.ndarray, int]:
    """
    Packs `[Cin, Cout]` INT8 weights for `flex.bin` 1x1 mode (`MODE_1X1 = 1`).
    Returns `(words_u32, num_passes)` where `num_passes = ceil(Cin / 4)`.
    Each pass consumes 8 words (32 bytes), packing 4 input channels per word
    with reversed output columns (`col = 7 - b`).
    """
    w = np.asarray(weights_cin_cout, dtype=np.int8)
    if w.ndim != 2:
        raise ValueError(f"Expected 2D [Cin, Cout] weights, got shape {w.shape}")
    cin, cout = w.shape
    cout_groups = (cout + PE_DIM - 1) // PE_DIM
    num_passes = (cin + LANES_PER_WORD - 1) // LANES_PER_WORD

    padded = np.zeros((num_passes * LANES_PER_WORD, cout_groups * PE_DIM), dtype=np.uint8)
    padded[:cin, :cout] = w.view(np.uint8)

    words = np.zeros(cout_groups * num_passes * FLEX_PASS_WORDS_1X1, dtype=np.uint32)
    idx = 0
    for g in range(cout_groups):
        for p in range(num_passes):
            for b in range(PE_DIM):
                col = g * PE_DIM + ((PE_DIM - 1) - b)
                b0, b1, b2, b3 = padded[p * LANES_PER_WORD : (p + 1) * LANES_PER_WORD, col]
                words[idx + b] = _pack_u32_le(int(b0), int(b1), int(b2), int(b3))
            idx += FLEX_PASS_WORDS_1X1
    return words, num_passes


def ref_flex_conv(
    act_hwc: np.ndarray,
    weights: np.ndarray,
    bias: np.ndarray,
    m0: np.ndarray,
    shift: np.ndarray,
    zp: np.ndarray,
    mode_1x1: bool = False,
    lut: Optional[np.ndarray] = None,
    pool_s2: bool = False,
    pool_s1: bool = False,
) -> np.ndarray:
    """Bit-exact golden reference for `flex.bin` (3x3 or 1x1 Conv + Requant + LUT + MaxPool)."""
    if pool_s2 and pool_s1:
        raise ValueError("pool_s2 and pool_s1 are mutually exclusive")

    x = np.asarray(act_hwc, dtype=np.int8).astype(np.int32)
    h, w, cin = x.shape
    b_i32 = np.asarray(bias, dtype=np.int32).ravel()

    if mode_1x1:
        wt = np.asarray(weights, dtype=np.int8).astype(np.int32)
        if wt.shape[0] != cin:
            raise ValueError(f"1x1 weight Cin={wt.shape[0]} != act Cin={cin}")
        cout = wt.shape[1]
        acc = np.tensordot(x, wt, axes=([2], [0])) + b_i32.reshape(1, 1, cout)
    else:
        wt = np.asarray(weights, dtype=np.int8).astype(np.int32)
        if wt.shape[:3] != (FLEX_KERNEL_3X3_DIM, FLEX_KERNEL_3X3_DIM, cin):
            raise ValueError(f"3x3 weight shape {wt.shape} incompatible with Cin={cin}")
        cout = wt.shape[3]
        x_pad = np.pad(x, ((1, 1), (1, 1), (0, 0)), mode="constant", constant_values=0)
        acc = np.zeros((h, w, cout), dtype=np.int32)
        for ky in range(FLEX_KERNEL_3X3_DIM):
            for kx in range(FLEX_KERNEL_3X3_DIM):
                acc += np.tensordot(x_pad[ky : ky + h, kx : kx + w, :], wt[ky, kx], axes=([2], [0]))
        acc += b_i32.reshape(1, 1, cout)

    q = hw_requantize_per_channel(acc, m0, shift, zp, channel_axis=-1)
    if lut is not None:
        q = apply_lut(q, lut)

    if pool_s2:
        h_out, w_out = h // FLEX_POOL_DIM, w // FLEX_POOL_DIM
        q_crop = q[: h_out * FLEX_POOL_DIM, : w_out * FLEX_POOL_DIM, :]
        q = q_crop.reshape(h_out, FLEX_POOL_DIM, w_out, FLEX_POOL_DIM, cout).max(axis=(1, 3))
    elif pool_s1:
        q_pad = np.pad(q, ((0, 1), (0, 1), (0, 0)), mode="constant", constant_values=INT8_MIN)
        q = np.maximum(
            np.maximum(q_pad[0:h, 0:w, :], q_pad[0:h, 1 : w + 1, :]),
            np.maximum(q_pad[1 : h + 1, 0:w, :], q_pad[1 : h + 1, 1 : w + 1, :]),
        )
    return q.astype(np.int8)


# =============================================================================
# Transformer Soft-Logic (transformer.bin) Packers & Bit-Exact Reference
# =============================================================================

def xfmr_m_stride(m_dim: int, compact_m1: bool = False) -> int:
    """Row stride (in 32-bit words) for `transformer.bin` activation/output strip layout."""
    if compact_m1 and m_dim == 1:
        return 1
    return ((m_dim + XFMR_M_TILE - 1) // XFMR_M_TILE) * XFMR_M_TILE


def xfmr_max_k_chunk(m_dim: int) -> int:
    """Maximum K-chunk that fits inside the adaptive Activation SRAM packing mode."""
    for m_thresh, k_chunk in XFMR_KCHUNK_THRESHOLDS:
        if m_dim <= m_thresh:
            return k_chunk
    return XFMR_KCHUNK_DEFAULT


def pack_xfmr_mat(mat_2d: np.ndarray, compact_m1: bool = False) -> np.ndarray:
    """
    Packs `[M, Cols]` INT8 matrix into `transformer.bin` strip layout:
      `[ceil(Cols/4)][M_stride][4]` where each 32-bit word packs 4 consecutive
      columns `{c+3, c+2, c+1, c+0}` in little-endian byte order.
    """
    m = np.asarray(mat_2d, dtype=np.int8)
    if m.ndim != 2:
        raise ValueError(f"Expected 2D [M, Cols] matrix, got shape {m.shape}")
    m_dim, cols = m.shape
    m_stride = xfmr_m_stride(m_dim, compact_m1=compact_m1)
    num_strips = (cols + LANES_PER_WORD - 1) // LANES_PER_WORD

    buf = np.zeros((num_strips, m_stride, LANES_PER_WORD), dtype=np.uint8)
    u8 = m.view(np.uint8)
    for s in range(num_strips):
        c0 = s * LANES_PER_WORD
        lanes = min(LANES_PER_WORD, cols - c0)
        buf[s, :m_dim, :lanes] = u8[:, c0 : c0 + lanes]
    return np.frombuffer(buf.tobytes(), dtype="<u4").copy()


def unpack_xfmr_mat(words_u32: np.ndarray, m_dim: int, cols: int, compact_m1: bool = False) -> np.ndarray:
    """Unpacks `transformer.bin` `[ceil(Cols/4)][M_stride][4]` words back to `[M, Cols]` INT8."""
    m_stride = xfmr_m_stride(m_dim, compact_m1=compact_m1)
    num_strips = (cols + LANES_PER_WORD - 1) // LANES_PER_WORD
    expected = num_strips * m_stride
    words = np.asarray(words_u32, dtype="<u4").ravel()
    if words.size < expected:
        raise ValueError(f"Buffer too small: got {words.size} words, need {expected}")

    raw = np.frombuffer(words[:expected].tobytes(), dtype=np.int8).reshape(
        num_strips, m_stride, LANES_PER_WORD
    )
    out = np.zeros((m_dim, cols), dtype=np.int8)
    for s in range(num_strips):
        c0 = s * LANES_PER_WORD
        lanes = min(LANES_PER_WORD, cols - c0)
        out[:, c0 : c0 + lanes] = raw[s, :m_dim, :lanes]
    return out


def pack_xfmr_weights(
    b_kn: np.ndarray,
    m_dim: int = XFMR_M_TILE,
    force_full_n_blks: bool = False,
) -> Tuple[np.ndarray, int, int]:
    """
    Packs `[K, N]` INT8 weight matrix in `transformer.bin` streaming tile order:
      - Outer loop `tn = 0 .. ceil(N/64) - 1`
      - Middle loop `kc = 0 .. ceil(K/max_k_chunk) - 1`
      - Inner loop `p = 0 .. ceil(k_valid/8) - 1`, `nb = 0 .. n_blks - 1`
      - Each `(p, nb)` block is 16 words (64 bytes): beats 0..7 carry `k = p*8 + [0..3]`
        and beats 8..15 carry `k = p*8 + [4..7]`, with `col = n_start + nb*8 + (7 - beat)`.

    Returns `(words_u32, w_tn_stride_bytes, w_kc_stride_bytes)`.
    """
    b = np.asarray(b_kn, dtype=np.int8)
    if b.ndim != 2:
        raise ValueError(f"Expected 2D [K, N] weight matrix, got shape {b.shape}")
    k_dim, n_dim = b.shape
    max_kc = xfmr_max_k_chunk(m_dim)
    num_tn = (n_dim + XFMR_N_TILE - 1) // XFMR_N_TILE
    num_kc = (k_dim + max_kc - 1) // max_kc

    u8 = b.view(np.uint8)
    chunks = []
    for tn in range(num_tn):
        n_start = tn * XFMR_N_TILE
        n_cols_tile = min(XFMR_N_TILE, n_dim - n_start)
        n_blks = XFMR_N_BLKS_MAX if force_full_n_blks else (n_cols_tile + PE_DIM - 1) // PE_DIM
        for kc in range(num_kc):
            k_start = kc * max_kc
            k_valid = min(max_kc, k_dim - k_start)
            k_passes = (k_valid + PE_DIM - 1) // PE_DIM
            tile_words = np.zeros(k_passes * n_blks * XFMR_WEIGHT_BLK_WORDS, dtype=np.uint32)
            idx = 0
            for p in range(k_passes):
                for nb in range(n_blks):
                    for beat in range(PE_DIM):
                        col = n_start + nb * PE_DIM + ((PE_DIM - 1) - beat)
                        if col < n_dim:
                            k0 = k_start + p * PE_DIM
                            vals = [
                                int(u8[k0 + off, col]) if (k0 + off) < k_dim else 0
                                for off in range(PE_DIM)
                            ]
                            tile_words[idx + beat] = _pack_u32_le(vals[0], vals[1], vals[2], vals[3])
                            tile_words[idx + PE_DIM + beat] = _pack_u32_le(vals[4], vals[5], vals[6], vals[7])
                    idx += XFMR_WEIGHT_BLK_WORDS
            chunks.append(tile_words)

    w_kc_stride_bytes = ((max_kc + PE_DIM - 1) // PE_DIM) * XFMR_N_BLKS_MAX * XFMR_WEIGHT_BLK_BYTES
    total_k_passes = sum((min(max_kc, k_dim - kc * max_kc) + PE_DIM - 1) // PE_DIM for kc in range(num_kc))
    w_tn_stride_bytes = total_k_passes * XFMR_N_BLKS_MAX * XFMR_WEIGHT_BLK_BYTES
    return np.concatenate(chunks) if chunks else np.zeros(0, dtype=np.uint32), w_tn_stride_bytes, w_kc_stride_bytes


def pack_xfmr_bias(bias_n: np.ndarray) -> np.ndarray:
    """Packs `[N]` INT32 biases padded to 64-entry N-tile boundaries (or 8 for single tile)."""
    b = np.asarray(bias_n, dtype=np.int32).ravel()
    pad_unit = XFMR_N_TILE if b.size > XFMR_N_TILE else PE_DIM
    n_pad = ((b.size + pad_unit - 1) // pad_unit) * pad_unit
    out = np.zeros(n_pad, dtype=np.int32)
    out[: b.size] = b
    return out


def pack_xfmr_quant(m0: np.ndarray, shift: np.ndarray, zp: np.ndarray) -> np.ndarray:
    """Packs `[N]` quantizer configs in reversed 8-col shift-chain order, padded per N-tile."""
    n = np.asarray(m0).size
    pad_unit = XFMR_N_TILE if n > XFMR_N_TILE else PE_DIM
    return pack_quant_groups(m0, shift, zp, pad_to=pad_unit)


def ref_xfmr_gemm(
    a_mk: np.ndarray,
    b_kn: np.ndarray,
    bias: Optional[np.ndarray],
    m0: np.ndarray,
    shift: np.ndarray,
    zp: np.ndarray,
    lut: Optional[np.ndarray] = None,
    causal_mask: bool = False,
) -> np.ndarray:
    """Bit-exact golden reference for `transformer.bin` INT8 GEMM + Bias + Requant + LUT + Causal Mask."""
    a = np.asarray(a_mk, dtype=np.int8).astype(np.int32)
    b = np.asarray(b_kn, dtype=np.int8).astype(np.int32)
    m_dim, k_dim = a.shape
    k_b, n_dim = b.shape
    if k_dim != k_b:
        raise ValueError(f"Inner dimension mismatch: A={a.shape}, B={b.shape}")

    acc = a @ b
    if bias is not None:
        acc = acc + np.asarray(bias, dtype=np.int32).reshape(1, n_dim)

    q = hw_requantize_per_channel(acc, m0, shift, zp, channel_axis=1)
    if causal_mask:
        rows = np.arange(m_dim)[:, None]
        cols = np.arange(n_dim)[None, :]
        q = np.where(cols > rows, np.int8(INT8_MIN), q)
    if lut is not None:
        q = apply_lut(q, lut)
    return q.astype(np.int8)


# =============================================================================
# C Header & Binary Export Helpers
# =============================================================================

def emit_c_header(
    out_path: Path,
    guard: str,
    defines: Dict[str, int],
    arrays: Dict[str, Tuple[np.ndarray, int, bool]],
    banner: str = "Auto-generated by units/firmware/efpga_npu_demo/tools/npu_pack.py",
) -> None:
    """
    Emits a clean C99 header with aligned packed arrays for bare-metal firmware.
    Each entry in `arrays` maps `symbol_name -> (ndarray, alignment_bytes, is_const)`.
    Supported dtypes: uint32 (`uint32_t`), int32 (`int32_t`), int8 (`int8_t`).
    """
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"/* {banner} */\n")
        f.write(f"#ifndef {guard}\n#define {guard}\n\n")
        f.write("#include <stdint.h>\n\n")
        for k, v in defines.items():
            f.write(f"#define {k} {v}U\n")
        if defines:
            f.write("\n")

        for name, (arr, align, is_const) in arrays.items():
            flat = np.asarray(arr).ravel()
            qual = "static const " if is_const else "static "
            align_attr = f" __attribute__((aligned({align})))" if align > 0 else ""
            if flat.dtype == np.uint32:
                ctype = "uint32_t"
                fmt = lambda x: f"0x{int(x):08X}U"
                per_line = C_WORDS_PER_LINE
            elif flat.dtype == np.int32:
                ctype = "int32_t"
                fmt = lambda x: f"{int(x)}"
                per_line = C_WORDS_PER_LINE
            elif flat.dtype == np.int8:
                ctype = "int8_t"
                fmt = lambda x: f"{int(x)}"
                per_line = C_BYTES_PER_LINE
            else:
                raise TypeError(f"Unsupported array dtype {flat.dtype} for '{name}'")

            f.write(f"{qual}{ctype}{align_attr} {name}[{flat.size}] = {{\n")
            for i in range(0, flat.size, per_line):
                chunk = ", ".join(fmt(x) for x in flat[i : i + per_line])
                comma = "," if (i + per_line) < flat.size else ""
                f.write(f"    {chunk}{comma}\n")
            f.write("};\n\n")
        f.write(f"#endif /* {guard} */\n")


# =============================================================================
# Built-in Self-Test
# =============================================================================

def run_self_test() -> None:
    rng = np.random.default_rng(42)

    for h, w, c in [(16, 16, 8), (13, 19, 7), (52, 76, 5)]:
        act = rng.integers(INT8_MIN, INT8_MAX + 1, size=(h, w, c), dtype=np.int8)
        packed = pack_flex_act(act)
        unpacked = unpack_flex_act(packed, h, w, c)
        assert np.array_equal(act, unpacked), f"Flex act round-trip mismatch for {(h, w, c)}"

    w3 = rng.integers(-64, 64, size=(FLEX_KERNEL_3X3_DIM, FLEX_KERNEL_3X3_DIM, 5, PE_DIM), dtype=np.int8)
    w3_words, p3 = pack_flex_weights_3x3(w3)
    assert p3 == 6 and w3_words.size == 6 * FLEX_PASS_WORDS_3X3
    w1 = rng.integers(-64, 64, size=(11, PE_DIM), dtype=np.int8)
    w1_words, p1 = pack_flex_weights_1x1(w1)
    assert p1 == 3 and w1_words.size == 3 * FLEX_PASS_WORDS_1X1

    bias = np.array([10, -20, 30, -40, 50, -60, 70, -80], dtype=np.int32)
    m0 = np.full(PE_DIM, 2048, dtype=np.int16)
    sh = np.full(PE_DIM, 14, dtype=np.int64)
    zp = np.zeros(PE_DIM, dtype=np.int8)
    lut = make_leaky_relu_lut(0.25)
    act16 = rng.integers(-32, 32, size=(16, 16, 5), dtype=np.int8)
    out_lin = ref_flex_conv(act16, w3, bias, m0, sh, zp)
    out_pool = ref_flex_conv(act16, w3, bias, m0, sh, zp, lut=lut, pool_s2=True)
    assert out_lin.shape == (16, 16, PE_DIM) and out_pool.shape == (PE_DIM, PE_DIM, PE_DIM)

    for m_dim, cols, cm1 in [(16, 32, False), (19, 44, False), (1, 32, True)]:
        mat = rng.integers(INT8_MIN, INT8_MAX + 1, size=(m_dim, cols), dtype=np.int8)
        packed = pack_xfmr_mat(mat, compact_m1=cm1)
        unpacked = unpack_xfmr_mat(packed, m_dim, cols, compact_m1=cm1)
        assert np.array_equal(mat, unpacked), f"Xfmr mat round-trip mismatch for {(m_dim, cols, cm1)}"

    a_mk = rng.integers(-16, 16, size=(16, 32), dtype=np.int8)
    b_kn = rng.integers(-16, 16, size=(32, 16), dtype=np.int8)
    bw, w_tn_s, w_kc_s = pack_xfmr_weights(b_kn, m_dim=16)
    assert bw.size == 4 * 2 * XFMR_WEIGHT_BLK_WORDS and w_tn_s > 0 and w_kc_s > 0
    m0_16 = np.full(16, 1600, dtype=np.int16)
    sh_16 = np.full(16, 13, dtype=np.int64)
    zp_16 = np.zeros(16, dtype=np.int8)
    b_16 = rng.integers(-200, 200, size=16, dtype=np.int32)
    y_gemm = ref_xfmr_gemm(a_mk, b_kn, b_16, m0_16, sh_16, zp_16, lut=make_gelu_lut())
    assert y_gemm.shape == (16, 16)

    edge = hw_requantize_per_channel(
        np.array([1, -1, 3, -3], dtype=np.int32),
        np.array([1, 1, 1, 1], dtype=np.int16),
        np.array([1, 1, 1, 1], dtype=np.int64),
        np.array([0, 0, 0, 0], dtype=np.int8),
    )
    assert list(edge) == [1, -1, 2, -2], f"Unexpected rounding: {list(edge)}"
    print("[PASS] units/firmware/efpga_npu_demo/tools/npu_pack.py self-test passed (all packing & arithmetic checks exact).")


def main() -> None:
    parser = argparse.ArgumentParser(description="OWAS eFPGA NPU Tensor Packer & Golden Reference.")
    parser.add_argument("--self-test", action="store_true", help="Run built-in unit self-test and exit.")
    args = parser.parse_args()
    if args.self_test:
        run_self_test()
    else:
        parser.print_help()


if __name__ == "__main__":
    main()
