// seg_driver.v
// 8-Digit 7-Segment Display Dynamic Scanning Driver
// Author: Gemini AI for Orange Pi MSOC project
// Clock: Assumes a ~100MHz input clock (div_clk from top.v)

module seg_driver (
    input             clk,          // Input clock
    input             rst_n,        // Active-low asynchronous reset
    input      [31:0] data_in,      // 32-bit data to be displayed in hex
    output reg [7:0]  seg_pins,     // Segment outputs (a-g, dp), active-low
    output reg [3:0]  sel1_pins,    // Digit select for digits 3-0, active-low
    output reg [3:0]  sel2_pins     // Digit select for digits 7-4, active-low
);

    // -- Clock Divider for Scanning Frequency --
    // To avoid flickering, we need a scanning frequency > 100Hz.
    // Let's target ~1kHz per digit, so total refresh rate is ~125Hz.
    // For a 100MHz input clock (div_clk), we need to count to 100,000.
    reg [16:0] clk_div_cnt = 0;
    wire scan_clk_tick;
    parameter CLK_DIV_MAX = 17'd100000; 

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            clk_div_cnt <= 0;
        else if (clk_div_cnt >= CLK_DIV_MAX - 1)
            clk_div_cnt <= 0;
        else
            clk_div_cnt <= clk_div_cnt + 1;
    end
    assign scan_clk_tick = (clk_div_cnt == 0);

    // -- Digit Selection Counter --
    // This 3-bit counter cycles from 0 to 7, selecting one digit at each scan tick.
    reg [2:0] digit_sel_cnt = 0;
    always @(posedge clk or negedge rst_n) begin
        if (!rst_n)
            digit_sel_cnt <= 0;
        else if (scan_clk_tick) // Only update on our slower scan clock
            digit_sel_cnt <= digit_sel_cnt + 1;
    end

    // -- Data MUX --
    // Selects the 4-bit "nibble" corresponding to the currently active digit.
    wire [3:0] current_nibble;
    assign current_nibble = data_in >> (digit_sel_cnt * 4);

    // -- HEX to 7-Segment Decoder --
    // Combinational logic that converts a 4-bit nibble to 7-segment display patterns.
    // The output is active-low (a '0' lights up the segment).
    // seg_pins maps to {dp, g, f, e, d, c, b, a} to match the schematic's DP[7:0]
    always @(*) begin
        case (current_nibble)
            4'h0: seg_pins = 8'b11000000; // "0"
            4'h1: seg_pins = 8'b11111001; // "1"
            4'h2: seg_pins = 8'b10100100; // "2"
            4'h3: seg_pins = 8'b10110000; // "3"
            4'h4: seg_pins = 8'b10011001; // "4"
            4'h5: seg_pins = 8'b10010010; // "5"
            4'h6: seg_pins = 8'b10000010; // "6"
            4'h7: seg_pins = 8'b11111000; // "7"
            4'h8: seg_pins = 8'b10000000; // "8"
            4'h9: seg_pins = 8'b10010000; // "9"
            4'hA: seg_pins = 8'b10001000; // "A"
            4'hB: seg_pins = 8'b10000011; // "b"
            4'hC: seg_pins = 8'b11000110; // "C"
            4'hD: seg_pins = 8'b10100001; // "d"
            4'hE: seg_pins = 8'b10000110; // "E"
            4'hF: seg_pins = 8'b10001110; // "F"
            default: seg_pins = 8'b11111111; // Off
        endcase
    end
    
    // -- Digit Select Decoder --
    // Activates one of the 8 digit select lines based on the counter.
    // The output is active-low (a '0' selects the digit).
    always @(*) begin
        case (digit_sel_cnt)
            // SEL_1 controls digits 3, 2, 1, 0 (right to left)
            3'd0: begin sel1_pins = 4'b0001; sel2_pins = 4'b0000; end // Digit 0
            3'd1: begin sel1_pins = 4'b0010; sel2_pins = 4'b0000; end // Digit 1
            3'd2: begin sel1_pins = 4'b0100; sel2_pins = 4'b0000; end // Digit 2
            3'd3: begin sel1_pins = 4'b1000; sel2_pins = 4'b0000; end // Digit 3
            // SEL_2 controls digits 7, 6, 5, 4 (right to left)
            3'd4: begin sel1_pins = 4'b0000; sel2_pins = 4'b0001; end // Digit 4
            3'd5: begin sel1_pins = 4'b0000; sel2_pins = 4'b0010; end // Digit 5
            3'd6: begin sel1_pins = 4'b0000; sel2_pins = 4'b0100; end // Digit 6
            3'd7: begin sel1_pins = 4'b0000; sel2_pins = 4'b1000; end // Digit 7
            default: begin sel1_pins = 4'b0000; sel2_pins = 4'b0000; end // All off
        endcase
    end

endmodule