// DI-OWAS eFPGA NPU Bare-Metal Software Demo Testbench
//
// Dedicated simulation harness for running bare-metal NEORV32 eFPGA NPU demos
// (`units/firmware/efpga_flex_demo` and `units/firmware/efpga_xfmr_demo`) on
// the full `diowas_top` SoC without modifying `diowas_top_tb.v` or slowing down
// `make sim_fpga` / `make sim_asic`.
//
// Plusargs:
//   +fw_hex=<path>         32-bit LE hex words (from `make hex`, neorv32_raw_exe.hex)
//                          backdoor-preloaded into SRAM0 (0x0000_0000, 16 KB).
//   +bitstream_hex=<path>  (when -DREAL_FABRIC=1) 39,316 byte-per-line hex file
//                          injected directly into `fabric_inst.SelfWriteData/Strobe`
//                          before releasing NEORV32, avoiding a 64 MB Octal PSRAM BFM.
//   +timeout_ms=<N>        Optional simulation wall timeout in ms (default: 40 ms).

`timescale 1 ns/100 ps

`define CORE_CLK_PERIOD 20  // 50 MHz SoC clock
`define JTAG_CLK_PERIOD 200 // 5 MHz JTAG clock

module diowas_efpga_demo_tb;

  // JTAG interface (drives jtag_tasks.vh)
  reg  tck, tms, tdi;
  wire tdo;
`include "jtag_tasks.vh"

  // Global clock & reset
  reg  clk, rstn;
  wire uart_txd;
  wire [1:0] spi_csn, spiram_csn;
  wire spi_sck, spi_sdo, spiram_sck, spiram_sdo;

  always #(`CORE_CLK_PERIOD/2) clk = ~clk;

  // Full DI-OWAS SoC (without TECH_FPGA so efpga_subsystem_top + IHP SRAMs are active)
  diowas_top diowas_top_dut (
    .clk_i              (clk),
    .rstn_i             (rstn),
    .jtag_tck_i         (tck),
    .jtag_tdi_i         (tdi),
    .jtag_tdo_o         (tdo),
    .jtag_tms_i         (tms),
    .spi_csn_o          (spi_csn),
    .spi_sck_o          (spi_sck),
    .spi_sdo_o          (spi_sdo),
    .spi_sdi_i          (1'b0),
    .twi_scl_o          (),
    .twi_scl_i          (1'b1),
    .twi_sda_o          (),
    .twi_sda_i          (1'b1),
    .status_led_o       (),
    .console_txd_o      (uart_txd),
    .console_rxd_i      (1'b1),
    .spiram_clk_o       (spiram_sck),
    .spiram_csn_o       (spiram_csn),
    .spiram_sdi_i       (1'b0),
    .spiram_sdo_o       (spiram_sdo),
    .octram_bus_clk_o   (),
    .octram_csn_o       (),
    .octram_resetn_o    (),
    .octram_strobe_i    (4'h0),
    .octram_strobe_o    (),
    .octram_strobe_oe_o (),
    .octram_data_i      (32'h00000000),
    .octram_data_o      (),
    .octram_data_oe_o   (),
    .cam_pixel_clk_i    (1'b0),
    .cam_line_valid_i   (1'b0),
    .cam_frame_valid_i  (1'b0),
    .cam_pixel_data_i   (12'h000),
    .cam_doutif_data_o  (),
    .cam_doutif_valid_o (),
    .cam_doutif_first_o (),
    .cam_doutif_clk_o   (),
    .bhif_rxd_i         (2'b11),
    .bhif_cts_o         (),
    .efpga_io_out_o     (),
    .efpga_io_oe_o      (),
    .efpga_io_in_i      (8'h00),
    .efpga_cfg_sclk_i   (1'b0),
    .efpga_cfg_sdata_i  (1'b0)
  );

  // Fast UART0 console receiver (matches SIM_FAST_UART=1 -> 2,500,000 baud)
`ifdef DEMO_SLOW_UART
  localparam integer TB_BAUD_RATE = 19200;
`else
  localparam integer TB_BAUD_RATE = 2500000;
`endif

  wire [7:0] uart_rx_data;
  wire       uart_rx_valid;

  uart_rtx_receiver #(
    .CLOCK_FREQ (50000000),
    .BAUD_RATE  (TB_BAUD_RATE)
  ) u_uart_rx (
    .clk_i   (clk),
    .txd_i   (uart_txd),
    .data_o  (uart_rx_data),
    .valid_o (uart_rx_valid)
  );

  // Capture each UART0 output line and terminate cleanly on PASS/FAIL
  reg [7:0] line_buf [0:127];
  integer   line_len;
  reg       sim_done;
  reg       sim_passed;

  always @(posedge clk or negedge rstn) begin
    if (!rstn) begin
      line_len   <= 0;
      sim_done   <= 1'b0;
      sim_passed <= 1'b0;
    end else if (uart_rx_valid) begin
      if ((uart_rx_data == 8'd10) || (uart_rx_data == 8'd13)) begin
        if (line_len >= 14) begin
          if ((line_buf[0]  == "F") && (line_buf[1]  == "L") && (line_buf[2]  == "E") && (line_buf[3]  == "X") &&
              (line_buf[4]  == " ") && (line_buf[5]  == "D") && (line_buf[6]  == "E") && (line_buf[7]  == "M") &&
              (line_buf[8]  == "O") && (line_buf[9]  == " ") &&
              (line_buf[10] == "P") && (line_buf[11] == "A") && (line_buf[12] == "S") && (line_buf[13] == "S")) begin
            sim_done   <= 1'b1;
            sim_passed <= 1'b1;
          end else if ((line_buf[0]  == "X") && (line_buf[1]  == "F") && (line_buf[2]  == "M") && (line_buf[3]  == "R") &&
                       (line_buf[4]  == " ") && (line_buf[5]  == "D") && (line_buf[6]  == "E") && (line_buf[7]  == "M") &&
                       (line_buf[8]  == "O") && (line_buf[9]  == " ") &&
                       (line_buf[10] == "P") && (line_buf[11] == "A") && (line_buf[12] == "S") && (line_buf[13] == "S")) begin
            sim_done   <= 1'b1;
            sim_passed <= 1'b1;
          end else if (((line_buf[0] == "F") && (line_buf[1] == "L") && (line_buf[2] == "E") && (line_buf[3] == "X")) ||
                       ((line_buf[0] == "X") && (line_buf[1] == "F") && (line_buf[2] == "M") && (line_buf[3] == "R"))) begin
            if ((line_buf[10] == "F") && (line_buf[11] == "A") && (line_buf[12] == "I") && (line_buf[13] == "L")) begin
              sim_done   <= 1'b1;
              sim_passed <= 1'b0;
            end
          end
        end
        line_len <= 0;
      end else if ((uart_rx_data >= 8'd32) && (uart_rx_data <= 8'd126)) begin
        if (line_len < 128) begin
          line_buf[line_len] <= uart_rx_data;
          line_len           <= line_len + 1;
        end
      end
    end
  end

  // Jump halted NEORV32 to entry_pc (via progbuf: csrw dpc, s0; ebreak) and resume
  task jtag_riscv_jump_and_resume;
    input [31:0] entry_pc;
    reg   [31:0] tmp;
  begin
    // Load entry_pc into s0 (x8 = regno 0x1008)
    jtag_dmi_write(7'h04, entry_pc);
    jtag_dmi_write(7'h17, 32'h00231008); // transfer=1, write=1, regno=s0
    tmp = 32'h00001000;
    while (tmp[12] == 1'b1) jtag_dmi_read(7'h16, tmp);

    // Program buffer: csrw dpc, s0 (0x7b141073); ebreak (0x00100073)
    jtag_dmi_write(7'h20, 32'h7b141073);
    jtag_dmi_write(7'h21, 32'h00100073);
    jtag_dmi_write(7'h17, 32'h00241000); // postexec=1, transfer=0
    tmp = 32'h00001000;
    while (tmp[12] == 1'b1) jtag_dmi_read(7'h16, tmp);
    if (tmp[10:8] != 3'b000) begin
      $display("[DEMO-TB] ERROR: JTAG dpc write failed (abstractcs=0x%08x)", tmp);
      $finish;
    end

    // Resume CPU execution from dpc
    jtag_dmi_write(7'h10, 32'h40000001); // resumereq=1, dmactive=1
    jtag_dmi_read(7'h11, tmp);
    while (tmp[17] != 1'b1) jtag_dmi_read(7'h11, tmp); // wait for allresumeack
    jtag_dmi_write(7'h10, 32'h00000001); // resumereq=0, dmactive=1
  end
  endtask

  // Backdoor SRAM0 preload (32-bit LE hex words) + SRAM1 zero initialization
  reg [31:0] fw_img [0:4095];
  reg [1023:0] fw_hex_path;
  integer w_idx;

`ifdef REAL_FABRIC
  localparam integer BS_BYTES = 39316;
  reg [7:0]    bs_mem [0:BS_BYTES-1];
  reg [1023:0] bs_hex_path;
  integer      bs_i;
  reg [31:0]   bs_word;
`endif

  integer timeout_ms;
  integer wait_ms;

  initial begin
    clk  = 1'b0;
    rstn = 1'b0;
    tck  = 1'b0;
    tms  = 1'b0;
    tdi  = 1'b0;

    if (!$value$plusargs("fw_hex=%s", fw_hex_path)) begin
      $display("[DEMO-TB] ERROR: Missing required plusarg +fw_hex=<path_to_neorv32_raw_exe.hex>");
      $finish;
    end
    if (!$value$plusargs("timeout_ms=%d", timeout_ms)) begin
      timeout_ms = 40;
    end

`ifdef WAVEDUMP
    $dumpfile("build/diowas_efpga_demo.vcd");
    $dumpvars(0, diowas_efpga_demo_tb);
`endif

    // Initialize SRAM0 image array to 0 before loading hex
    for (w_idx = 0; w_idx < 4096; w_idx = w_idx + 1) begin
      fw_img[w_idx] = 32'h00000000;
    end
    $display("[DEMO-TB] Loading firmware image '%0s' into SRAM0 (0x0000_0000)...", fw_hex_path);
    $readmemh(fw_hex_path, fw_img);

    // Backdoor-populate IHP 4096x8 byte-lane SRAM macros (SRAM0 = code, SRAM1 = zeroed data)
    for (w_idx = 0; w_idx < 4096; w_idx = w_idx + 1) begin
      diowas_top_dut.axi_sram0_inst.sram_b0.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][ 7: 0];
      diowas_top_dut.axi_sram0_inst.sram_b1.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][15: 8];
      diowas_top_dut.axi_sram0_inst.sram_b2.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][23:16];
      diowas_top_dut.axi_sram0_inst.sram_b3.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][31:24];
      diowas_top_dut.axi_sram1_inst.sram_b0.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
      diowas_top_dut.axi_sram1_inst.sram_b1.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
      diowas_top_dut.axi_sram1_inst.sram_b2.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
      diowas_top_dut.axi_sram1_inst.sram_b3.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
    end

    // Release system reset
    #200;
    rstn = 1'b1;
    #1000;

    // Reset JTAG TAP, activate Debug Module via ndmreset, and halt NEORV32
    jtag_tap_reset;
    #1000;
    jtag_riscv_reset;
    #1000;
    jtag_riscv_halt;
    #1000;

`ifdef REAL_FABRIC
    if (!$value$plusargs("bitstream_hex=%s", bs_hex_path)) begin
      $display("[DEMO-TB] ERROR: REAL_FABRIC=1 requires +bitstream_hex=<path_to_bitstream.hex>");
      $finish;
    end
    $display("[DEMO-TB] REAL_FABRIC=1: Injecting '%0s' (%0d words) into OWAS_Fabric ConfigFSM...",
             bs_hex_path, BS_BYTES / 4);
    $readmemh(bs_hex_path, bs_mem);

    @(negedge clk);
    force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe = 1'b0;
    force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteData   = 32'h00000000;
    repeat (4) @(negedge clk);

    for (bs_i = 0; bs_i < BS_BYTES; bs_i = bs_i + 4) begin
      bs_word = {bs_mem[bs_i], bs_mem[bs_i+1], bs_mem[bs_i+2], bs_mem[bs_i+3]};
      @(negedge clk);
      force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteData   = bs_word;
      force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe = 1'b1;
      @(negedge clk);
      force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe = 1'b0;
      @(negedge clk);
    end

    repeat (8) @(negedge clk);
    release diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteData;
    release diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe;
    $display("[DEMO-TB] REAL_FABRIC=1: Bitstream injection complete at t=%0t.", $time);
`endif

    // Jump NEORV32 directly to SRAM0 (0x0000_0000) and run demo firmware
    $display("[DEMO-TB] Jumping NEORV32 to 0x0000_0000 (UART0 @ %0d baud)...", TB_BAUD_RATE);
    $fflush();
    jtag_riscv_jump_and_resume(32'h00000000);

    // Wait for PASS/FAIL banner over UART0 (check every 100 us so sim exits promptly)
    for (wait_ms = 0; (wait_ms < (timeout_ms * 10)) && !sim_done; wait_ms = wait_ms + 1) begin
      #100_000; // 0.1 ms
      $fflush();
    end

    // Allow final newline to flush
    #20_000;

    if (!sim_done) begin
      $display("\n[DEMO-TB] ERROR: Simulation timed out after %0d ms!", timeout_ms);
      $finish;
    end else if (sim_passed) begin
      $display("\n[DEMO-TB] Simulation successful!");
      $finish;
    end else begin
      $display("\n[DEMO-TB] ERROR: Firmware reported FAIL!");
      $finish;
    end
  end

endmodule
