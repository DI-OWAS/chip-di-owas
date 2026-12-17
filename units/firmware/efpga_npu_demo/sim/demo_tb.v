// DI-OWAS eFPGA NPU Bare-Metal Software Demo Testbench
//
// Dedicated simulation harness for running bare-metal NEORV32 eFPGA NPU demos
// (`flex_net`, `transformer_net`, `yolo_full`, `llm_full`) on the full `diowas_top` SoC
// without modifying `diowas_top_tb.v` or slowing down `make sim_fpga` / `make sim_asic`.
//
// Plusargs:
//   +fw_hex=<path>          32-bit LE hex words (from `make hex`, neorv32_raw_exe.hex)
//                           backdoor-preloaded into SRAM0 (0x0000_0000, 16 KB).
//   +bitstream_hex=<path>   (when -DREAL_FABRIC=1) exact-length byte-per-line hex file
//                           injected directly into `fabric_inst.SelfWriteData/Strobe`
//                           before releasing NEORV32.
//   +bitstream_bytes=<N>    (optional, when -DREAL_FABRIC=1) exact bitstream byte count
//                           (default: EXPECTED_BITSTREAM_BYTES = 39,316 B; zero trailing
//                           zero words are ever injected past this boundary).
//   +octram_dir=<dir>       (when -DENABLE_OCTRAM_SIM=1) directory holding generated
//                           Tiny-YOLOv2 or 15.7M LLM .mem files to backdoor-preload into
//                           the 4x APS12808L 32 MB Octal DDR PSRAM array (0x2000_0000).
//   +octram_mode=<mode>     (when -DENABLE_OCTRAM_SIM=1) `yolo` or `llm` preload map.
//   +dump_l9_hex=<path>     (optional, yolo mode) dump L9 output (8,192 words) on PASS.
//   +timeout_ms=<N>         Optional simulation wall timeout in ms (default: 40 ms).

`timescale 1 ns/100 ps

`define CORE_CLK_PERIOD 20  // 50 MHz SoC clock
`define JTAG_CLK_PERIOD 200 // 5 MHz JTAG clock

module demo_tb;

  // SoC clock, UART, and on-chip SRAM geometry constants
  localparam integer SOC_CLK_HZ             = 50000000;
  localparam integer UART_STD_BAUD          = 19200;
  localparam integer UART_FAST_BAUD         = 2500000;
  localparam integer SRAM_BYTES             = 16384;
  localparam integer WORD_BYTES             = 4;
  localparam integer SRAM_WORDS             = SRAM_BYTES / WORD_BYTES;
  localparam [31:0]  FW_ENTRY_PC            = 32'h00000000;

  // UART0 line-capture constants
  localparam integer LINE_BUF_BYTES         = 128;
  localparam integer BANNER_LEN_13          = 13; // "FLEX NET PASS" / "XFMR NET PASS" / "LLM FULL PASS"
  localparam integer BANNER_LEN_14          = 14; // "YOLO FULL PASS" / "YOLO FULL FAIL"
  localparam [7:0]   ASCII_LF               = 8'd10;
  localparam [7:0]   ASCII_CR               = 8'd13;
  localparam [7:0]   ASCII_PRINT_MIN        = 8'd32;
  localparam [7:0]   ASCII_PRINT_MAX        = 8'd126;

  // RISC-V Debug Module (DM v0.13) DMI addresses, commands, and RV32 progbuf opcodes
  localparam [6:0]   DMI_DATA0              = 7'h04;
  localparam [6:0]   DMI_DMCONTROL          = 7'h10;
  localparam [6:0]   DMI_DMSTATUS           = 7'h11;
  localparam [6:0]   DMI_ABSTRACTCS         = 7'h16;
  localparam [6:0]   DMI_COMMAND            = 7'h17;
  localparam [6:0]   DMI_PROGBUF0           = 7'h20;
  localparam [6:0]   DMI_PROGBUF1           = 7'h21;
  localparam [31:0]  DMCTRL_DMACTIVE        = 32'h00000001;
  localparam [31:0]  DMCTRL_RESUMEREQ       = 32'h40000001;
  localparam integer DMSTAT_ALLRESUMEACK    = 17;
  localparam integer ABSCS_BUSY_BIT         = 12;
  localparam integer ABSCS_CMDERR_MSB       = 10;
  localparam integer ABSCS_CMDERR_LSB       = 8;
  localparam [31:0]  ABSCS_BUSY_INIT        = (32'h00000001 << ABSCS_BUSY_BIT);
  localparam [2:0]   ABSCS_CMDERR_NONE      = 3'b000;
  localparam [31:0]  ABSCMD_WRITE_GPR_S0    = 32'h00231008; // transfer=1, write=1, aarsize=32, regno=x8 (s0)
  localparam [31:0]  ABSCMD_POSTEXEC_ONLY   = 32'h00241000; // postexec=1, transfer=0
  localparam [31:0]  RV32_CSRW_DPC_S0       = 32'h7b141073; // csrw dpc, s0
  localparam [31:0]  RV32_EBREAK            = 32'h00100073; // ebreak

  // Simulation timing constants (1 ns timescale)
  localparam integer DEFAULT_TIMEOUT_MS     = 40;
  localparam integer RST_HOLD_NS            = 200;
  localparam integer POST_RST_SETTLE_NS     = 1000;
  localparam integer JTAG_STEP_SETTLE_NS    = 1000;
  localparam integer POLL_STEP_NS           = 100_000; // 0.1 ms
  localparam integer POLL_STEPS_PER_MS      = 10;
  localparam integer UART_FLUSH_NS          = 20_000;
  localparam integer BS_PRE_SETTLE_CYCLES   = 4;
  localparam integer BS_POST_SETTLE_CYCLES  = 8;

  // OWAS 9x16 fabric bitstream geometry (matches api/owas_efpga_npu.h)
`ifdef REAL_FABRIC
  localparam integer FABRIC_COLS              = 11;
  localparam integer FABRIC_ROWS              = 18;
  localparam integer FRAMES_PER_COL           = 47;
  localparam integer FRAME_WORDS              = 1 + FABRIC_ROWS;
  localparam integer BITSTREAM_HDR_BYTES      = 20;
  localparam integer BITSTREAM_FTR_BYTES      = 4;
  localparam integer EXPECTED_BITSTREAM_BYTES =
      BITSTREAM_HDR_BYTES +
      (FABRIC_COLS * FRAMES_PER_COL * FRAME_WORDS * WORD_BYTES) +
      BITSTREAM_FTR_BYTES; // 39,316 B (9,829 words)
  localparam integer MAX_BITBYTES             = EXPECTED_BITSTREAM_BYTES;
`endif

`ifdef ENABLE_OCTRAM_SIM
  // 4 x 8 MB APS12808L = 32 MB Octal DDR PSRAM mapped at 0x2000_0000 .. 0x21FF_FFFF
  localparam integer OCTRAM_CHIP_ADDR_BITS    = 23;
  localparam integer OCTRAM_CHIP_BYTES        = (1 << OCTRAM_CHIP_ADDR_BITS);
  localparam integer OCTRAM_T_PU_PS           = 150_000_000;

  // Word offsets (byte_offset / 4) matching yolo_full/main.c & llm_full/main.c
  localparam integer YOLO_IN_WORD_BASE        = 32'h0000_0000 >> 2;
  localparam integer YOLO_OUT_B_WORD_BASE     = 32'h0010_0000 >> 2;
  localparam integer YOLO_BIAS_WORD_BASE      = 32'h0020_0000 >> 2;
  localparam integer YOLO_QUANT_WORD_BASE     = 32'h0020_8000 >> 2;
  localparam integer YOLO_LUT_WORD_BASE       = 32'h0021_0000 >> 2;
  localparam integer YOLO_WEIGHT_WORD_BASE    = 32'h0022_0000 >> 2;
  localparam integer YOLO_L9_OUT_WORDS        = 8192;

  localparam integer LLM_LUT_WORD_BASE        = 32'h001B_0000 >> 2;
  localparam integer LLM_QUANT_WORD_BASE      = 32'h001B_1000 >> 2;
  localparam integer LLM_WEIGHT_WORD_BASE     = 32'h001E_1000 >> 2;
  localparam integer LLM_EMBED_WORD_BASE      = 32'h010E_1000 >> 2;
  localparam integer LLM_CPUPARAM_WORD_BASE   = 32'h016E_1000 >> 2;
  localparam integer LLM_META_WORD_BASE       = 32'h0175_1000 >> 2;
  localparam integer LLM_PROMPT_WORD_BASE     = 32'h0175_1010 >> 2;
`endif

  // JTAG interface (drives jtag_tasks.vh)
  reg  tck, tms, tdi;
  wire tdo;
`include "jtag_tasks.vh"

  // Global clock & reset
  reg  clk, rstn;
  wire uart_txd;
  wire [1:0] spi_csn, spiram_csn;
  wire spi_sck, spi_sdo, spiram_sck, spiram_sdo;

`ifdef ENABLE_OCTRAM_SIM
  wire [3:0]  octram_bus_clk;
  wire [3:0]  octram_csn;
  wire        octram_resetn;
  wire [3:0]  octram_strobe_o;
  wire [3:0]  octram_strobe_oe;
  wire [31:0] octram_data_o;
  wire [3:0]  octram_data_oe;
`ifdef FAST_SOC
  wire [3:0]  octram_strobe_i = 4'h0;
  wire [31:0] octram_data_i   = 32'h00000000;
`else
  wire [31:0] octram_bus_dq;
  wire [3:0]  octram_bus_dqs;
  wire [31:0] octram_data_i   = octram_bus_dq;
  wire [3:0]  octram_strobe_i = octram_bus_dqs;

  genvar och;
  generate
    for (och = 0; och < 4; och = och + 1) begin : gen_octram_bus
      assign #0.1 octram_bus_dq[och*8 +: 8] = octram_data_oe[och]   ? octram_data_o[och*8 +: 8] : 8'bz;
      assign #0.1 octram_bus_dqs[och]       = octram_strobe_oe[och] ? octram_strobe_o[och]      : 1'bz;
    end
  endgenerate

  aps12808l_model #(.ADDR_BITS(OCTRAM_CHIP_ADDR_BITS), .SEED(1), .T_PU(OCTRAM_T_PU_PS), .INIT_BYTE(0)) u_octram_chip0 (
    .CE_n(octram_csn[0]), .CLK(octram_bus_clk[0]), .RESET_n(octram_resetn),
    .DQ(octram_bus_dq[7:0]), .DQS(octram_bus_dqs[0])
  );
  aps12808l_model #(.ADDR_BITS(OCTRAM_CHIP_ADDR_BITS), .SEED(2), .T_PU(OCTRAM_T_PU_PS), .INIT_BYTE(0)) u_octram_chip1 (
    .CE_n(octram_csn[1]), .CLK(octram_bus_clk[1]), .RESET_n(octram_resetn),
    .DQ(octram_bus_dq[15:8]), .DQS(octram_bus_dqs[1])
  );
  aps12808l_model #(.ADDR_BITS(OCTRAM_CHIP_ADDR_BITS), .SEED(3), .T_PU(OCTRAM_T_PU_PS), .INIT_BYTE(0)) u_octram_chip2 (
    .CE_n(octram_csn[2]), .CLK(octram_bus_clk[2]), .RESET_n(octram_resetn),
    .DQ(octram_bus_dq[23:16]), .DQS(octram_bus_dqs[2])
  );
  aps12808l_model #(.ADDR_BITS(OCTRAM_CHIP_ADDR_BITS), .SEED(4), .T_PU(OCTRAM_T_PU_PS), .INIT_BYTE(0)) u_octram_chip3 (
    .CE_n(octram_csn[3]), .CLK(octram_bus_clk[3]), .RESET_n(octram_resetn),
    .DQ(octram_bus_dq[31:24]), .DQS(octram_bus_dqs[3])
  );
`endif
`else
  wire [3:0]  octram_bus_clk, octram_csn, octram_strobe_o, octram_strobe_oe, octram_data_oe;
  wire        octram_resetn;
  wire [31:0] octram_data_o;
  wire [3:0]  octram_strobe_i = 4'h0;
  wire [31:0] octram_data_i   = 32'h00000000;
`endif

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
    .octram_bus_clk_o   (octram_bus_clk),
    .octram_csn_o       (octram_csn),
    .octram_resetn_o    (octram_resetn),
    .octram_strobe_i    (octram_strobe_i),
    .octram_strobe_o    (octram_strobe_o),
    .octram_strobe_oe_o (octram_strobe_oe),
    .octram_data_i      (octram_data_i),
    .octram_data_o      (octram_data_o),
    .octram_data_oe_o   (octram_data_oe),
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
    .efpga_cfg_rx_i     (1'b1),
    .efpga_cfg_led_o    ()
  );

  // Minimal post-config random 0/1 power-on init strictly for FLUT sync_ff.Q (works for TB & firmware config)
`ifdef REAL_FABRIC
  always @(posedge diowas_top_dut.efpga_subsystem_top_inst.efpga_axi_configured) begin
`include "init_fabric_cold.vh"
  end
`endif

`ifdef DEMO_SLOW_UART
  localparam integer TB_BAUD_RATE = UART_STD_BAUD;
`else
  localparam integer TB_BAUD_RATE = UART_FAST_BAUD;
`endif

  wire [7:0] uart_rx_data;
  wire       uart_rx_valid;

  uart_rtx_receiver #(
    .CLOCK_FREQ (SOC_CLK_HZ),
    .BAUD_RATE  (TB_BAUD_RATE)
  ) u_uart_rx (
    .clk_i   (clk),
    .txd_i   (uart_txd),
    .data_o  (uart_rx_data),
    .valid_o (uart_rx_valid)
  );

  // Capture each UART0 output line and terminate cleanly on PASS/FAIL
  reg [7:0] line_buf [0:LINE_BUF_BYTES-1];
  integer   line_len;
  reg       sim_done;
  reg       sim_passed;

  always @(posedge clk or negedge rstn) begin
    if (!rstn) begin
      line_len   <= 0;
      sim_done   <= 1'b0;
      sim_passed <= 1'b0;
    end else if (uart_rx_valid) begin
      if ((uart_rx_data == ASCII_LF) || (uart_rx_data == ASCII_CR)) begin
        if (line_len >= BANNER_LEN_13) begin
          if ((line_buf[0]  == "F") && (line_buf[1]  == "L") && (line_buf[2]  == "E") && (line_buf[3]  == "X") &&
              (line_buf[4]  == " ") && (line_buf[5]  == "N") && (line_buf[6]  == "E") && (line_buf[7]  == "T") &&
              (line_buf[8]  == " ") &&
              (line_buf[9]  == "P") && (line_buf[10] == "A") && (line_buf[11] == "S") && (line_buf[12] == "S")) begin
            sim_done   <= 1'b1;
            sim_passed <= 1'b1;
          end else if ((line_buf[0]  == "X") && (line_buf[1]  == "F") && (line_buf[2]  == "M") && (line_buf[3]  == "R") &&
                       (line_buf[4]  == " ") && (line_buf[5]  == "N") && (line_buf[6]  == "E") && (line_buf[7]  == "T") &&
                       (line_buf[8]  == " ") &&
                       (line_buf[9]  == "P") && (line_buf[10] == "A") && (line_buf[11] == "S") && (line_buf[12] == "S")) begin
            sim_done   <= 1'b1;
            sim_passed <= 1'b1;
          end else if ((line_buf[0]  == "L") && (line_buf[1]  == "L") && (line_buf[2]  == "M") &&
                       (line_buf[3]  == " ") && (line_buf[4]  == "F") && (line_buf[5]  == "U") && (line_buf[6]  == "L") && (line_buf[7] == "L") &&
                       (line_buf[8]  == " ") &&
                       (line_buf[9]  == "P") && (line_buf[10] == "A") && (line_buf[11] == "S") && (line_buf[12] == "S")) begin
            sim_done   <= 1'b1;
            sim_passed <= 1'b1;
          end else if ((line_len >= BANNER_LEN_14) &&
                       (line_buf[0]  == "Y") && (line_buf[1]  == "O") && (line_buf[2]  == "L") && (line_buf[3]  == "O") &&
                       (line_buf[4]  == " ") && (line_buf[5]  == "F") && (line_buf[6]  == "U") && (line_buf[7]  == "L") && (line_buf[8] == "L") &&
                       (line_buf[9]  == " ") &&
                       (line_buf[10] == "P") && (line_buf[11] == "A") && (line_buf[12] == "S") && (line_buf[13] == "S")) begin
            sim_done   <= 1'b1;
            sim_passed <= 1'b1;
          end else if (((line_buf[0] == "F") && (line_buf[1] == "L") && (line_buf[2] == "E") && (line_buf[3] == "X")) ||
                       ((line_buf[0] == "X") && (line_buf[1] == "F") && (line_buf[2] == "M") && (line_buf[3] == "R")) ||
                       ((line_buf[0] == "L") && (line_buf[1] == "L") && (line_buf[2] == "M") && (line_buf[3] == " "))) begin
            if ((line_buf[9] == "F") && (line_buf[10] == "A") && (line_buf[11] == "I") && (line_buf[12] == "L")) begin
              sim_done   <= 1'b1;
              sim_passed <= 1'b0;
            end
          end else if ((line_len >= BANNER_LEN_14) &&
                       (line_buf[0] == "Y") && (line_buf[1] == "O") && (line_buf[2] == "L") && (line_buf[3] == "O") &&
                       (line_buf[10] == "F") && (line_buf[11] == "A") && (line_buf[12] == "I") && (line_buf[13] == "L")) begin
            sim_done   <= 1'b1;
            sim_passed <= 1'b0;
          end
        end
        line_len <= 0;
      end else if ((uart_rx_data >= ASCII_PRINT_MIN) && (uart_rx_data <= ASCII_PRINT_MAX)) begin
        if (line_len < LINE_BUF_BYTES) begin
          line_buf[line_len] <= uart_rx_data;
          line_len           <= line_len + 1;
        end
      end
    end
  end

`ifdef ENABLE_OCTRAM_SIM
  // Stream a 32-bit hex .mem file directly into OCTRAM (fast 32 MB axi_ram when FAST_SOC=1,
  // or byte-striped across the 4 APS12808L chip arrays in full SoC mode)
  task preload_octram_hex32;
    input [2047:0] filepath;
    input integer  base_word;
    integer        fd;
    integer        cnt;
    integer        rc;
    reg [31:0]     w;
  begin
    fd = $fopen(filepath, "r");
    if (fd == 0) begin
      $display("[DEMO-TB] ERROR: Failed to open OCTRAM preload file '%0s'", filepath);
      $finish;
    end
    cnt = 0;
    while (!$feof(fd)) begin
      rc = $fscanf(fd, "%h", w);
      if (rc == 1) begin
        if ((base_word + cnt) < OCTRAM_CHIP_BYTES) begin
`ifdef FAST_SOC
          diowas_top_dut.OctalMemoryController_quad_inst.u_fast_ram.mem[base_word + cnt] = w;
`else
          u_octram_chip0.mem[base_word + cnt] = w[7:0];
          u_octram_chip1.mem[base_word + cnt] = w[15:8];
          u_octram_chip2.mem[base_word + cnt] = w[23:16];
          u_octram_chip3.mem[base_word + cnt] = w[31:24];
`endif
        end
        cnt = cnt + 1;
      end
    end
    $fclose(fd);
    $display("[DEMO-TB] OCTRAM preload '%0s' -> 0x%08x (%0d words)",
             filepath, 32'h2000_0000 + (base_word << 2), cnt);
  end
  endtask

  task dump_octram_hex32;
    input [2047:0] filepath;
    input integer  base_word;
    input integer  word_count;
    integer        fd;
    integer        i;
    reg [31:0]     w;
  begin
    fd = $fopen(filepath, "w");
    if (fd == 0) begin
      $display("[DEMO-TB] ERROR: Failed to open OCTRAM dump file '%0s'", filepath);
    end else begin
      for (i = 0; i < word_count; i = i + 1) begin
`ifdef FAST_SOC
        w = diowas_top_dut.OctalMemoryController_quad_inst.u_fast_ram.mem[base_word + i];
`else
        w = {u_octram_chip3.mem[base_word + i], u_octram_chip2.mem[base_word + i],
             u_octram_chip1.mem[base_word + i], u_octram_chip0.mem[base_word + i]};
`endif
        $fwrite(fd, "%08x\n", w);
      end
      $fclose(fd);
      $display("[DEMO-TB] Dumped %0d OCTRAM words to '%0s'", word_count, filepath);
    end
  end
  endtask
`endif

  // Jump halted NEORV32 to entry_pc (via progbuf: csrw dpc, s0; ebreak) and resume
  task jtag_riscv_jump_and_resume;
    input [31:0] entry_pc;
    reg   [31:0] tmp;
  begin
    jtag_dmi_write(DMI_DATA0, entry_pc);
    jtag_dmi_write(DMI_COMMAND, ABSCMD_WRITE_GPR_S0);
    tmp = ABSCS_BUSY_INIT;
    while (tmp[ABSCS_BUSY_BIT] == 1'b1) jtag_dmi_read(DMI_ABSTRACTCS, tmp);

    jtag_dmi_write(DMI_PROGBUF0, RV32_CSRW_DPC_S0);
    jtag_dmi_write(DMI_PROGBUF1, RV32_EBREAK);
    jtag_dmi_write(DMI_COMMAND, ABSCMD_POSTEXEC_ONLY);
    tmp = ABSCS_BUSY_INIT;
    while (tmp[ABSCS_BUSY_BIT] == 1'b1) jtag_dmi_read(DMI_ABSTRACTCS, tmp);
    if (tmp[ABSCS_CMDERR_MSB:ABSCS_CMDERR_LSB] != ABSCS_CMDERR_NONE) begin
      $display("[DEMO-TB] ERROR: JTAG dpc write failed (abstractcs=0x%08x)", tmp);
      $finish;
    end

    jtag_dmi_write(DMI_DMCONTROL, DMCTRL_RESUMEREQ);
    jtag_dmi_read(DMI_DMSTATUS, tmp);
    while (tmp[DMSTAT_ALLRESUMEACK] != 1'b1) jtag_dmi_read(DMI_DMSTATUS, tmp);
    jtag_dmi_write(DMI_DMCONTROL, DMCTRL_DMACTIVE);
  end
  endtask

  // Backdoor SRAM0 preload (32-bit LE hex words) + SRAM1 zero initialization
  reg [31:0]   fw_img [0:SRAM_WORDS-1];
  reg [1023:0] fw_hex_path;
  integer      w_idx;

`ifdef REAL_FABRIC
  reg [7:0]    bs_mem [0:MAX_BITBYTES-1];
  reg [1023:0] bs_hex_path;
  integer      bs_bytes;
  integer      bs_i;
  reg [31:0]   bs_word;
`endif

`ifdef ENABLE_OCTRAM_SIM
  reg [1023:0] octram_dir;
  reg [63:0]   octram_mode;
  reg [2047:0] octram_file;
  reg [2047:0] dump_l9_path;
  reg          has_dump_l9;
`endif

  integer timeout_ms;
  integer wait_step;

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
      timeout_ms = DEFAULT_TIMEOUT_MS;
    end

`ifdef WAVEDUMP
    $dumpfile("build/demo_tb.vcd");
    $dumpvars(0, demo_tb);
`endif

    for (w_idx = 0; w_idx < SRAM_WORDS; w_idx = w_idx + 1) begin
      fw_img[w_idx] = 32'h00000000;
    end
    $display("[DEMO-TB] Loading firmware image '%0s' into SRAM0 (0x0000_0000)...", fw_hex_path);
    $fflush();
    $readmemh(fw_hex_path, fw_img);

    // Backdoor-populate IHP 4096x8 byte-lane SRAM macros (SRAM0 = code, SRAM1 = zeroed data)
    for (w_idx = 0; w_idx < SRAM_WORDS; w_idx = w_idx + 1) begin
      diowas_top_dut.axi_sram0_inst.sram_b0.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][ 7: 0];
      diowas_top_dut.axi_sram0_inst.sram_b1.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][15: 8];
      diowas_top_dut.axi_sram0_inst.sram_b2.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][23:16];
      diowas_top_dut.axi_sram0_inst.sram_b3.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = fw_img[w_idx][31:24];
      diowas_top_dut.axi_sram1_inst.sram_b0.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
      diowas_top_dut.axi_sram1_inst.sram_b1.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
      diowas_top_dut.axi_sram1_inst.sram_b2.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
      diowas_top_dut.axi_sram1_inst.sram_b3.i_SRAM_1P_behavioral_bm_bist.memory[w_idx] = 8'h00;
    end

`ifdef ENABLE_OCTRAM_SIM
    has_dump_l9 = ($value$plusargs("dump_l9_hex=%s", dump_l9_path) != 0);
    if ($value$plusargs("octram_dir=%s", octram_dir) && $value$plusargs("octram_mode=%s", octram_mode)) begin
      if (octram_mode == "yolo") begin
        $sformat(octram_file, "%0s/yolo_l1_in_axi.mem",   octram_dir); preload_octram_hex32(octram_file, YOLO_IN_WORD_BASE);
        $sformat(octram_file, "%0s/yolo_bias_axi.mem",    octram_dir); preload_octram_hex32(octram_file, YOLO_BIAS_WORD_BASE);
        $sformat(octram_file, "%0s/yolo_quant_axi.mem",   octram_dir); preload_octram_hex32(octram_file, YOLO_QUANT_WORD_BASE);
        $sformat(octram_file, "%0s/yolo_lut_axi.mem",     octram_dir); preload_octram_hex32(octram_file, YOLO_LUT_WORD_BASE);
        $sformat(octram_file, "%0s/yolo_weights_axi.mem", octram_dir); preload_octram_hex32(octram_file, YOLO_WEIGHT_WORD_BASE);
      end else if (octram_mode == "llm") begin
        $sformat(octram_file, "%0s/gpt_lut_axi.mem",        octram_dir); preload_octram_hex32(octram_file, LLM_LUT_WORD_BASE);
        $sformat(octram_file, "%0s/gpt_quant_axi.mem",      octram_dir); preload_octram_hex32(octram_file, LLM_QUANT_WORD_BASE);
        $sformat(octram_file, "%0s/gpt_weights_axi.mem",    octram_dir); preload_octram_hex32(octram_file, LLM_WEIGHT_WORD_BASE);
        $sformat(octram_file, "%0s/gpt_embed_axi.mem",      octram_dir); preload_octram_hex32(octram_file, LLM_EMBED_WORD_BASE);
        $sformat(octram_file, "%0s/gpt_cpu_params_axi.mem", octram_dir); preload_octram_hex32(octram_file, LLM_CPUPARAM_WORD_BASE);
        $sformat(octram_file, "%0s/gpt_meta.mem",           octram_dir); preload_octram_hex32(octram_file, LLM_META_WORD_BASE);
        $sformat(octram_file, "%0s/gpt_prompt_axi.mem",     octram_dir); preload_octram_hex32(octram_file, LLM_PROMPT_WORD_BASE);
      end else begin
        $display("[DEMO-TB] ERROR: Unknown +octram_mode='%0s' (expected 'yolo' or 'llm')", octram_mode);
        $finish;
      end
    end
`endif

    #RST_HOLD_NS;
    rstn = 1'b1;
    #POST_RST_SETTLE_NS;

    // Reset JTAG TAP, activate Debug Module via ndmreset, and halt NEORV32
    jtag_tap_reset;
    #JTAG_STEP_SETTLE_NS;
    jtag_riscv_reset;
    #JTAG_STEP_SETTLE_NS;
    jtag_riscv_halt;
    #JTAG_STEP_SETTLE_NS;

`ifdef ENABLE_OCTRAM_SIM
`ifdef FAST_SOC
    $display("[DEMO-TB] FAST_SOC=1: Single-cycle 32 MB AXI4 RAM ready at 0x2000_0000 (skipping 20 ms PSRAM reset).");
    $fflush();
`else
    $display("[DEMO-TB] Waiting for OctalMemoryController_quad hardware init_done (20 ms power-up reset)...");
    $fflush();
    wait (diowas_top_dut.OctalMemoryController_quad_inst.SPI_Controller.init_done == 1'b1);
    $display("[DEMO-TB] OCTRAM init_done asserted at t=%0t.", $time);
    $fflush();
`endif
`endif

`ifdef REAL_FABRIC
    if (!$value$plusargs("bitstream_hex=%s", bs_hex_path)) begin
      $display("[DEMO-TB] ERROR: REAL_FABRIC=1 requires +bitstream_hex=<path_to_bitstream.hex>");
      $finish;
    end
    if (!$value$plusargs("bitstream_bytes=%d", bs_bytes)) begin
      bs_bytes = EXPECTED_BITSTREAM_BYTES;
    end
    if ((bs_bytes <= 0) || (bs_bytes > MAX_BITBYTES) || ((bs_bytes % WORD_BYTES) != 0)) begin
      $display("[DEMO-TB] ERROR: Invalid bitstream_bytes=%0d (max=%0d, must be 4B-aligned)",
               bs_bytes, MAX_BITBYTES);
      $finish;
    end

    for (bs_i = 0; bs_i < MAX_BITBYTES; bs_i = bs_i + 1) begin
      bs_mem[bs_i] = 8'h00;
    end
    $display("[DEMO-TB] REAL_FABRIC=1: Injecting '%0s' (%0d exact bytes / %0d words) into OWAS_Fabric...",
             bs_hex_path, bs_bytes, bs_bytes / WORD_BYTES);
    $fflush();
    $readmemh(bs_hex_path, bs_mem);

    @(negedge clk);
    force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe = 1'b0;
    force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteData   = 32'h00000000;
    repeat (BS_PRE_SETTLE_CYCLES) @(negedge clk);

    for (bs_i = 0; bs_i < bs_bytes; bs_i = bs_i + WORD_BYTES) begin
      bs_word = {bs_mem[bs_i], bs_mem[bs_i+1], bs_mem[bs_i+2], bs_mem[bs_i+3]};
      @(negedge clk);
      while (diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteReady !== 1'b1) begin
        @(negedge clk);
      end
      force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteData   = bs_word;
      force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe = 1'b1;
      @(negedge clk);
      force diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe = 1'b0;
    end

    repeat (BS_POST_SETTLE_CYCLES) @(negedge clk);
    release diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteData;
    release diowas_top_dut.efpga_subsystem_top_inst.fabric_inst.SelfWriteStrobe;
    $display("[DEMO-TB] REAL_FABRIC=1: Bitstream injection complete at t=%0t.", $time);
    $fflush();
`endif

    // Jump NEORV32 directly to SRAM0 (0x0000_0000) and run demo firmware
    $display("[DEMO-TB] Jumping NEORV32 to 0x%08x (UART0 @ %0d baud)...", FW_ENTRY_PC, TB_BAUD_RATE);
    $fflush();
    jtag_riscv_jump_and_resume(FW_ENTRY_PC);

    // Wait for PASS/FAIL banner over UART0
    for (wait_step = 0; (wait_step < (timeout_ms * POLL_STEPS_PER_MS)) && !sim_done; wait_step = wait_step + 1) begin
      #POLL_STEP_NS;
      $fflush();
    end

    #UART_FLUSH_NS;

    if (!sim_done) begin
      $display("\n[DEMO-TB] ERROR: Simulation timed out after %0d ms!", timeout_ms);
      $finish;
    end else if (sim_passed) begin
`ifdef ENABLE_OCTRAM_SIM
      if (has_dump_l9) begin
        dump_octram_hex32(dump_l9_path, YOLO_OUT_B_WORD_BASE, YOLO_L9_OUT_WORDS);
      end
`endif
      $display("\n[DEMO-TB] Simulation successful!");
      $finish;
    end else begin
      $display("\n[DEMO-TB] ERROR: Firmware reported FAIL!");
      $finish;
    end
  end

endmodule
