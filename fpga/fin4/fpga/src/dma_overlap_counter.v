module dma_overlap_counter(
    input         clk,
    input         rst,
    input         arm,
    input         h2c_active,
    input         c2h_active,
    output reg    overlap_seen,
    output reg [15:0] h2c_cycles,
    output reg [15:0] c2h_cycles,
    output reg [15:0] overlap_cycles
);

    // The BAR command decode is registered before it fans out to every
    // counter clear mux.  Software submits DMA only after the ARM MMIO write
    // has completed, so this one-cycle internal delay remains well inside the
    // existing command-to-transfer gap.
    reg arm_q;

    always @(posedge clk or posedge rst) begin
        if (rst)
            arm_q <= 1'b0;
        else
            arm_q <= arm;
    end

    always @(posedge clk or posedge rst) begin
        if (rst || arm_q) begin
            overlap_seen  <= 1'b0;
            h2c_cycles    <= 16'd0;
            c2h_cycles    <= 16'd0;
            overlap_cycles <= 16'd0;
        end else begin
            if (h2c_active && h2c_cycles != 16'hffff)
                h2c_cycles <= h2c_cycles + 1'b1;

            if (c2h_active && c2h_cycles != 16'hffff)
                c2h_cycles <= c2h_cycles + 1'b1;

            if (h2c_active && c2h_active) begin
                overlap_seen <= 1'b1;
                if (overlap_cycles != 16'hffff)
                    overlap_cycles <= overlap_cycles + 1'b1;
            end
        end
    end

endmodule
