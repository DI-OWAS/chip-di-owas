/* ===============================================================================================
 * units/firmware/efpga_npu_demo/yolo_full/main.c
 * Bare-Metal Full 9-Layer Pretrained Pascal VOC Tiny-YOLOv2 Application (NEORV32 + OCTRAM)
 *
 * Drives the Flex CNN NPU (flex.bin) across all 9 unpruned Tiny-YOLOv2 layers (416x416x3 ->
 * 13x13x125, 15.12 MB weights) resident in DI-OWAS 64 MB Octal PSRAM (OCTRAM @ 0x2000_0000):
 *   - PMP Region 0 (RW): 0x2000_0000 .. 0x2020_0000 (1 MB ping + 1 MB pong activation buffers)
 *   - PMP Region 1 (RO): 0x2020_0000 .. 0x2120_0000 (biases, quant configs, LUT, 15.12 MB weights)
 *   - Real-silicon bitstream staging slot: BITSTREAM_ADDR=0x21800000 (outside both PMP regions)
 * =============================================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <owas_efpga_npu.h>
#include <npu_flex_driver.h>

#define DEMO_UART_FAST_BAUD     2500000
#define DEMO_UART_STD_BAUD      19200
#if SIM_FAST_UART
#define DEMO_BAUD_RATE          DEMO_UART_FAST_BAUD
#else
#define DEMO_BAUD_RATE          DEMO_UART_STD_BAUD
#endif

#ifndef BITSTREAM_ADDR
#define BITSTREAM_ADDR          0U
#endif
#ifndef BITSTREAM_BYTES
#define BITSTREAM_BYTES         0U
#endif

/* Tiny-YOLOv2 OCTRAM memory map (all active arenas share Flex 4 MB / 32 MB windows) */
#define YOLO_ACT_BUF_A_BASE     (OWAS_OCTRAM_BASE + 0x00000000UL) /* 1 MB ping (L1 in, even outs) */
#define YOLO_ACT_BUF_B_BASE     (OWAS_OCTRAM_BASE + 0x00100000UL) /* 1 MB pong (odd outs, L9 out) */
#define YOLO_BIAS_BASE          (OWAS_OCTRAM_BASE + 0x00200000UL) /* 3,184 words (12.4 KB) */
#define YOLO_QUANT_BASE         (OWAS_OCTRAM_BASE + 0x00208000UL) /* 3,184 words (12.4 KB) */
#define YOLO_LUT_BASE           (OWAS_OCTRAM_BASE + 0x00210000UL) /* 64 words (256 B LeakyReLU) */
#define YOLO_WEIGHT_BASE        (OWAS_OCTRAM_BASE + 0x00220000UL) /* 3,964,672 words (15.12 MB) */

#define YOLO_PMP0_RW_BASE       YOLO_ACT_BUF_A_BASE
#define YOLO_PMP0_RW_LIMIT      (OWAS_OCTRAM_BASE + 0x00200000UL)
#define YOLO_PMP1_RO_BASE       YOLO_BIAS_BASE
#define YOLO_PMP1_RO_LIMIT      (OWAS_OCTRAM_BASE + 0x01200000UL)

/* Per-layer byte offsets matching TEST/GoldenReference/yolo_tiny/2_generate_yolo_mem.py */
#define YOLO_L1_W_ADDR          (YOLO_WEIGHT_BASE + 0x00000000UL)
#define YOLO_L2_W_ADDR          (YOLO_WEIGHT_BASE + 0x00000200UL)
#define YOLO_L3_W_ADDR          (YOLO_WEIGHT_BASE + 0x00001400UL)
#define YOLO_L4_W_ADDR          (YOLO_WEIGHT_BASE + 0x00005C00UL)
#define YOLO_L5_W_ADDR          (YOLO_WEIGHT_BASE + 0x00017C00UL)
#define YOLO_L6_W_ADDR          (YOLO_WEIGHT_BASE + 0x0005FC00UL)
#define YOLO_L7_W_ADDR          (YOLO_WEIGHT_BASE + 0x0017FC00UL)
#define YOLO_L8_W_ADDR          (YOLO_WEIGHT_BASE + 0x005FFC00UL)
#define YOLO_L9_W_ADDR          (YOLO_WEIGHT_BASE + 0x00EFFC00UL)

#define YOLO_L1_B_ADDR          (YOLO_BIAS_BASE   + 0x00000000UL)
#define YOLO_L2_B_ADDR          (YOLO_BIAS_BASE   + 0x00000040UL)
#define YOLO_L3_B_ADDR          (YOLO_BIAS_BASE   + 0x000000C0UL)
#define YOLO_L4_B_ADDR          (YOLO_BIAS_BASE   + 0x000001C0UL)
#define YOLO_L5_B_ADDR          (YOLO_BIAS_BASE   + 0x000003C0UL)
#define YOLO_L6_B_ADDR          (YOLO_BIAS_BASE   + 0x000007C0UL)
#define YOLO_L7_B_ADDR          (YOLO_BIAS_BASE   + 0x00000FC0UL)
#define YOLO_L8_B_ADDR          (YOLO_BIAS_BASE   + 0x00001FC0UL)
#define YOLO_L9_B_ADDR          (YOLO_BIAS_BASE   + 0x00002FC0UL)

#define YOLO_L1_Q_ADDR          (YOLO_QUANT_BASE  + 0x00000000UL)
#define YOLO_L2_Q_ADDR          (YOLO_QUANT_BASE  + 0x00000040UL)
#define YOLO_L3_Q_ADDR          (YOLO_QUANT_BASE  + 0x000000C0UL)
#define YOLO_L4_Q_ADDR          (YOLO_QUANT_BASE  + 0x000001C0UL)
#define YOLO_L5_Q_ADDR          (YOLO_QUANT_BASE  + 0x000003C0UL)
#define YOLO_L6_Q_ADDR          (YOLO_QUANT_BASE  + 0x000007C0UL)
#define YOLO_L7_Q_ADDR          (YOLO_QUANT_BASE  + 0x00000FC0UL)
#define YOLO_L8_Q_ADDR          (YOLO_QUANT_BASE  + 0x00001FC0UL)
#define YOLO_L9_Q_ADDR          (YOLO_QUANT_BASE  + 0x00002FC0UL)

#define YOLO_NUM_LAYERS         9U
#define YOLO_L9_OUT_WORDS       8192U
#define FNV1A_OFFSET_BASIS      2166136261U
#define FNV1A_PRIME             16777619U

static uint32_t fnv1a_words(const uint32_t *words, uint32_t count) {
    uint32_t h = FNV1A_OFFSET_BASIS;
    for (uint32_t i = 0U; i < count; i++) {
        uint32_t w = words[i];
        h ^= (w & 0xFFU);         h *= FNV1A_PRIME;
        h ^= ((w >> 8U)  & 0xFFU); h *= FNV1A_PRIME;
        h ^= ((w >> 16U) & 0xFFU); h *= FNV1A_PRIME;
        h ^= ((w >> 24U) & 0xFFU); h *= FNV1A_PRIME;
    }
    return h;
}

int main(void) {
    hal_cpu_init(DEMO_BAUD_RATE);
    neorv32_uart0_printf("\r\n=== DI-OWAS Full 9-Layer Tiny-YOLOv2 (NEORV32 Software + OCTRAM) ===\r\n");

#if !SIM_FAST_OCTRAM
    /* Wait for OctalMemoryController_quad power-up reset (>20 ms at 50 MHz) before touching OCTRAM */
    hal_cpu_delay_cycles(OWAS_OCTRAM_INIT_CYCLES);
#endif

    const uint8_t *bs_ptr = (BITSTREAM_ADDR != 0U) ? (const uint8_t *)(uintptr_t)BITSTREAM_ADDR : NULL;
    size_t bs_len = (BITSTREAM_ADDR != 0U)
                        ? ((BITSTREAM_BYTES != 0U) ? (size_t)BITSTREAM_BYTES : (size_t)OWAS_EFPGA_BITSTREAM_BYTES)
                        : 0U;

    int rc = owas_efpga_boot_ex(bs_ptr, bs_len,
                                (uint32_t)YOLO_PMP0_RW_BASE, (uint32_t)YOLO_PMP0_RW_LIMIT,
                                (uint32_t)YOLO_PMP1_RO_BASE, (uint32_t)YOLO_PMP1_RO_LIMIT);
    if (rc != OWAS_EFPGA_OK) {
        neorv32_uart0_printf("[YOLO] Boot failed (rc=%d)\r\nYOLO FULL FAIL\r\n", rc);
        return 1;
    }

    static const npu_flex_net_layer_t yolo_net[YOLO_NUM_LAYERS] = {
        { YOLO_L1_W_ADDR, YOLO_L1_B_ADDR, YOLO_L1_Q_ADDR, YOLO_LUT_BASE, 416U, 416U,    3U,   2U, NPU_FLEX_CFG_LUT_EN | NPU_FLEX_CFG_POOL_S2 },
        { YOLO_L2_W_ADDR, YOLO_L2_B_ADDR, YOLO_L2_Q_ADDR, YOLO_LUT_BASE, 208U, 208U,   16U,   4U, NPU_FLEX_CFG_LUT_EN | NPU_FLEX_CFG_POOL_S2 },
        { YOLO_L3_W_ADDR, YOLO_L3_B_ADDR, YOLO_L3_Q_ADDR, YOLO_LUT_BASE, 104U, 104U,   32U,   8U, NPU_FLEX_CFG_LUT_EN | NPU_FLEX_CFG_POOL_S2 },
        { YOLO_L4_W_ADDR, YOLO_L4_B_ADDR, YOLO_L4_Q_ADDR, YOLO_LUT_BASE,  52U,  52U,   64U,  16U, NPU_FLEX_CFG_LUT_EN | NPU_FLEX_CFG_POOL_S2 },
        { YOLO_L5_W_ADDR, YOLO_L5_B_ADDR, YOLO_L5_Q_ADDR, YOLO_LUT_BASE,  26U,  26U,  128U,  32U, NPU_FLEX_CFG_LUT_EN | NPU_FLEX_CFG_POOL_S2 },
        { YOLO_L6_W_ADDR, YOLO_L6_B_ADDR, YOLO_L6_Q_ADDR, YOLO_LUT_BASE,  13U,  13U,  256U,  64U, NPU_FLEX_CFG_LUT_EN | NPU_FLEX_CFG_POOL_S1 },
        { YOLO_L7_W_ADDR, YOLO_L7_B_ADDR, YOLO_L7_Q_ADDR, YOLO_LUT_BASE,  13U,  13U,  512U, 128U, NPU_FLEX_CFG_LUT_EN },
        { YOLO_L8_W_ADDR, YOLO_L8_B_ADDR, YOLO_L8_Q_ADDR, YOLO_LUT_BASE,  13U,  13U, 1024U, 128U, NPU_FLEX_CFG_LUT_EN },
        { YOLO_L9_W_ADDR, YOLO_L9_B_ADDR, YOLO_L9_Q_ADDR, 0U,             13U,  13U, 1024U,  16U, NPU_FLEX_CFG_MODE_1X1 },
    };

    /* Quick OCTRAM sanity check before launching inference */
    uint32_t lut_w0 = *(const volatile uint32_t *)(uintptr_t)YOLO_LUT_BASE;
    neorv32_uart0_printf("[YOLO] OCTRAM ready (lut[0]=0x%x), launching 9 layers...\r\n", lut_w0);

    uint32_t cur_in  = (uint32_t)YOLO_ACT_BUF_A_BASE;
    uint32_t cur_out = (uint32_t)YOLO_ACT_BUF_B_BASE;

    for (uint32_t i = 0U; i < YOLO_NUM_LAYERS; i++) {
        npu_flex_layer_t layer = {
            .act_base    = cur_in,
            .out_base    = cur_out,
            .weight_base = yolo_net[i].weight_base,
            .bias_base   = yolo_net[i].bias_base,
            .quant_base  = yolo_net[i].quant_base,
            .lut_base    = yolo_net[i].lut_base,
            .img_h       = yolo_net[i].img_h,
            .img_w       = yolo_net[i].img_w,
            .cin         = yolo_net[i].cin,
            .cout_groups = yolo_net[i].cout_groups,
            .mode_flags  = yolo_net[i].mode_flags,
        };

        uint64_t c0 = neorv32_cpu_get_cycle();
        rc = npu_flex_run_layer(OWAS_EFPGA_SLOT_BASE, &layer, owas_efpga_wait_done_irq, NULL);
        uint64_t dt = neorv32_cpu_get_cycle() - c0;

        if (rc != NPU_FLEX_OK) {
            neorv32_uart0_printf("[YOLO] Layer %u failed (rc=%d)\r\nYOLO FULL FAIL\r\n", i + 1U, rc);
            return 1;
        }
        neorv32_uart0_printf("[YOLO] Layer %u/%u complete (%u cycles)\r\n",
                             i + 1U, YOLO_NUM_LAYERS, (uint32_t)dt);

        uint32_t tmp = cur_in;
        cur_in = cur_out;
        cur_out = tmp;
    }

    uint32_t csum = fnv1a_words((const uint32_t *)(uintptr_t)cur_in, YOLO_L9_OUT_WORDS);
    neorv32_uart0_printf("[YOLO] L9 output @ 0x%x (%u words) fnv1a=0x%x\r\nYOLO FULL PASS\r\n",
                         cur_in, YOLO_L9_OUT_WORDS, csum);
    return 0;
}
