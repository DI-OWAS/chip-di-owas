/* ===============================================================================================
 * units/firmware/efpga_npu_demo/api/owas_efpga_npu.h
 * DI-OWAS Platform MMIO Map, Bitstream Geometry, Boot Sequence & IRQ Helpers
 *
 * Thin platform layer built directly on top of DI-OWAS's existing:
 *   - units/firmware/hal/inc/core_complex.h
 *   - vendor/efpga_subsystem/HAL/efpga_subsystem_hal.h
 * =============================================================================================== */

#ifndef OWAS_EFPGA_NPU_H
#define OWAS_EFPGA_NPU_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <core_complex.h>
#include <efpga_subsystem_hal.h>

#ifdef __cplusplus
extern "C" {
#endif

/* -----------------------------------------------------------------------------------------------
 * DI-OWAS SoC Memory Map (matches units/top/src/rtl/diowas_top.v)
 * ----------------------------------------------------------------------------------------------- */
#define OWAS_SRAM0_BASE                  0x00000000UL  /* 16 KB on-chip SRAM (.text / .rodata) */
#define OWAS_SRAM0_SIZE                  0x00004000UL
#define OWAS_SRAM1_BASE                  0x80000000UL  /* 16 KB on-chip SRAM (.data / .bss / stack) */
#define OWAS_SRAM1_SIZE                  0x00004000UL
#define OWAS_SPIRAM_BASE                 0x10000000UL  /* 2 MB 1-bit SPI PSRAM (slow; avoid for DMA) */
#define OWAS_OCTRAM_BASE                 0x20000000UL  /* 64 MB Octal PSRAM (primary bitstream/model home) */

#define OWAS_EFPGA_MGR_BASE              0xF0000000UL  /* efpga_manager AXI-Lite port */
#define OWAS_EFPGA_SLOT_BASE             0xF1000000UL  /* Slot 0 soft-logic AXI-Lite CSR port */
#define OWAS_EFPGA_EXPECTED_HW_VER       0xFAB00001U

/* -----------------------------------------------------------------------------------------------
 * Top-Level Reset Controller (NEORV32_CFS->REG[0] @ 0xFFEB_0000, active-HIGH reset bits)
 * Note: On DI-OWAS, EFPGA_MGR->SLOT_RESET (0xF000_1000) is RO 0; resets use CFS->REG[0].
 * V2 contiguous eFPGA reset layout: bit 8 CON, bit 9 FAB, bits 13:10 independent SLOT3..SLOT0.
 * ----------------------------------------------------------------------------------------------- */
#define OWAS_CFS_RST_OCTRAM              (1U << 7)
#define OWAS_CFS_RST_EFPGA_CON           (1U << 8)
#define OWAS_CFS_RST_EFPGA_FAB           (1U << 9)
#define OWAS_CFS_RST_EFPGA_SLOT0         (1U << 10)
#define OWAS_CFS_RST_EFPGA_SLOT1         (1U << 11)
#define OWAS_CFS_RST_EFPGA_SLOT2         (1U << 12)
#define OWAS_CFS_RST_EFPGA_SLOT3         (1U << 13)
#define OWAS_CFS_RST_EFPGA_SLOTS_MASK    (OWAS_CFS_RST_EFPGA_SLOT0 | OWAS_CFS_RST_EFPGA_SLOT1 | \
                                          OWAS_CFS_RST_EFPGA_SLOT2 | OWAS_CFS_RST_EFPGA_SLOT3)
#define OWAS_CFS_RST_SLOT_NPU_MASK       OWAS_CFS_RST_EFPGA_SLOTS_MASK
#define OWAS_OCTRAM_INIT_CYCLES          1100000U      /* >20 ms OctalMemoryController_quad power-up reset at 50 MHz */

/* -----------------------------------------------------------------------------------------------
 * Hardware Interrupt Lines (routed to NEORV32 GPIO FIRQ controller in core_complex_wrapper.vhd)
 *   irq_cpu[0] -> GPIO pin 0: efpga_fault_irq_o  (level-high latched PMP / AXI watchdog fault)
 *   irq_cpu[1] -> GPIO pin 1: efpga_usr_irq_o[0] (rising-edge sticky NPU tile/layer completion)
 * ----------------------------------------------------------------------------------------------- */
#define OWAS_IRQ_PIN_EFPGA_FAULT         0
#define OWAS_IRQ_PIN_EFPGA_DONE          1
#define OWAS_GPIO_EFPGA_FAULT_IRQ        (1U << OWAS_IRQ_PIN_EFPGA_FAULT)
#define OWAS_GPIO_EFPGA_DONE_IRQ         (1U << OWAS_IRQ_PIN_EFPGA_DONE)
#define OWAS_GPIO_EFPGA_IRQ_MASK         (OWAS_GPIO_EFPGA_FAULT_IRQ | OWAS_GPIO_EFPGA_DONE_IRQ)

/* -----------------------------------------------------------------------------------------------
 * V2 OWAS_Fabric Bitstream Geometry (exact raw .bin size — NEVER append trailing zero padding!)
 * Verified against V2 OWAS_Fabric bitStreamSpec (11 cols x 47 q_of_n(2,9) frames x 18 rows).
 * ----------------------------------------------------------------------------------------------- */
#define OWAS_EFPGA_FABRIC_COLS           11U           /* X0 west IO + X1..X9 CLBs + X10 east NPU */
#define OWAS_EFPGA_FABRIC_ROWS           18U           /* 16 interior + 2 border rows */
#define OWAS_EFPGA_FRAMES_PER_COL        47U           /* q_of_n(2, 9): 11 direct + C(9,2) */
#define OWAS_EFPGA_FRAME_WORD_BYTES      4U
#define OWAS_EFPGA_WORD_ALIGN_MASK       (OWAS_EFPGA_FRAME_WORD_BYTES - 1U)
#define OWAS_EFPGA_BITS_PER_BYTE         8U
#define OWAS_EFPGA_FRAME_WORDS           (1U + OWAS_EFPGA_FABRIC_ROWS)
#define OWAS_EFPGA_BITSTREAM_HDR_BYTES   20U           /* 5-word sync header ending in 0xFAB0FAB1 */
#define OWAS_EFPGA_BITSTREAM_FTR_BYTES   4U            /* 1-word desync footer (0x00100000) */
#define OWAS_EFPGA_BITSTREAM_PAYLOAD_B   (OWAS_EFPGA_FABRIC_COLS * OWAS_EFPGA_FRAMES_PER_COL * \
                                          OWAS_EFPGA_FRAME_WORDS * OWAS_EFPGA_FRAME_WORD_BYTES)
#define OWAS_EFPGA_BITSTREAM_BYTES       (OWAS_EFPGA_BITSTREAM_HDR_BYTES + \
                                          OWAS_EFPGA_BITSTREAM_PAYLOAD_B + \
                                          OWAS_EFPGA_BITSTREAM_FTR_BYTES) /* 39,316 bytes */
#define OWAS_EFPGA_BITSTREAM_WORDS       (OWAS_EFPGA_BITSTREAM_BYTES / OWAS_EFPGA_FRAME_WORD_BYTES) /* 9,829 */

#define OWAS_EFPGA_DBG_RST_ASSERT        0x00000000U   /* Active-low soft-logic reset via DEBUG_OUT[0] */
#define OWAS_EFPGA_DBG_RST_RELEASE       0x00000001U
#define OWAS_EFPGA_DECOUPLE_TIMEOUT      10000U
#define OWAS_EFPGA_RESET_HOLD_CYCLES     64U
#define OWAS_EFPGA_CFG_FINISH_SPINS      4096U

/* Return codes for owas_efpga_boot() and owas_efpga_wait_done_irq() */
#define OWAS_EFPGA_OK                    0
#define OWAS_EFPGA_ERR_NO_MGR           -1
#define OWAS_EFPGA_ERR_DECOUPLE         -2
#define OWAS_EFPGA_ERR_BITSTREAM_LEN    -3
#define OWAS_EFPGA_ERR_CONFIG_COUNT     -4
#define OWAS_EFPGA_ERR_PMP              -5
#define OWAS_EFPGA_ERR_STILL_DECOUPLED  -6
#define OWAS_EFPGA_ERR_TIMEOUT          -7
#define OWAS_EFPGA_ERR_FAULT            -8
#define OWAS_EFPGA_ERR_UART_BUSY        -9
#define OWAS_EFPGA_ERR_CFG_INCOMPLETE   -10
#define OWAS_EFPGA_ERR_FAULT_LOCKED     -11

/* Software-latched pending eFPGA IRQ flags updated by owas_efpga_gpio_isr(). */
static volatile uint32_t owas_efpga_irq_flags_ = 0U;

/* NEORV32 GPIO FIRQ trap handler for eFPGA DONE (pin 1) and FAULT (pin 0). */
static void owas_efpga_gpio_isr(void) {
    uint32_t pend = neorv32_gpio_irq_get();
    owas_efpga_irq_flags_ |= pend;
    if ((pend & OWAS_GPIO_EFPGA_FAULT_IRQ) != 0U) {
        /* Mask level-triggered fault line until software clears EFPGA_MGR faults. */
        neorv32_gpio_irq_enable(NEORV32_GPIO->IRQ_ENABLE & ~OWAS_GPIO_EFPGA_FAULT_IRQ);
    }
    neorv32_gpio_irq_clr(pend);
}

/* Arm NEORV32 GPIO FIRQ interrupts (pin 1 rising-edge DONE, pin 0 high-level FAULT). */
static inline void owas_efpga_irq_init(void) {
    if (neorv32_cpu_csr_read(CSR_MTVEC) == 0U) {
        neorv32_rte_setup();
    }
    neorv32_cpu_csr_clr(CSR_MSTATUS, 1U << CSR_MSTATUS_MIE);
    __asm__ volatile("" ::: "memory");

    neorv32_gpio_irq_enable(0U);
    owas_efpga_irq_flags_ = 0U;

    neorv32_rte_handler_install(GPIO_TRAP_CODE, owas_efpga_gpio_isr);
    neorv32_gpio_irq_setup(OWAS_IRQ_PIN_EFPGA_FAULT, GPIO_TRIG_LEVEL_HIGH);
    neorv32_gpio_irq_setup(OWAS_IRQ_PIN_EFPGA_DONE,  GPIO_TRIG_EDGE_RISING);
    neorv32_gpio_irq_clr(OWAS_GPIO_EFPGA_IRQ_MASK);
    neorv32_gpio_irq_enable(OWAS_GPIO_EFPGA_IRQ_MASK);

    neorv32_cpu_csr_set(CSR_MIE, 1U << GPIO_FIRQ_ENABLE);
    __asm__ volatile("" ::: "memory");
    neorv32_cpu_csr_set(CSR_MSTATUS, 1U << CSR_MSTATUS_MIE);
}

/* Stream raw .bin bytes into CONFIG_DATA while keeping the slot decoupled.
 * Guards against external UART preemption, relies on V2 efpga_manager AXI-Lite backpressure
 * (SelfWriteReady), verifies CONFIG_COUNT, waits for ConfigFSM idle, and checks AXI_CONFIGURED.
 */
static inline int owas_efpga_stream_bitstream_isolated(uintptr_t mgr_base,
                                                       const uint8_t *bitstream,
                                                       size_t byte_count) {
    if ((bitstream == NULL) || (byte_count == 0U) ||
        ((byte_count % OWAS_EFPGA_FRAME_WORD_BYTES) != 0U)) {
        return OWAS_EFPGA_ERR_BITSTREAM_LEN;
    }
    if (efpga_subsystem_is_uart_config_active(mgr_base)) {
        return OWAS_EFPGA_ERR_UART_BUSY;
    }

    mmio_efpga_manager_t *mgr = EFPGA_MGR(mgr_base);
    uint32_t words = (uint32_t)(byte_count / OWAS_EFPGA_FRAME_WORD_BYTES);
    efpga_subsystem_clear_config_status(mgr_base, true, false, false);
    uint32_t cnt_before = mgr->CONFIG_COUNT;

    if (((uintptr_t)bitstream & OWAS_EFPGA_WORD_ALIGN_MASK) == 0U) {
        const uint32_t *wptr = (const uint32_t *)bitstream;
        for (uint32_t i = 0U; i < words; i++) {
            mgr->CONFIG_DATA = wptr[i];
        }
    } else {
        for (uint32_t i = 0U; i < words; i++) {
            size_t off = (size_t)i * OWAS_EFPGA_FRAME_WORD_BYTES;
            uint32_t w = ((uint32_t)bitstream[off + 0U]) |
                         ((uint32_t)bitstream[off + 1U] << (1U * OWAS_EFPGA_BITS_PER_BYTE)) |
                         ((uint32_t)bitstream[off + 2U] << (2U * OWAS_EFPGA_BITS_PER_BYTE)) |
                         ((uint32_t)bitstream[off + 3U] << (3U * OWAS_EFPGA_BITS_PER_BYTE));
            mgr->CONFIG_DATA = w;
        }
    }

    uint32_t cnt_written = mgr->CONFIG_COUNT - cnt_before;
    if (cnt_written != words) {
        return OWAS_EFPGA_ERR_CONFIG_COUNT;
    }

    if (efpga_subsystem_wait_config_idle(mgr_base, OWAS_EFPGA_CFG_FINISH_SPINS) != EFPGA_OK) {
        return OWAS_EFPGA_ERR_UART_BUSY;
    }

    efpga_subsystem_config_status_t cfg;
    if (efpga_subsystem_get_config_status(mgr_base, &cfg) != EFPGA_OK) {
        return OWAS_EFPGA_ERR_CFG_INCOMPLETE;
    }
    if (cfg.uart_in_progress || cfg.last_src_is_uart) {
        return OWAS_EFPGA_ERR_UART_BUSY;
    }
    if (!cfg.axi_configured || (cfg.fsm_state != EFPGA_CONFIG_FSM_UNSYNCED)) {
        return OWAS_EFPGA_ERR_CFG_INCOMPLETE;
    }
    return OWAS_EFPGA_OK;
}

/* Universal DI-OWAS bring-up sequence supporting dual PMP regions:
 *   - PMP Region 0 (RW): [pmp0_base, pmp0_limit) for activation ping-pong buffers.
 *   - PMP Region 1 (RO): [pmp1_base, pmp1_limit) optional read-only parameter window (pass 0,0 to skip).
 */
static inline int owas_efpga_boot_ex(const uint8_t *bitstream,
                                     size_t byte_count,
                                     uint32_t pmp0_base,
                                     uint32_t pmp0_limit,
                                     uint32_t pmp1_base,
                                     uint32_t pmp1_limit) {
    if (efpga_subsystem_init(OWAS_EFPGA_MGR_BASE) != OWAS_EFPGA_EXPECTED_HW_VER) {
        return OWAS_EFPGA_ERR_NO_MGR;
    }
    if (efpga_subsystem_decouple(OWAS_EFPGA_MGR_BASE, true, OWAS_EFPGA_DECOUPLE_TIMEOUT) != EFPGA_OK) {
        return OWAS_EFPGA_ERR_DECOUPLE;
    }

    if ((bitstream != NULL) && (byte_count > 0U)) {
        int rc = owas_efpga_stream_bitstream_isolated(OWAS_EFPGA_MGR_BASE, bitstream, byte_count);
        if (rc != OWAS_EFPGA_OK) {
            return rc;
        }
    }

    NEORV32_CFS->REG[0] |= OWAS_CFS_RST_SLOT_NPU_MASK;
    hal_cpu_delay_cycles(OWAS_EFPGA_RESET_HOLD_CYCLES);
    NEORV32_CFS->REG[0] &= ~OWAS_CFS_RST_SLOT_NPU_MASK;
    hal_cpu_delay_cycles(OWAS_EFPGA_RESET_HOLD_CYCLES);

    efpga_subsystem_write_debug_io(OWAS_EFPGA_MGR_BASE, OWAS_EFPGA_DBG_RST_ASSERT);
    hal_cpu_delay_cycles(OWAS_EFPGA_RESET_HOLD_CYCLES);
    efpga_subsystem_write_debug_io(OWAS_EFPGA_MGR_BASE, OWAS_EFPGA_DBG_RST_RELEASE);
    hal_cpu_delay_cycles(OWAS_EFPGA_RESET_HOLD_CYCLES);

    efpga_subsystem_clear_faults(OWAS_EFPGA_MGR_BASE, true, true, true);

    bool any_pmp = false;
    if (pmp0_limit > pmp0_base) {
        if (efpga_subsystem_set_pmp_region(OWAS_EFPGA_MGR_BASE, 0U,
                                           pmp0_base, pmp0_limit,
                                           true, true, false, false) != EFPGA_OK) {
            return OWAS_EFPGA_ERR_PMP;
        }
        any_pmp = true;
    }
    if (pmp1_limit > pmp1_base) {
        if (efpga_subsystem_set_pmp_region(OWAS_EFPGA_MGR_BASE, 1U,
                                           pmp1_base, pmp1_limit,
                                           true, false, false, false) != EFPGA_OK) {
            return OWAS_EFPGA_ERR_PMP;
        }
        any_pmp = true;
    }
    if (efpga_subsystem_set_pmp_enable(OWAS_EFPGA_MGR_BASE, any_pmp) != EFPGA_OK) {
        return OWAS_EFPGA_ERR_PMP;
    }

    efpga_subsystem_set_usr_irq_en(OWAS_EFPGA_MGR_BASE, true);

    int rc = efpga_subsystem_recouple_checked(OWAS_EFPGA_MGR_BASE, OWAS_EFPGA_DECOUPLE_TIMEOUT);
    if (rc != EFPGA_OK) {
        if (rc == EFPGA_ERR_UART_BUSY) {
            return OWAS_EFPGA_ERR_UART_BUSY;
        }
        if (rc == EFPGA_ERR_FAULT_LOCKED) {
            return OWAS_EFPGA_ERR_FAULT_LOCKED;
        }
        return OWAS_EFPGA_ERR_STILL_DECOUPLED;
    }

    owas_efpga_irq_init();
    return OWAS_EFPGA_OK;
}

static inline int owas_efpga_boot(const uint8_t *bitstream,
                                  size_t byte_count,
                                  uint32_t pmp_base,
                                  uint32_t pmp_limit) {
    return owas_efpga_boot_ex(bitstream, byte_count, pmp_base, pmp_limit, 0U, 0U);
}

/* Sleep in RISC-V WFI until NEORV32 GPIO FIRQ delivers NPU DONE (pin 1) or FAULT (pin 0).
 * Generates zero AXI crossbar traffic and zero busy-wait CPU activity.
 */
static inline int owas_efpga_wait_done_irq(void *ctx) {
    (void)ctx;
    for (;;) {
        neorv32_cpu_csr_clr(CSR_MSTATUS, 1U << CSR_MSTATUS_MIE);
        __asm__ volatile("" ::: "memory");

        uint32_t flags = owas_efpga_irq_flags_;
        if ((flags & OWAS_GPIO_EFPGA_IRQ_MASK) != 0U) {
            owas_efpga_irq_flags_ = flags & ~OWAS_GPIO_EFPGA_IRQ_MASK;
            __asm__ volatile("" ::: "memory");
            neorv32_cpu_csr_set(CSR_MSTATUS, 1U << CSR_MSTATUS_MIE);
            return ((flags & OWAS_GPIO_EFPGA_FAULT_IRQ) != 0U)
                       ? OWAS_EFPGA_ERR_FAULT
                       : OWAS_EFPGA_OK;
        }

        /* WFI wakes on any enabled pending FIRQ even while mstatus.MIE == 0 (neorv32_cpu_control.vhd). */
        neorv32_cpu_sleep();
        __asm__ volatile("" ::: "memory");
        neorv32_cpu_csr_set(CSR_MSTATUS, 1U << CSR_MSTATUS_MIE);
    }
}

#ifdef __cplusplus
}
#endif

#endif /* OWAS_EFPGA_NPU_H */
