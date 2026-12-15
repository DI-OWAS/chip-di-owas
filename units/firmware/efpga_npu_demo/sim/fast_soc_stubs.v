// DI-OWAS Fast Simulation Peripheral Stubs (FAST_SOC=1)
//
// Drop-in link-time replacements for the 4 unrelated partner peripherals
// (`BHsensorIF_top`, `dc_cam_if_top`, `cryptoCore`, `spiram_controller_axi`) and
// `OctalMemoryController_quad` so the unmodified `units/top/src/rtl/diowas_top.v`
// can run eFPGA NPU bare-metal software simulations without elaborating idle
// peripherals or waiting on the 20 ms Octal DDR PSRAM power-up sequence.
//
// When ENABLE_OCTRAM_SIM is defined (yolo_full / llm_full), the stub
// `OctalMemoryController_quad` instantiates a single-cycle 32 MB `axi_ram`
// (`u_fast_ram`, ADDR_WIDTH=25) at 0x2000_0000; otherwise (SRAM-only flex / xfmr),
// it ties the AXI4 slave interface idle to avoid allocating 32 MB of host memory.

`timescale 1 ns/100 ps

// -----------------------------------------------------------------------------
// Idle Stub: BHsensorIF_top
// -----------------------------------------------------------------------------
module BHsensorIF_top (
  input  wire        i_clk,
  input  wire        i_rst_n,
  input  wire [1:0]  i_rxd,
  output wire        o_cts,
  output wire        o_irq_state,
  input  wire        i_irq_clr,
  input  wire [31:0] s_axil_awaddr_i,
  input  wire        s_axil_awvalid_i,
  output wire        s_axil_awready_o,
  input  wire [31:0] s_axil_wdata_i,
  input  wire [3:0]  s_axil_wstrb_i,
  input  wire        s_axil_wvalid_i,
  output wire        s_axil_wready_o,
  output wire [1:0]  s_axil_bresp_o,
  output wire        s_axil_bvalid_o,
  input  wire        s_axil_bready_i,
  input  wire [31:0] s_axil_araddr_i,
  input  wire        s_axil_arvalid_i,
  output wire        s_axil_arready_o,
  output wire [31:0] s_axil_rdata_o,
  output wire [1:0]  s_axil_rresp_o,
  output wire        s_axil_rvalid_o,
  input  wire        s_axil_rready_i,
  output wire [31:0] m_axi_awaddr_o,
  output wire [7:0]  m_axi_awlen_o,
  output wire [2:0]  m_axi_awsize_o,
  output wire [1:0]  m_axi_awburst_o,
  output wire        m_axi_awvalid_o,
  input  wire        m_axi_awready_i,
  output wire [31:0] m_axi_wdata_o,
  output wire [3:0]  m_axi_wstrb_o,
  output wire        m_axi_wlast_o,
  output wire        m_axi_wvalid_o,
  input  wire        m_axi_wready_i,
  input  wire        m_axi_bid_i,
  input  wire [1:0]  m_axi_bresp_i,
  input  wire        m_axi_bvalid_i,
  output wire        m_axi_bready_o
);
  assign o_cts            = 1'b1;
  assign o_irq_state      = 1'b0;
  assign s_axil_awready_o = 1'b0;
  assign s_axil_wready_o  = 1'b0;
  assign s_axil_bresp_o   = 2'b00;
  assign s_axil_bvalid_o  = 1'b0;
  assign s_axil_arready_o = 1'b0;
  assign s_axil_rdata_o   = 32'd0;
  assign s_axil_rresp_o   = 2'b00;
  assign s_axil_rvalid_o  = 1'b0;
  assign m_axi_awaddr_o   = 32'd0;
  assign m_axi_awlen_o    = 8'd0;
  assign m_axi_awsize_o   = 3'd2;
  assign m_axi_awburst_o  = 2'b01;
  assign m_axi_awvalid_o  = 1'b0;
  assign m_axi_wdata_o    = 32'd0;
  assign m_axi_wstrb_o    = 4'd0;
  assign m_axi_wlast_o    = 1'b0;
  assign m_axi_wvalid_o   = 1'b0;
  assign m_axi_bready_o   = 1'b1;
endmodule

// -----------------------------------------------------------------------------
// Idle Stub: dc_cam_if_top
// -----------------------------------------------------------------------------
module dc_cam_if_top (
  input  wire        i_rstn_core,
  input  wire        i_clk_core,
  output wire [7:0]  o_interrupt_flag,
  input  wire [7:0]  i_interrupt_clear,
  input  wire        i_cam_pixel_clk,
  input  wire        i_cam_line_valid,
  input  wire        i_cam_frame_valid,
  input  wire [11:0] i_cam_pixel_data,
  output wire        o_cam_output_enable,
  output wire        o_cam_standby,
  output wire        o_cam_reset,
  output wire [15:0] o_doutif_data,
  output wire        o_doutif_valid,
  output wire        o_doutif_first,
  output wire        o_doutif_clk,
  input  wire [19:0] s00_axi_awaddr,
  input  wire [2:0]  s00_axi_awprot,
  input  wire        s00_axi_awvalid,
  output wire        s00_axi_awready,
  input  wire [31:0] s00_axi_wdata,
  input  wire [3:0]  s00_axi_wstrb,
  input  wire        s00_axi_wvalid,
  output wire        s00_axi_wready,
  output wire [1:0]  s00_axi_bresp,
  output wire        s00_axi_bvalid,
  input  wire        s00_axi_bready,
  input  wire [19:0] s00_axi_araddr,
  input  wire [2:0]  s00_axi_arprot,
  input  wire        s00_axi_arvalid,
  output wire        s00_axi_arready,
  output wire [31:0] s00_axi_rdata,
  output wire [1:0]  s00_axi_rresp,
  output wire        s00_axi_rvalid,
  input  wire        s00_axi_rready,
  output wire        m00_axi_tx_done,
  output wire        m00_axi_error,
  input  wire        m00_axi_aclk,
  input  wire        m00_axi_aresetn,
  output wire        m00_axi_awid,
  output wire [31:0] m00_axi_awaddr,
  output wire [7:0]  m00_axi_awlen,
  output wire [2:0]  m00_axi_awsize,
  output wire [1:0]  m00_axi_awburst,
  output wire        m00_axi_awlock,
  output wire [3:0]  m00_axi_awcache,
  output wire [2:0]  m00_axi_awprot,
  output wire [3:0]  m00_axi_awqos,
  output wire        m00_axi_awvalid,
  input  wire        m00_axi_awready,
  output wire [31:0] m00_axi_wdata,
  output wire [3:0]  m00_axi_wstrb,
  output wire        m00_axi_wlast,
  output wire        m00_axi_wvalid,
  input  wire        m00_axi_wready,
  input  wire        m00_axi_bid,
  input  wire [1:0]  m00_axi_bresp,
  input  wire        m00_axi_bvalid,
  output wire        m00_axi_bready,
  output wire        m00_axi_arid,
  output wire [31:0] m00_axi_araddr,
  output wire [7:0]  m00_axi_arlen,
  output wire [2:0]  m00_axi_arsize,
  output wire [1:0]  m00_axi_arburst,
  output wire        m00_axi_arlock,
  output wire [3:0]  m00_axi_arcache,
  output wire [2:0]  m00_axi_arprot,
  output wire [3:0]  m00_axi_arqos,
  output wire        m00_axi_arvalid,
  input  wire        m00_axi_arready,
  input  wire        m00_axi_rid,
  input  wire [31:0] m00_axi_rdata,
  input  wire [1:0]  m00_axi_rresp,
  input  wire        m00_axi_rlast,
  input  wire        m00_axi_rvalid,
  output wire        m00_axi_rready
);
  assign o_interrupt_flag    = 8'd0;
  assign o_cam_output_enable = 1'b0;
  assign o_cam_standby       = 1'b0;
  assign o_cam_reset         = 1'b0;
  assign o_doutif_data       = 16'd0;
  assign o_doutif_valid      = 1'b0;
  assign o_doutif_first      = 1'b0;
  assign o_doutif_clk        = 1'b0;
  assign s00_axi_awready     = 1'b0;
  assign s00_axi_wready      = 1'b0;
  assign s00_axi_bresp       = 2'b00;
  assign s00_axi_bvalid      = 1'b0;
  assign s00_axi_arready     = 1'b0;
  assign s00_axi_rdata       = 32'd0;
  assign s00_axi_rresp       = 2'b00;
  assign s00_axi_rvalid      = 1'b0;
  assign m00_axi_tx_done     = 1'b0;
  assign m00_axi_error       = 1'b0;
  assign m00_axi_awid        = 1'b0;
  assign m00_axi_awaddr      = 32'd0;
  assign m00_axi_awlen       = 8'd0;
  assign m00_axi_awsize      = 3'd2;
  assign m00_axi_awburst     = 2'b01;
  assign m00_axi_awlock      = 1'b0;
  assign m00_axi_awcache     = 4'd0;
  assign m00_axi_awprot      = 3'd0;
  assign m00_axi_awqos       = 4'd0;
  assign m00_axi_awvalid     = 1'b0;
  assign m00_axi_wdata       = 32'd0;
  assign m00_axi_wstrb       = 4'd0;
  assign m00_axi_wlast       = 1'b0;
  assign m00_axi_wvalid      = 1'b0;
  assign m00_axi_bready      = 1'b1;
  assign m00_axi_arid        = 1'b0;
  assign m00_axi_araddr      = 32'd0;
  assign m00_axi_arlen       = 8'd0;
  assign m00_axi_arsize      = 3'd2;
  assign m00_axi_arburst     = 2'b01;
  assign m00_axi_arlock      = 1'b0;
  assign m00_axi_arcache     = 4'd0;
  assign m00_axi_arprot      = 3'd0;
  assign m00_axi_arqos       = 4'd0;
  assign m00_axi_arvalid     = 1'b0;
  assign m00_axi_rready      = 1'b1;
endmodule

// -----------------------------------------------------------------------------
// Idle Stub: cryptoCore
// -----------------------------------------------------------------------------
module cryptoCore #(
  parameter AXI_DATA_WIDTH = 32,
  parameter AXI_ADDR_WIDTH = 32,
  parameter AXI_STRB_WIDTH = 4,
  parameter AXI_ID_WIDTH   = 8,
  parameter LEN_WIDTH      = 20
) (
  input  wire                      clk,
  input  wire                      rst,
  input  wire [7:0]                s_axil_awaddr,
  input  wire [2:0]                s_axil_awprot,
  input  wire                      s_axil_awvalid,
  output wire                      s_axil_awready,
  input  wire [AXI_DATA_WIDTH-1:0] s_axil_wdata,
  input  wire [AXI_STRB_WIDTH-1:0] s_axil_wstrb,
  input  wire                      s_axil_wvalid,
  output wire                      s_axil_wready,
  output wire [1:0]                s_axil_bresp,
  output wire                      s_axil_bvalid,
  input  wire                      s_axil_bready,
  input  wire [7:0]                s_axil_araddr,
  input  wire [2:0]                s_axil_arprot,
  input  wire                      s_axil_arvalid,
  output wire                      s_axil_arready,
  output wire [AXI_DATA_WIDTH-1:0] s_axil_rdata,
  output wire [1:0]                s_axil_rresp,
  output wire                      s_axil_rvalid,
  input  wire                      s_axil_rready,
  output wire [AXI_ID_WIDTH-1:0]   m_axi_awid,
  output wire [AXI_ADDR_WIDTH-1:0] m_axi_awaddr,
  output wire [7:0]                m_axi_awlen,
  output wire [2:0]                m_axi_awsize,
  output wire [1:0]                m_axi_awburst,
  output wire                      m_axi_awlock,
  output wire [3:0]                m_axi_awcache,
  output wire [2:0]                m_axi_awprot,
  output wire                      m_axi_awvalid,
  input  wire                      m_axi_awready,
  output wire [AXI_DATA_WIDTH-1:0] m_axi_wdata,
  output wire [AXI_STRB_WIDTH-1:0] m_axi_wstrb,
  output wire                      m_axi_wlast,
  output wire                      m_axi_wvalid,
  input  wire                      m_axi_wready,
  input  wire [AXI_ID_WIDTH-1:0]   m_axi_bid,
  input  wire [1:0]                m_axi_bresp,
  input  wire                      m_axi_bvalid,
  output wire                      m_axi_bready,
  output wire [AXI_ID_WIDTH-1:0]   m_axi_arid,
  output wire [AXI_ADDR_WIDTH-1:0] m_axi_araddr,
  output wire [7:0]                m_axi_arlen,
  output wire [2:0]                m_axi_arsize,
  output wire [1:0]                m_axi_arburst,
  output wire                      m_axi_arlock,
  output wire [3:0]                m_axi_arcache,
  output wire [2:0]                m_axi_arprot,
  output wire                      m_axi_arvalid,
  input  wire                      m_axi_arready,
  input  wire [AXI_ID_WIDTH-1:0]   m_axi_rid,
  input  wire [AXI_DATA_WIDTH-1:0] m_axi_rdata,
  input  wire [1:0]                m_axi_rresp,
  input  wire                      m_axi_rlast,
  input  wire                      m_axi_rvalid,
  output wire                      m_axi_rready
);
  assign s_axil_awready = 1'b0;
  assign s_axil_wready  = 1'b0;
  assign s_axil_bresp   = 2'b00;
  assign s_axil_bvalid  = 1'b0;
  assign s_axil_arready = 1'b0;
  assign s_axil_rdata   = {AXI_DATA_WIDTH{1'b0}};
  assign s_axil_rresp   = 2'b00;
  assign s_axil_rvalid  = 1'b0;
  assign m_axi_awid     = {AXI_ID_WIDTH{1'b0}};
  assign m_axi_awaddr   = {AXI_ADDR_WIDTH{1'b0}};
  assign m_axi_awlen    = 8'd0;
  assign m_axi_awsize   = 3'd2;
  assign m_axi_awburst  = 2'b01;
  assign m_axi_awlock   = 1'b0;
  assign m_axi_awcache  = 4'd0;
  assign m_axi_awprot   = 3'd0;
  assign m_axi_awvalid  = 1'b0;
  assign m_axi_wdata    = {AXI_DATA_WIDTH{1'b0}};
  assign m_axi_wstrb    = {AXI_STRB_WIDTH{1'b0}};
  assign m_axi_wlast    = 1'b0;
  assign m_axi_wvalid   = 1'b0;
  assign m_axi_bready   = 1'b1;
  assign m_axi_arid     = {AXI_ID_WIDTH{1'b0}};
  assign m_axi_araddr   = {AXI_ADDR_WIDTH{1'b0}};
  assign m_axi_arlen    = 8'd0;
  assign m_axi_arsize   = 3'd2;
  assign m_axi_arburst  = 2'b01;
  assign m_axi_arlock   = 1'b0;
  assign m_axi_arcache  = 4'd0;
  assign m_axi_arprot   = 3'd0;
  assign m_axi_arvalid  = 1'b0;
  assign m_axi_rready   = 1'b1;
endmodule

// -----------------------------------------------------------------------------
// Idle Stub: spiram_controller_axi
// -----------------------------------------------------------------------------
module spiram_controller_axi (
  input  wire        resetn,
  input  wire        clk,
  input  wire [31:0] s0_axi_awaddr,
  input  wire [2:0]  s0_axi_awprot,
  input  wire        s0_axi_awvalid,
  output wire        s0_axi_awready,
  input  wire [31:0] s0_axi_wdata,
  input  wire [3:0]  s0_axi_wstrb,
  input  wire        s0_axi_wvalid,
  output wire        s0_axi_wready,
  input  wire [31:0] s0_axi_araddr,
  input  wire [2:0]  s0_axi_arprot,
  input  wire        s0_axi_arvalid,
  output wire        s0_axi_arready,
  output wire [31:0] s0_axi_rdata,
  output wire [1:0]  s0_axi_rresp,
  output wire        s0_axi_rvalid,
  input  wire        s0_axi_rready,
  output wire [1:0]  s0_axi_bresp,
  output wire        s0_axi_bvalid,
  input  wire        s0_axi_bready,
  input  wire [31:0] s1_axi_awaddr,
  input  wire [2:0]  s1_axi_awprot,
  input  wire        s1_axi_awvalid,
  output wire        s1_axi_awready,
  input  wire [31:0] s1_axi_wdata,
  input  wire [3:0]  s1_axi_wstrb,
  input  wire        s1_axi_wvalid,
  output wire        s1_axi_wready,
  input  wire [31:0] s1_axi_araddr,
  input  wire [2:0]  s1_axi_arprot,
  input  wire        s1_axi_arvalid,
  output wire        s1_axi_arready,
  output wire [31:0] s1_axi_rdata,
  output wire [1:0]  s1_axi_rresp,
  output wire        s1_axi_rvalid,
  input  wire        s1_axi_rready,
  output wire [1:0]  s1_axi_bresp,
  output wire        s1_axi_bvalid,
  input  wire        s1_axi_bready,
  output wire        spi_clk_o,
  output wire [1:0]  spi_csn_o,
  input  wire        spi_di_i,
  output wire        spi_do_o
);
  assign s0_axi_awready = 1'b0;
  assign s0_axi_wready  = 1'b0;
  assign s0_axi_arready = 1'b0;
  assign s0_axi_rdata   = 32'd0;
  assign s0_axi_rresp   = 2'b00;
  assign s0_axi_rvalid  = 1'b0;
  assign s0_axi_bresp   = 2'b00;
  assign s0_axi_bvalid  = 1'b0;
  assign s1_axi_awready = 1'b0;
  assign s1_axi_wready  = 1'b0;
  assign s1_axi_arready = 1'b0;
  assign s1_axi_rdata   = 32'd0;
  assign s1_axi_rresp   = 2'b00;
  assign s1_axi_rvalid  = 1'b0;
  assign s1_axi_bresp   = 2'b00;
  assign s1_axi_bvalid  = 1'b0;
  assign spi_clk_o      = 1'b0;
  assign spi_csn_o      = 2'b11;
  assign spi_do_o       = 1'b0;
endmodule

// -----------------------------------------------------------------------------
// Fast Behavioral Replacement: OctalMemoryController_quad
// -----------------------------------------------------------------------------
module OctalMemoryController_quad #(
  parameter ADDR_WIDTH  = 32,
  parameter DATA_WIDTH  = 32,
  parameter STRB_WIDTH  = 4,
  parameter ID_WIDTH    = 8,
  parameter CHIP_TYPE   = 2,
  parameter CLK_FREQ_HZ = 50_000_000
) (
  input  wire                  clk,
  input  wire                  rstn,
  output wire [3:0]            o_spi_bus_clock,
  output wire [3:0]            o_spi_chip_select_neg,
  output wire                  o_spi_reset_neg,
  input  wire [3:0]            i_data_strobe,
  output wire [3:0]            o_data_strobe,
  output wire [3:0]            o_data_strobe_output_enable,
  input  wire [31:0]           i_data,
  output wire [31:0]           o_data,
  output wire [3:0]            o_data_output_enable,
  input  wire [ID_WIDTH-1:0]   s_axi_awid,
  input  wire [ADDR_WIDTH-1:0] s_axi_awaddr,
  input  wire [7:0]            s_axi_awlen,
  input  wire [2:0]            s_axi_awsize,
  input  wire [1:0]            s_axi_awburst,
  input  wire                  s_axi_awlock,
  input  wire [3:0]            s_axi_awcache,
  input  wire [2:0]            s_axi_awprot,
  input  wire                  s_axi_awvalid,
  output wire                  s_axi_awready,
  input  wire [DATA_WIDTH-1:0] s_axi_wdata,
  input  wire [STRB_WIDTH-1:0] s_axi_wstrb,
  input  wire                  s_axi_wlast,
  input  wire                  s_axi_wvalid,
  output wire                  s_axi_wready,
  output wire [ID_WIDTH-1:0]   s_axi_bid,
  output wire [1:0]            s_axi_bresp,
  output wire                  s_axi_bvalid,
  input  wire                  s_axi_bready,
  input  wire [ID_WIDTH-1:0]   s_axi_arid,
  input  wire [ADDR_WIDTH-1:0] s_axi_araddr,
  input  wire [7:0]            s_axi_arlen,
  input  wire [2:0]            s_axi_arsize,
  input  wire [1:0]            s_axi_arburst,
  input  wire                  s_axi_arlock,
  input  wire [3:0]            s_axi_arcache,
  input  wire [2:0]            s_axi_arprot,
  input  wire                  s_axi_arvalid,
  output wire                  s_axi_arready,
  output wire [ID_WIDTH-1:0]   s_axi_rid,
  output wire [DATA_WIDTH-1:0] s_axi_rdata,
  output wire [1:0]            s_axi_rresp,
  output wire                  s_axi_rlast,
  output wire                  s_axi_rvalid,
  input  wire                  s_axi_rready
);
  localparam integer FAST_OCTRAM_ADDR_WIDTH = 25; // 32 MB window matching 4 x 8 MB APS12808L

  assign o_spi_bus_clock             = 4'b0000;
  assign o_spi_chip_select_neg       = 4'b1111;
  assign o_spi_reset_neg             = 1'b1;
  assign o_data_strobe               = 4'b0000;
  assign o_data_strobe_output_enable = 4'b0000;
  assign o_data                      = 32'd0;
  assign o_data_output_enable        = 4'b0000;

`ifdef ENABLE_OCTRAM_SIM
  axi_ram #(
    .DATA_WIDTH      (DATA_WIDTH),
    .ADDR_WIDTH      (FAST_OCTRAM_ADDR_WIDTH),
    .STRB_WIDTH      (STRB_WIDTH),
    .ID_WIDTH        (ID_WIDTH),
    .PIPELINE_OUTPUT (1)
  ) u_fast_ram (
    .clk           (clk),
    .rst           (~rstn),
    .s_axi_awid    (s_axi_awid),
    .s_axi_awaddr  (s_axi_awaddr[FAST_OCTRAM_ADDR_WIDTH-1:0]),
    .s_axi_awlen   (s_axi_awlen),
    .s_axi_awsize  (s_axi_awsize),
    .s_axi_awburst (s_axi_awburst),
    .s_axi_awlock  (s_axi_awlock),
    .s_axi_awcache (s_axi_awcache),
    .s_axi_awprot  (s_axi_awprot),
    .s_axi_awvalid (s_axi_awvalid),
    .s_axi_awready (s_axi_awready),
    .s_axi_wdata   (s_axi_wdata),
    .s_axi_wstrb   (s_axi_wstrb),
    .s_axi_wlast   (s_axi_wlast),
    .s_axi_wvalid  (s_axi_wvalid),
    .s_axi_wready  (s_axi_wready),
    .s_axi_bid     (s_axi_bid),
    .s_axi_bresp   (s_axi_bresp),
    .s_axi_bvalid  (s_axi_bvalid),
    .s_axi_bready  (s_axi_bready),
    .s_axi_arid    (s_axi_arid),
    .s_axi_araddr  (s_axi_araddr[FAST_OCTRAM_ADDR_WIDTH-1:0]),
    .s_axi_arlen   (s_axi_arlen),
    .s_axi_arsize  (s_axi_arsize),
    .s_axi_arburst (s_axi_arburst),
    .s_axi_arlock  (s_axi_arlock),
    .s_axi_arcache (s_axi_arcache),
    .s_axi_arprot  (s_axi_arprot),
    .s_axi_arvalid (s_axi_arvalid),
    .s_axi_arready (s_axi_arready),
    .s_axi_rid     (s_axi_rid),
    .s_axi_rdata   (s_axi_rdata),
    .s_axi_rresp   (s_axi_rresp),
    .s_axi_rlast   (s_axi_rlast),
    .s_axi_rvalid  (s_axi_rvalid),
    .s_axi_rready  (s_axi_rready)
  );
`else
  assign s_axi_awready = 1'b0;
  assign s_axi_wready  = 1'b0;
  assign s_axi_bid     = {ID_WIDTH{1'b0}};
  assign s_axi_bresp   = 2'b00;
  assign s_axi_bvalid  = 1'b0;
  assign s_axi_arready = 1'b0;
  assign s_axi_rid     = {ID_WIDTH{1'b0}};
  assign s_axi_rdata   = {DATA_WIDTH{1'b0}};
  assign s_axi_rresp   = 2'b00;
  assign s_axi_rlast   = 1'b0;
  assign s_axi_rvalid  = 1'b0;
`endif
endmodule
