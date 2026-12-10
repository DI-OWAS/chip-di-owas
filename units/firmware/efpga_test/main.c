#include <core_complex.h>
#include <efpga_subsystem_hal.h>

#ifndef BAUD_RATE
#define BAUD_RATE 19200
#endif

// DI-OWAS top-level MMIO address map (units/top/src/rtl/diowas_top.v)
#define EFPGA_MGR_BASE         0xF0000000UL
#define EFPGA_STUB_SIGNATURE   0xDEADC0DEU
#define EFPGA_EXPECTED_HW_VER  0xFAB00001U

// NEORV32 CFS RESET_CTRL bitmask for all eFPGA domains (bits [12:8]: CON0, CON1, FAB, SLOT, NPU)
#define CFS_RESET_EFPGA_MASK   0x00001F00U

static void short_delay(uint32_t cycles) {
  for (volatile uint32_t k = 0; k < cycles; k++) {
    asm volatile ("nop");
  }
}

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

  // Cold-boot control & isolation state check (BitBang idle, Slot 0 decoupled, zero faults)
  uint32_t gctrl = mgr->GLOBAL_CTRL;
  if (gctrl != 0U) {
    neorv32_uart0_printf("ERR: GLOBAL_CTRL reset got 0x%x, expected 0x0\r\n", gctrl);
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

  // DMA AxPROT configuration via HAL
  uint8_t awprot = 0, arprot = 0;
  if (efpga_subsystem_set_dma_prot(EFPGA_MGR_BASE, 5U, 3U) != 0 ||
      efpga_subsystem_get_dma_prot(EFPGA_MGR_BASE, &awprot, &arprot) != 0 ||
      awprot != 5U || arprot != 3U) {
    neorv32_uart0_printf("ERR: DMA PROT got %u/%u, expected 5/3\r\n",
                         (unsigned)awprot, (unsigned)arprot);
    errors++;
  }

  // Bitstream stream port & 64 KB INCR DMA window counter check (safe non-sync words)
  uint32_t cnt_before = mgr->CONFIG_COUNT;
  mgr->CONFIG_DATA = 0x00000000U;
  EFPGA_CONFIG_DMA_PORT(EFPGA_MGR_BASE)[1] = 0x00000000U;
  uint32_t cnt_after = mgr->CONFIG_COUNT;
  gctrl = mgr->GLOBAL_CTRL;
  if ((cnt_after - cnt_before) != 2U || (gctrl & EFPGA_GLOBAL_CTRL_DESIGN_LOADED) == 0U) {
    neorv32_uart0_printf("ERR: CONFIG stream (cnt %u->%u, gctrl=0x%x)\r\n",
                         cnt_before, cnt_after, gctrl);
    errors++;
  } else {
    neorv32_uart0_printf("CONFIG_DATA + DMA window: OK\r\n");
  }

  // Top-level eFPGA domain reset isolation via NEORV32 CFS RESET_CTRL[12:8]
  NEORV32_CFS->REG[0] = CFS_RESET_EFPGA_MASK;
  short_delay(16U);
  NEORV32_CFS->REG[0] = 0U;
  short_delay(16U);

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
