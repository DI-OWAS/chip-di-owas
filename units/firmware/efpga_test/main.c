#include <core_complex.h>
#include <efpga_subsystem_hal.h>

#ifndef BAUD_RATE
#define BAUD_RATE 19200
#endif

// DI-OWAS top-level MMIO address map (units/top/src/rtl/diowas_top.v)
#define EFPGA_MGR_BASE         0xF0000000UL
#define EFPGA_STUB_SIGNATURE   0xDEADC0DEU
#define EFPGA_EXPECTED_HW_VER  0xFAB00001U

// NEORV32 CFS RESET_CTRL bitmask for eFPGA domains (V2 active: bit 8 CON0, bit 10 FAB, bit 11 SLOT; bits 9 & 12 reserved)
#define CFS_RESET_EFPGA_MASK   0x00001F00U

int main(void) {
  int errors = 0;
  mmio_efpga_manager_t *mgr = EFPGA_MGR(EFPGA_MGR_BASE);

  hal_cpu_init(BAUD_RATE);
  neorv32_uart0_printf("DI-OWAS - eFPGA subsystem HAL test\r\n");

  // Detect FPGA/simulation stubs (TECH_FPGA or efpga_subsystem_stub) cleanly
  uint32_t raw_ver = mgr->HW_VERSION;
  if (raw_ver == EFPGA_STUB_SIGNATURE) {
    neorv32_uart0_printf("eFPGA stub detected (0x%x), skipping hardware checks.\r\n", raw_ver);
    neorv32_uart0_printf("TEST PASS\r\n");
    return 0;
  }

  // Hardware presence & version check via HAL
  uint32_t hw_ver = efpga_subsystem_init(EFPGA_MGR_BASE);
  if (hw_ver != EFPGA_EXPECTED_HW_VER) {
    neorv32_uart0_printf("ERR: HW_VERSION got 0x%x, expected 0x%x\r\n", hw_ver, EFPGA_EXPECTED_HW_VER);
    errors++;
  } else {
    neorv32_uart0_printf("HW_VERSION: 0x%x OK\r\n", hw_ver);
  }

  // Dynamic capability discovery via HAL
  efpga_subsystem_capabilities_t caps;
  if (efpga_subsystem_get_capabilities(EFPGA_MGR_BASE, &caps) != 0 ||
      !caps.has_pmp || caps.num_pmp_regions != EFPGA_PMP_NUM_REGIONS ||
      !caps.has_wdog_dma_master || !caps.has_wdog_ctrl_slave ||
      caps.has_wb_slave || caps.has_wb_master) {
    neorv32_uart0_printf("ERR: capabilities mismatch (pmp=%u n=%u wdog=%u/%u wb=%u/%u)\r\n",
                         (unsigned)caps.has_pmp, (unsigned)caps.num_pmp_regions,
                         (unsigned)caps.has_wdog_dma_master, (unsigned)caps.has_wdog_ctrl_slave,
                         (unsigned)caps.has_wb_slave, (unsigned)caps.has_wb_master);
    errors++;
  } else {
    neorv32_uart0_printf("Capabilities: PMP(%u) WDOG(DM,CS) OK\r\n", (unsigned)caps.num_pmp_regions);
  }

  // Cold-boot control, config status & isolation state check (GLOBAL_CTRL RO 0, FSM idle, Slot 0 decoupled, zero faults)
  uint32_t gctrl = mgr->GLOBAL_CTRL;
  efpga_subsystem_config_status_t cfg;
  if (gctrl != 0U ||
      efpga_subsystem_get_config_status(EFPGA_MGR_BASE, &cfg) != EFPGA_OK ||
      cfg.axi_in_progress || cfg.uart_in_progress ||
      cfg.uart_configured ||
      cfg.fsm_state != EFPGA_CONFIG_FSM_UNSYNCED || cfg.word_count != 0U) {
    neorv32_uart0_printf("ERR: cold-boot gctrl=0x%x fsm=%s cnt=%u flags=%u/%u/%u/%u\r\n",
                         gctrl, efpga_subsystem_fsm_state_str(cfg.fsm_state), cfg.word_count,
                         (unsigned)cfg.axi_in_progress, (unsigned)cfg.uart_in_progress,
                         (unsigned)cfg.axi_configured, (unsigned)cfg.uart_configured);
    errors++;
  }

  efpga_subsystem_slot_state_t state;
  if (efpga_subsystem_get_slot_state(EFPGA_MGR_BASE, &state) != 0 ||
      !state.is_decoupled || state.host_active ||
      state.pmp_read_fault || state.pmp_write_fault || state.wdog_fault) {
    neorv32_uart0_printf("ERR: SLOT_STATUS mismatch (dec=%u host=%u faults=%u/%u/%u)\r\n",
                         (unsigned)state.is_decoupled, (unsigned)state.host_active,
                         (unsigned)state.pmp_read_fault, (unsigned)state.pmp_write_fault,
                         (unsigned)state.wdog_fault);
    errors++;
  }

  // Graceful decouple confirmation (already decoupled on cold boot)
  if (efpga_subsystem_decouple(EFPGA_MGR_BASE, false, 1000U) != 0) {
    neorv32_uart0_printf("ERR: decouple failed\r\n");
    errors++;
  }

  // Debug output register write/readback via HAL
  efpga_subsystem_write_debug_io(EFPGA_MGR_BASE, 0xA55A1234U);
  uint32_t dbg_rb = mgr->DEBUG_OUT;
  if (dbg_rb != 0xA55A1234U) {
    neorv32_uart0_printf("ERR: DEBUG_OUT got 0x%x, expected 0xA55A1234\r\n", dbg_rb);
    errors++;
  }

  // Dynamic PMP region configuration and 4 KB page masking while decoupled
  int rc0 = efpga_subsystem_set_pmp_region(EFPGA_MGR_BASE, 0U,
                                           0x20000FFFU, 0x23FFFABCU,
                                           true, true, true, true);
  int rc1 = efpga_subsystem_set_pmp_region(EFPGA_MGR_BASE, 1U,
                                           0x00000000U, 0x00003000U,
                                           true, false, false, false);
  int rc_oob = efpga_subsystem_set_pmp_region(EFPGA_MGR_BASE, EFPGA_PMP_NUM_REGIONS,
                                              0x00000000U, 0x00001000U,
                                              true, true, false, false);
  if (rc0 != 0 || rc1 != 0 || rc_oob >= 0 ||
      mgr->PMP[0].BASE != 0x20000003U || mgr->PMP[0].LIMIT != 0x23FFF003U ||
      mgr->PMP[1].BASE != 0x00000001U || mgr->PMP[1].LIMIT != 0x00003000U) {
    neorv32_uart0_printf("ERR: PMP mismatch (rc=%d/%d/%d r0=0x%x/0x%x r1=0x%x/0x%x)\r\n",
                         rc0, rc1, rc_oob,
                         mgr->PMP[0].BASE, mgr->PMP[0].LIMIT,
                         mgr->PMP[1].BASE, mgr->PMP[1].LIMIT);
    errors++;
  } else {
    neorv32_uart0_printf("PMP regions 0..1: OK\r\n");
  }

  // DMA AxPROT and decoupled SLOT_CTRL feature enable helpers via HAL
  uint8_t awprot = 0, arprot = 0;
  if (efpga_subsystem_set_dma_prot(EFPGA_MGR_BASE, 5U, 3U) != EFPGA_OK ||
      efpga_subsystem_get_dma_prot(EFPGA_MGR_BASE, &awprot, &arprot) != EFPGA_OK ||
      awprot != 5U || arprot != 3U) {
    neorv32_uart0_printf("ERR: DMA PROT got %u/%u, expected 5/3\r\n",
                         (unsigned)awprot, (unsigned)arprot);
    errors++;
  }

  if (efpga_subsystem_set_pmp_enable(EFPGA_MGR_BASE, true) != EFPGA_OK ||
      efpga_subsystem_set_pmp_enable(EFPGA_MGR_BASE, false) != EFPGA_OK ||
      efpga_subsystem_set_wdog_enable(EFPGA_MGR_BASE, 0x3U) != EFPGA_OK ||
      efpga_subsystem_set_wdog_enable(EFPGA_MGR_BASE, 0x0U) != EFPGA_OK ||
      efpga_subsystem_set_usr_irq_en(EFPGA_MGR_BASE, true) != EFPGA_OK ||
      efpga_subsystem_set_usr_irq_en(EFPGA_MGR_BASE, false) != EFPGA_OK) {
    neorv32_uart0_printf("ERR: V2 SLOT_CTRL enable helpers failed while decoupled\r\n");
    errors++;
  }

  // Bitstream stream port, 64 KB INCR DMA window, CONFIG_STATUS, and CONFIG_CLR check (safe non-sync words)
  efpga_subsystem_clear_config_status(EFPGA_MGR_BASE, true, true, false);
  efpga_subsystem_get_config_status(EFPGA_MGR_BASE, &cfg);
  bool pre_axi_cfg = cfg.axi_configured;
  uint32_t cnt_before = cfg.word_count;
  mgr->CONFIG_DATA = 0x00000000U;
  EFPGA_CONFIG_DMA_PORT(EFPGA_MGR_BASE)[1] = 0x00000000U;
  gctrl = mgr->GLOBAL_CTRL;
  if (efpga_subsystem_get_config_status(EFPGA_MGR_BASE, &cfg) != EFPGA_OK ||
      (cfg.word_count - cnt_before) != 2U || gctrl != 0U ||
      cfg.axi_configured != pre_axi_cfg || cfg.uart_configured ||
      cfg.fsm_state != EFPGA_CONFIG_FSM_UNSYNCED) {
    neorv32_uart0_printf("ERR: CONFIG stream (cnt %u->%u, gctrl=0x%x, fsm=%s, cfg=%u->%u)\r\n",
                         cnt_before, cfg.word_count, gctrl,
                         efpga_subsystem_fsm_state_str(cfg.fsm_state),
                         (unsigned)pre_axi_cfg, (unsigned)cfg.axi_configured);
    errors++;
  } else {
    efpga_subsystem_clear_config_status(EFPGA_MGR_BASE, true, true, true);
    if (efpga_subsystem_get_config_status(EFPGA_MGR_BASE, &cfg) != EFPGA_OK || cfg.word_count != 0U) {
      neorv32_uart0_printf("ERR: CONFIG_CLR did not reset CONFIG_COUNT (got %u)\r\n", cfg.word_count);
      errors++;
    } else {
      neorv32_uart0_printf("CONFIG_DATA + DMA window + CONFIG_CLR: OK\r\n");
    }
  }

  // Re-populate CONFIG_COUNT so the top-level CFS reset check verifies hardware reset clears it
  mgr->CONFIG_DATA = 0x00000000U;

  // Top-level eFPGA domain reset isolation via NEORV32 CFS RESET_CTRL[12:8]
  NEORV32_CFS->REG[0] = CFS_RESET_EFPGA_MASK;
  hal_cpu_delay_cycles(16U);
  NEORV32_CFS->REG[0] = 0U;
  hal_cpu_delay_cycles(16U);

  if (mgr->CONFIG_COUNT != 0U || mgr->DEBUG_OUT != 0U || mgr->PMP[0].BASE != 0U) {
    neorv32_uart0_printf("ERR: RESET_CTRL[12:8] did not clear eFPGA state (cnt=%u dbg=0x%x pmp0=0x%x)\r\n",
                         mgr->CONFIG_COUNT, mgr->DEBUG_OUT, mgr->PMP[0].BASE);
    errors++;
  } else {
    neorv32_uart0_printf("RESET_CTRL[12:8] isolation: OK\r\n");
  }

  if (errors != 0) {
    neorv32_uart0_printf("TEST FAIL (%d errors)\r\n", errors);
    return -1;
  }

  neorv32_uart0_printf("TEST PASS\r\n");
  return 0;
}
