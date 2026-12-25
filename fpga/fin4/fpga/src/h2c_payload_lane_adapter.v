`timescale 1ns/1ps

module h2c_payload_lane_adapter(
    input              clk,
    input              rst,
    input              rx_sop,
    input              rx_eop,
    input      [7:0]   rx_valid,
    input      [255:0] rx_data,
    output reg         payload_beat_valid,
    output reg         payload_sop,
    output reg         payload_eop,
    output reg [7:0]   payload_valid,
    output reg [255:0] payload_data,
    output reg [3:0]   payload_word_count,
    output reg         boundary_error
);

    function [31:0] swap32;
        input [31:0] value;
        begin
            swap32 = {value[7:0], value[15:8],
                      value[23:16], value[31:24]};
        end
    endfunction

    wire [31:0] w7 = swap32(rx_data[255:224]);
    wire [31:0] w6 = swap32(rx_data[223:192]);
    wire [31:0] w5 = swap32(rx_data[191:160]);
    wire [31:0] w4 = swap32(rx_data[159:128]);
    wire [31:0] w3 = swap32(rx_data[127:96]);
    wire [31:0] w2 = swap32(rx_data[95:64]);
    wire [31:0] w1 = swap32(rx_data[63:32]);
    wire [31:0] w0 = swap32(rx_data[31:0]);

    /* Board-qualified encrypted-boundary rule: one standard PCIe header
     * DWORD has already been consumed at this observation point. */
    wire [3:0] visible_header_words =
        rx_sop ? (w7[29] ? 4'd3 : 4'd2) : 4'd0;

    wire p7 = rx_valid[7] && (visible_header_words == 0);
    wire p6 = rx_valid[6] && (visible_header_words <= 1);
    wire p5 = rx_valid[5] && (visible_header_words <= 2);
    wire p4 = rx_valid[4] && (visible_header_words <= 3);
    wire p3 = rx_valid[3] && (visible_header_words <= 4);
    wire p2 = rx_valid[2] && (visible_header_words <= 5);
    wire p1 = rx_valid[1] && (visible_header_words <= 6);
    wire p0 = rx_valid[0] && (visible_header_words <= 7);

    wire [7:0] payload_mask_in = {p7, p6, p5, p4, p3, p2, p1, p0};
    wire [3:0] payload_count_in =
        p7 + p6 + p5 + p4 + p3 + p2 + p1 + p0;
    wire payload_present_in = (payload_count_in != 0);

    reg pending_payload_sop;

    always @(posedge clk or posedge rst) begin
        if (rst) begin
            payload_beat_valid <= 1'b0;
            payload_sop <= 1'b0;
            payload_eop <= 1'b0;
            payload_valid <= 8'b0;
            payload_data <= 256'b0;
            payload_word_count <= 4'b0;
            boundary_error <= 1'b0;
            pending_payload_sop <= 1'b0;
        end else begin
            payload_beat_valid <= payload_present_in;
            payload_sop <= payload_present_in &&
                           (rx_sop || pending_payload_sop);
            payload_eop <= payload_present_in && rx_eop;
            payload_valid <= payload_mask_in;
            payload_data <= {w7, w6, w5, w4, w3, w2, w1, w0};
            payload_word_count <= payload_count_in;

            if (rx_sop && !payload_present_in)
                pending_payload_sop <= 1'b1;
            else if (payload_present_in)
                pending_payload_sop <= 1'b0;

            if (rx_eop && !payload_present_in)
                boundary_error <= 1'b1;
        end
    end

endmodule
