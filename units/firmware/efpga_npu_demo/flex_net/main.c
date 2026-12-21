/* ===============================================================================================
 * units/firmware/efpga_npu_demo/flex_net/main.c
 * Bare-Metal Multi-Tile 3-Layer Keras/TFLite INT8 CNN Demo on Flex Soft-Logic (flex.bin)
 *
 * Runs a multi-tile 3-layer INT8 CNN exported from tf.keras + TFLiteConverter in SRAM1:
 *   Layer 1: 20x20x4 -> 10x10x16 (3x3 Conv2D + SiLU LUT + 2x2 MaxPool; 2x2 tiles x 2 ch groups)
 *   Layer 2: 10x10x16 -> 10x10x8 (1x1 Conv2D + Tanh LUT)
 *   Layer 3: 10x10x8  ->  5x5x8  (3x3 Conv2D + 2x2 MaxPool)
 * =============================================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <owas_efpga_npu.h>
#include <npu_flex_driver.h>
#include "net_data.h"

#define DEMO_UART_FAST_BAUD   2500000
#define DEMO_UART_STD_BAUD    19200
#define DEMO_MAX_LOG_ERRORS   4U
#define DEMO_LANES_PER_WORD   4U
#define DEMO_BITS_PER_BYTE    8U
#define DEMO_BYTE_MASK        0xFFU
#if SIM_FAST_UART
#define DEMO_BAUD_RATE        DEMO_UART_FAST_BAUD
#else
#define DEMO_BAUD_RATE        DEMO_UART_STD_BAUD
#endif

#ifndef BITSTREAM_ADDR
#define BITSTREAM_ADDR        0U
#endif
#ifndef BITSTREAM_BYTES
#define BITSTREAM_BYTES       0U
#endif

/* 64B-aligned ping-pong activation buffers in SRAM1 (same 4 MB window as weights/bias/quant/LUT) */
static uint32_t act_buf_a[FLEX_NET_BUF_WORDS] __attribute__((aligned(NPU_FLEX_ACT_ALIGN_BYTES)));
static uint32_t act_buf_b[FLEX_NET_BUF_WORDS] __attribute__((aligned(NPU_FLEX_OUT_ALIGN_BYTES)));

int main(void) {
    hal_cpu_init(DEMO_BAUD_RATE);
    neorv32_uart0_printf("\r\n=== DI-OWAS Flex CNN 3-Layer Net Demo ===\r\n");

    const uint8_t *bs_ptr = (BITSTREAM_ADDR != 0U) ? (const uint8_t *)(uintptr_t)BITSTREAM_ADDR : NULL;
    size_t bs_len = (BITSTREAM_ADDR != 0U)
                        ? ((BITSTREAM_BYTES != 0U) ? (size_t)BITSTREAM_BYTES : (size_t)OWAS_EFPGA_BITSTREAM_BYTES)
                        : 0U;

    /* Boot eFPGA and lock PMP Region 0 strictly to SRAM1 (0x8000_0000 .. 0x8000_4000) */
    int rc = owas_efpga_boot(bs_ptr, bs_len,
                             (uint32_t)OWAS_SRAM1_BASE,
                             (uint32_t)(OWAS_SRAM1_BASE + OWAS_SRAM1_SIZE));
    if (rc != OWAS_EFPGA_OK) {
        neorv32_uart0_printf("[FLEX] Boot failed (rc=%d)\r\nFLEX NET FAIL\r\n", rc);
        return 1;
    }

    /* Preload Layer 1 input tensor into buf_a and clear ping-pong buffers */
    for (uint32_t i = 0U; i < FLEX_NET_BUF_WORDS; i++) {
        act_buf_a[i] = (i < FLEX_NET_IN_WORDS) ? flex_net_input[i] : 0U;
        act_buf_b[i] = 0U;
    }

    const npu_flex_net_layer_t cnn_net[FLEX_NET_NUM_LAYERS] = {
        {
            .weight_base = (uint32_t)(uintptr_t)flex_l1_weights,
            .bias_base   = (uint32_t)(uintptr_t)flex_l1_bias,
            .quant_base  = (uint32_t)(uintptr_t)flex_l1_quant,
            .lut_base    = (uint32_t)(uintptr_t)flex_l1_lut,
            .img_h       = FLEX_NET_L1_H,
            .img_w       = FLEX_NET_L1_W,
            .cin         = FLEX_NET_L1_CIN,
            .cout_groups = FLEX_NET_L1_COUT_GRPS,
            .mode_flags  = NPU_FLEX_CFG_LUT_EN | NPU_FLEX_CFG_POOL_S2,
        },
        {
            .weight_base = (uint32_t)(uintptr_t)flex_l2_weights,
            .bias_base   = (uint32_t)(uintptr_t)flex_l2_bias,
            .quant_base  = (uint32_t)(uintptr_t)flex_l2_quant,
            .lut_base    = (uint32_t)(uintptr_t)flex_l2_lut,
            .img_h       = FLEX_NET_L2_H,
            .img_w       = FLEX_NET_L2_W,
            .cin         = FLEX_NET_L2_CIN,
            .cout_groups = FLEX_NET_L2_COUT_GRPS,
            .mode_flags  = NPU_FLEX_CFG_MODE_1X1 | NPU_FLEX_CFG_LUT_EN,
        },
        {
            .weight_base = (uint32_t)(uintptr_t)flex_l3_weights,
            .bias_base   = (uint32_t)(uintptr_t)flex_l3_bias,
            .quant_base  = (uint32_t)(uintptr_t)flex_l3_quant,
            .lut_base    = 0U,
            .img_h       = FLEX_NET_L3_H,
            .img_w       = FLEX_NET_L3_W,
            .cin         = FLEX_NET_L3_CIN,
            .cout_groups = FLEX_NET_L3_COUT_GRPS,
            .mode_flags  = NPU_FLEX_CFG_POOL_S2,
        },
    };

    uint32_t final_buf_addr = 0U;
    uint32_t layer_cycles[FLEX_NET_NUM_LAYERS] = {0U, 0U, 0U};

    rc = npu_flex_run_net(OWAS_EFPGA_SLOT_BASE, cnn_net, FLEX_NET_NUM_LAYERS,
                          (uint32_t)(uintptr_t)act_buf_a,
                          (uint32_t)(uintptr_t)act_buf_b,
                          owas_efpga_wait_done_irq, NULL,
                          &final_buf_addr, layer_cycles);
    if (rc != NPU_FLEX_OK) {
        neorv32_uart0_printf("[FLEX] Net failed (rc=%d)\r\nFLEX NET FAIL\r\n", rc);
        return 1;
    }

    /* Verify every active output word across all channels, vertical strips, and active columns */
    const uint32_t *out_ptr = (const uint32_t *)(uintptr_t)final_buf_addr;
    uint32_t errors = 0U;
    uint32_t checked_words = 0U;
    uint32_t checked_elems = 0U;
    uint32_t tfl_exact = 0U;
    uint32_t tfl_max_diff = 0U;
    for (uint32_t c = 0U; c < FLEX_NET_OUT_C; c++) {
        for (uint32_t s = 0U; s < FLEX_NET_OUT_STRIPS; s++) {
            uint32_t active_lanes = FLEX_NET_OUT_H - (s * DEMO_LANES_PER_WORD);
            if (active_lanes > DEMO_LANES_PER_WORD) {
                active_lanes = DEMO_LANES_PER_WORD;
            }
            for (uint32_t x = 0U; x < FLEX_NET_OUT_W; x++) {
                uint32_t idx = ((c * FLEX_NET_OUT_STRIPS + s) * FLEX_NET_OUT_W_STRIDE) + x;
                uint32_t got = out_ptr[idx];
                uint32_t exp = flex_net_golden[idx];
                uint32_t tfl = flex_net_tflite_golden[idx];
                checked_words++;
                if (got != exp) {
                    if (errors < DEMO_MAX_LOG_ERRORS) {
                        neorv32_uart0_printf("[FLEX] Mismatch idx=%u: got=0x%x exp=0x%x\r\n", idx, got, exp);
                    }
                    errors++;
                }
                for (uint32_t lane = 0U; lane < active_lanes; lane++) {
                    uint32_t shift = lane * DEMO_BITS_PER_BYTE;
                    int32_t gv = (int32_t)(int8_t)((got >> shift) & DEMO_BYTE_MASK);
                    int32_t tv = (int32_t)(int8_t)((tfl >> shift) & DEMO_BYTE_MASK);
                    uint32_t ad = (uint32_t)((gv >= tv) ? (gv - tv) : (tv - gv));
                    checked_elems++;
                    if (ad == 0U) {
                        tfl_exact++;
                    }
                    if (ad > tfl_max_diff) {
                        tfl_max_diff = ad;
                    }
                }
            }
        }
    }

    neorv32_uart0_printf("[FLEX] Cycles L1=%u L2=%u L3=%u | %u/%u words bit-exact | TFLite: %u/%u exact (max %u LSB)\r\n",
                         layer_cycles[0], layer_cycles[1], layer_cycles[2],
                         checked_words - errors, checked_words,
                         tfl_exact, checked_elems, tfl_max_diff);
    if ((errors != 0U) || (tfl_max_diff > FLEX_NET_TFLITE_MAX_DIFF)) {
        neorv32_uart0_printf("FLEX NET FAIL\r\n");
        return 1;
    }

    neorv32_uart0_printf("FLEX NET PASS\r\n");
    return 0;
}
