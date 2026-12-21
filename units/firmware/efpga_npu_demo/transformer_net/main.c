/* ===============================================================================================
 * units/firmware/efpga_npu_demo/transformer_net/main.c
 * Bare-Metal Multi-Tile 2-Layer PyTorch W8A8 Transformer FFN Demo (transformer.bin)
 *
 * Runs a multi-tile 2-layer INT8 FFN exported from PyTorch nn.Module + custom W8A8 PTQ/Q15 math:
 *   Layer 1 (fc1): X[36, 16] @ W1[16, 72] + b1 -> Requant + GELU LUT -> H[36, 72] (2x2 tiles)
 *   Layer 2 (fc2): H[36, 72] @ W2[72,  8] + b2 -> Requant (Linear)   -> Y[36,  8] (2x1 tiles)
 * =============================================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <owas_efpga_npu.h>
#include <npu_xfmr_driver.h>
#include "net_data.h"

#define DEMO_UART_FAST_BAUD   2500000
#define DEMO_UART_STD_BAUD    19200
#define DEMO_MAX_LOG_ERRORS   4U
#define DEMO_BUF_ALIGN_BYTES  16U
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

/* Ping-pong matrix buffers in SRAM1 (same 32 MB window as weights/bias/quant/LUT) */
static uint32_t mat_buf_a[XFMR_NET_BUF_WORDS] __attribute__((aligned(DEMO_BUF_ALIGN_BYTES)));
static uint32_t mat_buf_b[XFMR_NET_BUF_WORDS] __attribute__((aligned(DEMO_BUF_ALIGN_BYTES)));

int main(void) {
    hal_cpu_init(DEMO_BAUD_RATE);
    neorv32_uart0_printf("\r\n=== DI-OWAS Transformer 2-Layer FFN Demo ===\r\n");

    const uint8_t *bs_ptr = (BITSTREAM_ADDR != 0U) ? (const uint8_t *)(uintptr_t)BITSTREAM_ADDR : NULL;
    size_t bs_len = (BITSTREAM_ADDR != 0U)
                        ? ((BITSTREAM_BYTES != 0U) ? (size_t)BITSTREAM_BYTES : (size_t)OWAS_EFPGA_BITSTREAM_BYTES)
                        : 0U;

    /* Boot eFPGA and lock PMP Region 0 strictly to SRAM1 (0x8000_0000 .. 0x8000_4000) */
    int rc = owas_efpga_boot(bs_ptr, bs_len,
                             (uint32_t)OWAS_SRAM1_BASE,
                             (uint32_t)(OWAS_SRAM1_BASE + OWAS_SRAM1_SIZE));
    if (rc != OWAS_EFPGA_OK) {
        neorv32_uart0_printf("[XFMR] Boot failed (rc=%d)\r\nXFMR NET FAIL\r\n", rc);
        return 1;
    }

    /* Preload Layer 1 input matrix X[36, 16] into mat_buf_a */
    for (uint32_t i = 0U; i < XFMR_NET_BUF_WORDS; i++) {
        mat_buf_a[i] = (i < XFMR_NET_IN_WORDS) ? xfmr_net_input[i] : 0U;
        mat_buf_b[i] = 0U;
    }

    const npu_xfmr_net_layer_t ffn_net[XFMR_NET_NUM_LAYERS] = {
        {
            .weight_base = (uint32_t)(uintptr_t)xfmr_l1_weights,
            .bias_base   = (uint32_t)(uintptr_t)xfmr_l1_bias,
            .quant_base  = (uint32_t)(uintptr_t)xfmr_l1_quant,
            .lut_base    = (uint32_t)(uintptr_t)xfmr_gelu_lut,
            .m_dim       = XFMR_NET_M,
            .k_dim       = XFMR_NET_L1_K,
            .n_dim       = XFMR_NET_L1_N,
            .lut_en      = true,
            .causal_mask = false,
            .compact_m1  = false,
        },
        {
            .weight_base = (uint32_t)(uintptr_t)xfmr_l2_weights,
            .bias_base   = (uint32_t)(uintptr_t)xfmr_l2_bias,
            .quant_base  = (uint32_t)(uintptr_t)xfmr_l2_quant,
            .lut_base    = 0U,
            .m_dim       = XFMR_NET_M,
            .k_dim       = XFMR_NET_L2_K,
            .n_dim       = XFMR_NET_L2_N,
            .lut_en      = false,
            .causal_mask = false,
            .compact_m1  = false,
        },
    };

    uint32_t final_buf_addr = 0U;
    uint32_t layer_cycles[XFMR_NET_NUM_LAYERS] = {0U, 0U};

    rc = npu_xfmr_run_net(OWAS_EFPGA_SLOT_BASE, ffn_net, XFMR_NET_NUM_LAYERS,
                          (uint32_t)(uintptr_t)mat_buf_a,
                          (uint32_t)(uintptr_t)mat_buf_b,
                          owas_efpga_wait_done_irq, NULL,
                          &final_buf_addr, layer_cycles);
    if (rc != NPU_XFMR_OK) {
        neorv32_uart0_printf("[XFMR] Net failed (rc=%d)\r\nXFMR NET FAIL\r\n", rc);
        return 1;
    }

    /* Verify every active output word (2 strips x 36 rows = 72 words = 288 B) */
    const uint32_t *out_ptr = (const uint32_t *)(uintptr_t)final_buf_addr;
    uint32_t errors = 0U;
    uint32_t checked = 0U;
    for (uint32_t s = 0U; s < XFMR_NET_OUT_STRIPS; s++) {
        for (uint32_t r = 0U; r < XFMR_NET_M; r++) {
            uint32_t idx = (s * XFMR_NET_M_STRIDE) + r;
            uint32_t got = out_ptr[idx];
            uint32_t exp = xfmr_net_golden[idx];
            checked++;
            if (got != exp) {
                if (errors < DEMO_MAX_LOG_ERRORS) {
                    neorv32_uart0_printf("[XFMR] Mismatch idx=%u: got=0x%x exp=0x%x\r\n", idx, got, exp);
                }
                errors++;
            }
        }
    }

    neorv32_uart0_printf("[XFMR] Cycles L1(GELU)=%u L2(Lin)=%u | %u/%u words bit-exact vs PyTorch W8A8/Q15\r\n",
                         layer_cycles[0], layer_cycles[1],
                         checked - errors, checked);
    if (errors != 0U) {
        neorv32_uart0_printf("XFMR NET FAIL\r\n");
        return 1;
    }

    neorv32_uart0_printf("XFMR NET PASS\r\n");
    return 0;
}
