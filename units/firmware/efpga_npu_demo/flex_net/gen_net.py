#!/usr/bin/env python3
"""
Generate packed INT8 weights, biases, requant parameters, activation LUTs, input tensor,
and golden outputs directly from a standard tf.keras + TFLite INT8 multi-tile 3-layer CNN:
  Layer 1: 20x20x4 -> 10x10x16 (3x3 Conv2D + SiLU LUT + 2x2 Stride-2 MaxPool; 2x2 tiles x 2 groups = 8 tiles)
  Layer 2: 10x10x16 -> 10x10x8 (1x1 Conv2D + Tanh LUT; symmetric output zp=0 for L3 3x3)
  Layer 3: 10x10x8  ->  5x5x8  (3x3 Conv2D + 2x2 Stride-2 MaxPool, linear head)

Note on Flex 3x3 border padding:
  flex.bin hardware pads 3x3 SAME borders with literal 0 (8'd0). Keep tensors feeding
  3x3 Conv2D layers symmetrically quantized (zp == 0), while 1x1 Conv2D layers accept
  arbitrary asymmetric zero points folded into INT32 biases.
"""

import math
import sys
from pathlib import Path
import numpy as np

try:
    import tensorflow as tf
except ImportError as exc:
    raise SystemExit(
        "TensorFlow is required to regenerate net_data.h from Keras/TFLite "
        "(pre-generated net_data.h is already checked in for firmware builds)."
    ) from exc

NET_DIR = Path(__file__).resolve().parent
TOOLS_DIR = NET_DIR.parent / "tools"
sys.path.insert(0, str(TOOLS_DIR))

import npu_pack as npu

IN_H, IN_W, IN_C = 20, 20, 4
L1_COUT = 16
L2_COUT = 8
L3_COUT = 8


def _qparam(tensor_dict, idx: int):
    qp = tensor_dict[idx]["quantization_parameters"]
    return float(np.ravel(qp["scales"])[0]), int(np.ravel(qp["zero_points"])[0])


def _weight_scales(tensor_dict, idx: int, out_ch: int) -> np.ndarray:
    scales = np.ravel(tensor_dict[idx]["quantization_parameters"]["scales"]).astype(np.float64)
    return np.repeat(scales, out_ch) if scales.size == 1 else scales


def main() -> None:
    np.random.seed(42)
    tf.random.set_seed(42)

    bias_init = tf.keras.initializers.RandomUniform(minval=-0.15, maxval=0.15, seed=7)

    # Standard Keras CNN model (no custom quantization ops)
    inp = tf.keras.Input(shape=(IN_H, IN_W, IN_C), batch_size=1, name="img")
    c1 = tf.keras.layers.Conv2D(L1_COUT, (3, 3), padding="same", use_bias=True, bias_initializer=bias_init, name="conv1")(inp)
    a1 = tf.keras.layers.Activation(tf.nn.silu, name="silu1")(c1)
    p1 = tf.keras.layers.MaxPooling2D((2, 2), strides=(2, 2), name="pool1")(a1)
    c2 = tf.keras.layers.Conv2D(L2_COUT, (1, 1), padding="same", use_bias=True, bias_initializer=bias_init, name="conv2")(p1)
    a2 = tf.keras.layers.Activation("tanh", name="tanh2")(c2)
    c3 = tf.keras.layers.Conv2D(L3_COUT, (3, 3), padding="same", use_bias=True, bias_initializer=bias_init, name="conv3")(a2)
    p3 = tf.keras.layers.MaxPooling2D((2, 2), strides=(2, 2), name="pool3")(c3)
    model = tf.keras.Model(inputs=inp, outputs=[p1, a2, p3])

    def representative_dataset():
        rng = np.random.default_rng(42)
        for _ in range(60):
            sample = rng.uniform(-1.0, 1.0, size=(1, IN_H, IN_W, IN_C)).astype(np.float32)
            yield [sample]
            yield [-sample]

    converter = tf.lite.TFLiteConverter.from_keras_model(model)
    converter.optimizations = [tf.lite.Optimize.DEFAULT]
    converter.representative_dataset = representative_dataset
    converter.target_spec.supported_ops = [tf.lite.OpsSet.TFLITE_BUILTINS_INT8]
    converter.inference_input_type = tf.int8
    converter.inference_output_type = tf.int8
    tflite_model = converter.convert()

    interpreter = tf.lite.Interpreter(
        model_content=tflite_model,
        experimental_op_resolver_type=tf.lite.experimental.OpResolverType.BUILTIN_REF,
    )
    interpreter.allocate_tensors()

    in_det = interpreter.get_input_details()[0]
    tdict = {t["index"]: t for t in interpreter.get_tensor_details()}
    ops = interpreter._get_ops_details()

    x0 = np.random.randint(-32, 33, size=(1, IN_H, IN_W, IN_C), dtype=np.int8)
    interpreter.set_tensor(in_det["index"], x0)
    interpreter.invoke()

    conv_ops = [op for op in ops if op["op_name"] == "CONV_2D"]
    pool_ops = [op for op in ops if op["op_name"] == "MAX_POOL_2D"]
    tanh_op = [op for op in ops if op["op_name"] == "TANH"][0]
    assert len(conv_ops) == 3 and len(pool_ops) == 2

    # Layer 1: 20x20x4 -> 10x10x16 (3x3 Conv + SiLU LUT + 2x2 MaxPool; 2x2 tiles x 2 groups)
    s0, zp0 = _qparam(tdict, conv_ops[0]["inputs"][0])
    sc1, zpc1 = _qparam(tdict, conv_ops[0]["outputs"][0])
    sl1, zpl1 = _qparam(tdict, pool_ops[0]["inputs"][0])
    assert zp0 == 0, f"L1 3x3 input zero-point must be 0 for flex.bin border padding (got {zp0})"

    w1 = interpreter.get_tensor(conv_ops[0]["inputs"][1]).transpose(1, 2, 3, 0).copy()
    b1 = interpreter.get_tensor(conv_ops[0]["inputs"][2])
    b1_f = (b1.astype(np.int64) - zp0 * np.sum(w1.astype(np.int64), axis=(0, 1, 2))).astype(np.int32)
    m0_1, sh_1 = npu.compute_q15_from_scales(s0, _weight_scales(tdict, conv_ops[0]["inputs"][1], L1_COUT), sc1)
    zp_1 = np.full(L1_COUT, zpc1, dtype=np.int8)
    lut1_silu = npu.make_activation_lut_from_fn(lambda rx: rx / (1.0 + math.exp(-rx)), sc1, zpc1, sl1, zpl1)

    y1 = npu.ref_flex_conv(x0[0], w1, b1_f, m0_1, sh_1, zp_1, mode_1x1=False, lut=lut1_silu, pool_s2=True)
    assert y1.shape == (10, 10, L1_COUT)

    # Layer 2: 10x10x16 -> 10x10x8 (1x1 Conv + Tanh LUT; asymmetric SiLU zp folded into bias)
    s1, zp1 = _qparam(tdict, conv_ops[1]["inputs"][0])
    sc2, zpc2 = _qparam(tdict, conv_ops[1]["outputs"][0])
    sl2, zpl2 = _qparam(tdict, tanh_op["outputs"][0])

    w2 = interpreter.get_tensor(conv_ops[1]["inputs"][1]).transpose(1, 2, 3, 0)[0, 0].copy()
    b2 = interpreter.get_tensor(conv_ops[1]["inputs"][2])
    b2_f = (b2.astype(np.int64) - zp1 * np.sum(w2.astype(np.int64), axis=0)).astype(np.int32)
    m0_2, sh_2 = npu.compute_q15_from_scales(s1, _weight_scales(tdict, conv_ops[1]["inputs"][1], L2_COUT), sc2)
    zp_2 = np.full(L2_COUT, zpc2, dtype=np.int8)
    lut2_tanh = npu.make_activation_lut_from_fn(math.tanh, sc2, zpc2, sl2, zpl2)

    y2 = npu.ref_flex_conv(y1, w2, b2_f, m0_2, sh_2, zp_2, mode_1x1=True, lut=lut2_tanh, pool_s2=False)
    assert y2.shape == (10, 10, L2_COUT)

    # Layer 3: 10x10x8 -> 5x5x8 (3x3 Conv + 2x2 MaxPool; symmetric tanh output guarantees zp2 == 0)
    s2, zp2 = _qparam(tdict, conv_ops[2]["inputs"][0])
    sc3, zpc3 = _qparam(tdict, conv_ops[2]["outputs"][0])
    assert zp2 == 0, f"L3 3x3 input zero-point must be 0 for flex.bin border padding (got {zp2})"

    w3 = interpreter.get_tensor(conv_ops[2]["inputs"][1]).transpose(1, 2, 3, 0).copy()
    b3 = interpreter.get_tensor(conv_ops[2]["inputs"][2])
    b3_f = (b3.astype(np.int64) - zp2 * np.sum(w3.astype(np.int64), axis=(0, 1, 2))).astype(np.int32)
    m0_3, sh_3 = npu.compute_q15_from_scales(s2, _weight_scales(tdict, conv_ops[2]["inputs"][1], L3_COUT), sc3)
    zp_3 = np.full(L3_COUT, zpc3, dtype=np.int8)

    y3_hw = npu.ref_flex_conv(y2, w3, b3_f, m0_3, sh_3, zp_3, mode_1x1=False, lut=None, pool_s2=True)
    y3_tfl = interpreter.get_tensor(pool_ops[1]["outputs"][0])[0]
    assert y3_hw.shape == (5, 5, L3_COUT) and y3_tfl.shape == (5, 5, L3_COUT)

    diff = np.abs(y3_hw.astype(np.int32) - y3_tfl.astype(np.int32))
    exact_cnt = int(np.sum(diff == 0))
    max_diff = int(np.max(diff))
    assert max_diff <= 1, f"Unexpected Keras/TFLite drift: max_diff={max_diff} LSB"

    # Pack into hardware DMA layouts
    in_words = npu.pack_flex_act(x0[0])
    l1_out_words = npu.pack_flex_act(y1)
    gold_hw_words = npu.pack_flex_act(y3_hw)
    gold_tfl_words = npu.pack_flex_act(y3_tfl)
    w1_words, _ = npu.pack_flex_weights_3x3(w1)
    w2_words, _ = npu.pack_flex_weights_1x1(w2)
    w3_words, _ = npu.pack_flex_weights_3x3(w3)

    out_h, out_w, out_c = y3_hw.shape
    out_strips = (out_h + npu.FLEX_STRIP_ROWS - 1) // npu.FLEX_STRIP_ROWS

    out_path = NET_DIR / "net_data.h"
    npu.emit_c_header(
        out_path,
        guard="FLEX_NET_DATA_H",
        banner=(
            "Auto-generated from standard tf.keras + TFLite INT8 by flex_net/gen_net.py "
            f"(multi-tile 20x20x4->10x10x16->10x10x8->5x5x8; TFLite vs NPU: {exact_cnt}/{y3_hw.size} exact, max_diff={max_diff} LSB)"
        ),
        defines={
            "FLEX_NET_NUM_LAYERS": 3,
            "FLEX_NET_L1_H": IN_H, "FLEX_NET_L1_W": IN_W, "FLEX_NET_L1_CIN": IN_C, "FLEX_NET_L1_COUT_GRPS": L1_COUT // npu.PE_DIM,
            "FLEX_NET_L2_H": 10,   "FLEX_NET_L2_W": 10,   "FLEX_NET_L2_CIN": L1_COUT, "FLEX_NET_L2_COUT_GRPS": L2_COUT // npu.PE_DIM,
            "FLEX_NET_L3_H": 10,   "FLEX_NET_L3_W": 10,   "FLEX_NET_L3_CIN": L2_COUT, "FLEX_NET_L3_COUT_GRPS": L3_COUT // npu.PE_DIM,
            "FLEX_NET_BUF_WORDS": max(int(in_words.size), int(l1_out_words.size)),
            "FLEX_NET_IN_WORDS": int(in_words.size),
            "FLEX_NET_OUT_H": out_h,
            "FLEX_NET_OUT_W": out_w,
            "FLEX_NET_OUT_C": out_c,
            "FLEX_NET_OUT_STRIPS": out_strips,
            "FLEX_NET_OUT_W_STRIDE": npu.flex_w_stride(out_w),
            "FLEX_NET_OUT_WORDS": int(gold_hw_words.size),
            "FLEX_NET_TFLITE_MAX_DIFF": max_diff,
        },
        arrays={
            # CPU-only ROM data (.rodata in SRAM0)
            "flex_net_input":         (in_words, 4, True),
            "flex_net_golden":        (gold_hw_words, 4, True),
            "flex_net_tflite_golden": (gold_tfl_words, 4, True),
            # DMA-visible network parameters (.data in SRAM1, same 4 MB window as ping-pong buffers)
            "flex_l1_weights": (w1_words, 32, False),
            "flex_l1_bias":    (b1_f.view(np.uint32), 32, False),
            "flex_l1_quant":   (npu.pack_quant_groups(m0_1, sh_1, zp_1), 32, False),
            "flex_l1_lut":     (npu.pack_lut(lut1_silu), 256, False),
            "flex_l2_weights": (w2_words, 32, False),
            "flex_l2_bias":    (b2_f.view(np.uint32), 32, False),
            "flex_l2_quant":   (npu.pack_quant_groups(m0_2, sh_2, zp_2), 32, False),
            "flex_l2_lut":     (npu.pack_lut(lut2_tanh), 256, False),
            "flex_l3_weights": (w3_words, 32, False),
            "flex_l3_bias":    (b3_f.view(np.uint32), 32, False),
            "flex_l3_quant":   (npu.pack_quant_groups(m0_3, sh_3, zp_3), 32, False),
        },
    )
    print(
        f"[OK] Wrote {out_path} from Keras/TFLite INT8 "
        f"(20x20x4->10x10x16->10x10x8->5x5x8; zps: in={zp0}, c1={zpc1}, silu1={zpl1}, c2={zpc2}, tanh2={zpl2}, c3={zpc3}; "
        f"TFLite vs NPU: {exact_cnt}/{y3_hw.size} exact, max_diff={max_diff} LSB)"
    )


if __name__ == "__main__":
    main()
