/* ===============================================================================================
 * DI-OWAS Bare-Metal Demo: Flex CNN eFPGA NPU Accelerator (SOFT_LOGIC/flex/flex.bin)
 *
 * Executes a single-tile 16x16x4 -> 16x16x8 3x3 Conv2D + per-channel Bias + Fixed-Point
 * Requantization + LeakyReLU 256-entry LUT on the hardened 8x8 NPU complex, verifies every
 * single output byte (2,048 / 2,048) bit-exact against demo_vectors.h, and reports status
 * and cycle count over UART0.
 *
 * Works identically on:
 *   - Fast RTL harness (`make -C units/top demo_flex`)
 *   - Real gate-level OWAS_Fabric (`SIMULATOR=xsim REAL_FABRIC=1`)
 *   - Real DI-OWAS silicon (build with `BITSTREAM_ADDR=0x20000000` pointing to flex.bin in OCTRAM)
 * =============================================================================================== */

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <core_complex.h>
#include <efpga_subsystem_hal.h>
#include <npu_flex_driver.h>
#include "demo_vectors.h"

#if SIM_FAST_UART
#define DEMO_BAUD_RATE          2500000
#else
#define DEMO_BAUD_RATE          19200
#endif

#ifndef BITSTREAM_ADDR
#define BITSTREAM_ADDR          0U
#endif

#define OWAS_BITSTREAM_BYTES    39316U
#define OWAS_EFPGA_MGR_BASE     0xF0000000UL
#define OWAS_EFPGA_SLOT_BASE    0xF1000000UL
#define OWAS_SRAM1_BASE         0x80000000UL
#define OWAS_SRAM1_LIMIT        0x80004000UL

/* DI-OWAS top-level reset controller (NEORV32_CFS->REG[0], active-HIGH) */
#define OWAS_RST_EFPGA_SLOT     (1U << 11)
#define OWAS_RST_EFPGA_NPU      (1U << 12)

/* DI-OWAS eFPGA interrupts wired into NEORV32 GPIO_PORT_IN */
#define OWAS_IRQ_FAULT_MASK     (1U << 0)
#define OWAS_IRQ_SLOT0_MASK     (1U << 1)

/* Aligned NPU DMA arena inside SRAM1 (0x8000_0000..0x8000_3FFF, PMP-sandboxed) */
static uint32_t sram1_lut[DEMO_LUT_WORDS]       __attribute__((aligned(256)));
static uint32_t sram1_act[DEMO_ACT_WORDS]       __attribute__((aligned(64)));
static uint32_t sram1_out[DEMO_OUT_WORDS]       __attribute__((aligned(64)));
static uint32_t sram1_weight[DEMO_WEIGHT_WORDS] __attribute__((aligned(32)));
static uint32_t sram1_bias[DEMO_BIAS_WORDS]     __attribute__((aligned(32)));
static uint32_t sram1_quant[DEMO_QUANT_WORDS]   __attribute__((aligned(32)));

static void copy_words(uint32_t *dst, const uint32_t *src, size_t count) {
    for (size_t i = 0U; i < count; i++) {
        dst[i] = src[i];
    }
}

static int wait_owas_tile_done(void *ctx) {
    (void)ctx;
    return npu_flex_wait_done_gpio(&NEORV32_GPIO->PORT_IN,
                                   OWAS_IRQ_SLOT0_MASK,
                                   OWAS_IRQ_FAULT_MASK,
                                   2000000U);
}

static int owas_efpga_bringup(const uint8_t *bs, size_t bs_len) {
    uint32_t hw_ver = efpga_subsystem_init(OWAS_EFPGA_MGR_BASE);
    if (hw_ver == 0U) {
        neorv32_uart0_printf("[FLEX] ERROR: eFPGA manager not found!\r\n");
        return -1;
    }
    neorv32_uart0_printf("[FLEX] Manager HW_VERSION=0x%x\r\n", hw_ver);

    if (efpga_subsystem_decouple(OWAS_EFPGA_MGR_BASE, true, 10000U) != 0) {
        neorv32_uart0_printf("[FLEX] ERROR: decouple timeout!\r\n");
        return -2;
    }

    if (bs != NULL && bs_len > 0U) {
        neorv32_uart0_printf("[FLEX] Streaming %u B bitstream...\r\n", (unsigned)bs_len);
        int rc = efpga_subsystem_stream_bitstream_isolated(OWAS_EFPGA_MGR_BASE, bs, bs_len);
        if (rc != 0) {
            neorv32_uart0_printf("[FLEX] ERROR: bitstream stream rc=%d\r\n", rc);
            return rc;
        }
    }

    /* Pulse top-level SLOT and NPU resets (required for fast RTL harnesses and hardened NPU) */
    NEORV32_CFS->REG[0] |= (OWAS_RST_EFPGA_SLOT | OWAS_RST_EFPGA_NPU);
    for (volatile uint32_t d = 0U; d < 16U; d++) {
        __asm__ volatile ("nop");
    }
    NEORV32_CFS->REG[0] &= ~(OWAS_RST_EFPGA_SLOT | OWAS_RST_EFPGA_NPU);
    for (volatile uint32_t d = 0U; d < 16U; d++) {
        __asm__ volatile ("nop");
    }

    /* Pulse DEBUG_OUT[0] (0 -> 1) to reset compiled flex.bin flops */
    efpga_subsystem_pulse_debug_reset(OWAS_EFPGA_MGR_BASE);
    efpga_subsystem_clear_faults(OWAS_EFPGA_MGR_BASE, true, true, true);

    /* Sandbox fabric DMA strictly to SRAM1 (protecting firmware code in SRAM0) */
    if (efpga_subsystem_set_pmp_region(OWAS_EFPGA_MGR_BASE, 0U,
                                       OWAS_SRAM1_BASE, OWAS_SRAM1_LIMIT,
                                       true, true, false, false) != 0) {
        neorv32_uart0_printf("[FLEX] ERROR: PMP setup failed!\r\n");
        return -3;
    }
    efpga_subsystem_set_pmp_en(OWAS_EFPGA_MGR_BASE, true);
    efpga_subsystem_set_usr_irq_en(OWAS_EFPGA_MGR_BASE, true);
    efpga_subsystem_recouple(OWAS_EFPGA_MGR_BASE);

    efpga_subsystem_slot_state_t st;
    efpga_subsystem_get_slot_state(OWAS_EFPGA_MGR_BASE, &st);
    if (st.is_decoupled || st.wdog_fault || st.pmp_read_fault || st.pmp_write_fault) {
        neorv32_uart0_printf("[FLEX] ERROR: slot fault after recouple (STATUS=0x%x)\r\n",
                             EFPGA_MGR(OWAS_EFPGA_MGR_BASE)->SLOT_STATUS);
        return -4;
    }
    return 0;
}

int main(void) {
    hal_cpu_init(DEMO_BAUD_RATE);
    neorv32_uart0_printf("\r\n=== DI-OWAS eFPGA Flex CNN Demo (16x16x4->8 3x3 + LeakyReLU) ===\r\n");

    /* Populate PMP-sandboxed SRAM1 DMA buffers from SRAM0 rodata */
    copy_words(sram1_act,    demo_act_init,    DEMO_ACT_WORDS);
    copy_words(sram1_weight, demo_weight_init, DEMO_WEIGHT_WORDS);
    copy_words(sram1_bias,   demo_bias_init,   DEMO_BIAS_WORDS);
    copy_words(sram1_quant,  demo_quant_init,  DEMO_QUANT_WORDS);
    copy_words(sram1_lut,    demo_lut_init,    DEMO_LUT_WORDS);
    for (size_t i = 0U; i < DEMO_OUT_WORDS; i++) {
        sram1_out[i] = 0xA5A5A5A5U;
    }
    __asm__ volatile ("fence" ::: "memory");

    const uint8_t *bs_ptr = (BITSTREAM_ADDR != 0U) ? (const uint8_t *)(uintptr_t)BITSTREAM_ADDR : NULL;
    size_t bs_len         = (BITSTREAM_ADDR != 0U) ? OWAS_BITSTREAM_BYTES : 0U;
    if (owas_efpga_bringup(bs_ptr, bs_len) != 0) {
        neorv32_uart0_printf("FLEX DEMO FAIL\r\n");
        return 1;
    }

    npu_flex_layer_t layer = {
        .act_base    = (uint32_t)(uintptr_t)sram1_act,
        .out_base    = (uint32_t)(uintptr_t)sram1_out,
        .weight_base = (uint32_t)(uintptr_t)sram1_weight,
        .bias_base   = (uint32_t)(uintptr_t)sram1_bias,
        .quant_base  = (uint32_t)(uintptr_t)sram1_quant,
        .lut_base    = (uint32_t)(uintptr_t)sram1_lut,
        .img_h       = DEMO_IMG_H,
        .img_w       = DEMO_IMG_W,
        .cin         = DEMO_CIN,
        .cout_groups = DEMO_COUT_GROUPS,
        .mode_flags  = NPU_FLEX_CFG_LUT_EN,
    };

    uint32_t t0 = neorv32_cpu_csr_read(CSR_MCYCLE);
    int rc = npu_flex_run_layer(OWAS_EFPGA_SLOT_BASE, &layer, wait_owas_tile_done, NULL);
    uint32_t dt = neorv32_cpu_csr_read(CSR_MCYCLE) - t0;

    if (rc != NPU_FLEX_OK) {
        neorv32_uart0_printf("[FLEX] ERROR: npu_flex_run_layer rc=%d STATUS=0x%x\r\n",
                             rc, EFPGA_MGR(OWAS_EFPGA_MGR_BASE)->SLOT_STATUS);
        neorv32_uart0_printf("FLEX DEMO FAIL\r\n");
        return 2;
    }

    /* Verify all 2,048 output bytes bit-exact */
    uint32_t errs = 0U;
    for (size_t i = 0U; i < DEMO_OUT_WORDS; i++) {
        if (sram1_out[i] != demo_out_gold[i]) {
            if (errs < 4U) {
                neorv32_uart0_printf("[FLEX] MISMATCH w=%u exp=0x%x got=0x%x\r\n",
                                     (unsigned)i, demo_out_gold[i], sram1_out[i]);
            }
            errs++;
        }
    }

    neorv32_uart0_printf("[FLEX] Completed in %u cycles | %u/%u words exact\r\n",
                         dt, (unsigned)(DEMO_OUT_WORDS - errs), (unsigned)DEMO_OUT_WORDS);
    if (errs == 0U) {
        neorv32_uart0_printf("FLEX DEMO PASS\r\n");
        return 0;
    }
    neorv32_uart0_printf("FLEX DEMO FAIL\r\n");
    return 3;
}
