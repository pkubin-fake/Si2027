`timescale 1ns/1ps
// OSD16: one 128-beat scene in, one 128-beat sparse bitmap out.
// One outstanding frame. Header and trailer echo a unique sequence.
module user_data_processor(input clk,input rst,input [255:0] rx_data,input rx_valid,
 output reg [255:0] tx_data,output reg tx_valid);
localparam RX=0,FETCH=1,DECODE=2,MUL=3,SUM=4,STORE=5,CLIP=6,
 INIT=7,DIV=8,POS=9,SEND=10,GAP=11,PREP=12,SCALE=13,DIV_STORE=14,LOAD_MUL=15,BUFFER=16;
reg signed [34:0] xxq,yyq;
reg behind,left_right,top_bottom;
reg [255:0] prefetched;
reg [44:0] xval,yval,y0,y1;
reg [45:0] difference;
reg signed [15:0] ai,bi,ci;
reg [4:0] state;
reg [255:0] ram[0:127],rec;
reg [6:0] wr,idx;
reg [31:0] seq;
reg [15:0] count;
reg good;
reg signed [15:0] a[0:2],b[0:2],c[0:2];
reg signed [31:0] t[0:2];
reg signed [31:0] p,q,r,offset;
reg signed [32:0] pq,ro;
reg signed [33:0] v[0:2];
reg [1:0] row;
reg [44:0] remn,den;
reg [10:0] quotient;
reg [3:0] step;
reg axis;
reg [15:0] sx,sy;
reg [255:0] payload;
reg [2:0] pause_count;
wire signed [34:0] xx=$signed(v[2])+$signed(v[0]);
wire signed [34:0] yy=$signed(v[2])-$signed(v[1]);
wire [44:0] xd={{10{1'b0}},xx};
wire [44:0] yd={{10{1'b0}},yy};
wire [44:0] depth={11'b0,v[2]};
// FIN4: records 4..22. 104 pairs of 128-bit occupancy scanlines.
// The FPGA alone validates the target category, team, life, camera and
// placement; the return carries a one-texel inner contour, never the fill.
reg [7:0] team;
reg [127:0] prev;
reg [255:0] next_pair;
reg visible;
wire [127:0] lo=rec[127:0],hi=rec[255:128];
wire [127:0] below=idx==126 ? 128'b0 : next_pair[127:0];
wire [127:0] top_edge=lo & ~(prev & hi & (lo<<1) & (lo>>1));
wire [127:0] bottom_edge=hi & ~(lo & below & (hi<<1) & (hi>>1));
always @(posedge clk) next_pair<=ram[idx+7'd1];
always @(posedge clk) begin
 tx_valid<=0;
 if(rst) begin state<=RX;wr<=0;idx<=0;good<=0;tx_data<=0; end
 else case(state)
 RX: if(rx_valid)begin
   ram[wr]<=rx_data;
   if(wr==0) begin
     team<=rx_data[199:192];visible<=0;prev<=0;seq<=rx_data[95:64];count<=rx_data[111:96];
     good<=rx_data[31:0]==32'h4f454d44 && rx_data[63:32]==1 &&
           rx_data[95:64]!=0 && rx_data[159:128]==0 && rx_data[127:96]<=19 && rx_data[191:160]==32'h344e4946;
   end
   wr<=wr+1'b1;
   if(wr==127)begin idx<=0;state<=FETCH;end
 end
 FETCH:begin prefetched<=ram[idx];payload<=0;state<=BUFFER;end
 BUFFER:begin rec<=prefetched;state<=DECODE;end
 DECODE:begin
   state<=SEND;
   if(!good) payload<=0;
   else if(idx==0)payload<={192'd0,seq,32'h34474445};
   else if(idx<4)begin
     a[idx-1]<=rec[15:0];b[idx-1]<=rec[31:16];c[idx-1]<=rec[47:32];t[idx-1]<=rec[95:64];
   end
   else if(idx==127) payload<={192'd0,seq,32'h34444e45};
   else if(idx>=23)begin
     prev<=hi;
     if(visible)payload<={bottom_edge,top_edge};
   end
   else if(idx<4+count && (rec[7:0]==1 || rec[7:0]==2) &&
           rec[15:8]!=0 && !rec[16] && !rec[17] && rec[119:112]<3 && (team==0 || team!=rec[127:120])) begin row<=0;state<=LOAD_MUL;end
 end
 LOAD_MUL:begin
   ai<=a[row];bi<=b[row];ci<=c[row];offset<=t[row];state<=MUL;
 end
 MUL:begin
   p<=$signed(rec[79:64])*ai;q<=$signed(rec[95:80])*bi;
   r<=$signed(rec[111:96])*ci;state<=SUM;
 end
 SUM:begin pq<=$signed(p)+$signed(q);ro<=$signed(r)+$signed(offset);state<=STORE;end
 STORE:begin
   v[row]<=$signed(pq)+$signed(ro);
   if(row==2)state<=CLIP;else begin row<=row+1'b1;state<=LOAD_MUL;end
 end
 CLIP:begin
   axis<=0;xxq<=xx;yyq<=yy;behind<=$signed(v[2])<15729;state<=PREP;
 end
 PREP:begin
   left_right<=xxq<0 || $unsigned(xxq)>=(depth<<1);
   top_bottom<=yyq<0 || $unsigned(yyq)>=(depth<<1);
   state<=SCALE;
   xval<=({10'b0,xxq}<<9)+({10'b0,xxq}<<7);
   y0<=({10'b0,yyq}<<8)+({10'b0,yyq}<<6);
   y1<=({10'b0,yyq}<<5)+({10'b0,yyq}<<3);
 end
 SCALE:begin yval<=y0+y1;state<=(behind||left_right||top_bottom)?SEND:INIT;end
 INIT:begin
   remn<=axis?yval:xval;den<=depth<<10;step<=10;quotient<=0;state<=DIV;
 end
 DIV:begin
   difference<={1'b0,remn}-{1'b0,den};state<=DIV_STORE;
 end
 DIV_STORE:begin
   if(!difference[45])begin remn<=difference[44:0];quotient[step]<=1;end
   den<=den>>1;step<=step-1'b1;
   state<=step==0?POS:DIV;
 end
 POS:begin
   if(!axis)begin sx<=quotient;axis<=1;state<=INIT;end
   else begin
     visible<=1;payload<={8'ha5,152'd0,rec[63:32],rec[119:112],8'd0,rec[143:128],5'd0,quotient,sx};
     state<=SEND;
   end
 end
 SEND:begin tx_data<=payload;tx_valid<=1;pause_count<=0;state<=GAP;end
 GAP:begin
   if(pause_count==3)begin idx<=idx+1'b1;state<=idx==127?RX:FETCH;end
   else pause_count<=pause_count+1'b1;
 end
 default:state<=RX;
 endcase
end
endmodule

module osd_bridge(
 input clk,input rst,input arm,
 input rx_sop,input rx_eop,input [7:0] rx_valid,input [255:0] rx_data,
 input start,input queue_full,output [255:0] tx_data,output tx_valid);
reg clear;
reg do_arm;
always @(posedge clk)begin clear<=rst | arm;do_arm<=arm && !rst;end
wire pv,ps,pe,berr;
wire [7:0] mask;
wire [255:0] lane_data;
wire [3:0] wc;
h2c_payload_lane_adapter lanes(clk,clear,rx_sop,rx_eop,rx_valid,rx_data,
 pv,ps,pe,mask,lane_data,wc,berr);

function [31:0] crc8;
 input [31:0] prev;input [7:0] data;
 integer i; reg [31:0] r;
 begin
 r=prev ^ {24'b0,data};
 for(i=0;i<8;i=i+1) r=(r>>1)^(r[0]?32'hedb88320:0);
 crc8=r;
 end
endfunction
function [127:0] encode;
 input [127:0] x;integer k;
 begin
 for(k=0;k<16;k=k+1) encode[8*k+:8]=~x[(15-k)*8+:8];
 end
endfunction

// Capture masked beats without stalling the unthrottled PCIe receive path.
reg [263:0] mem[0:255];
reg [8:0] wp;
reg [10:0] words;
reg armed, overflow;
wire [11:0] next_words={1'b0,words}+wc;
always @(posedge clk) begin
 if(clear)begin armed<=do_arm;wp<=0;words<=0;overflow<=0;end
 else if(armed && pv)begin
   if(wp[8] || next_words>1024) overflow<=1;
   else begin wp<=wp+1'b1;words<=next_words[10:0];end
 end
end
always @(posedge clk) if(armed && pv && !wp[8]) mem[wp[7:0]]<={mask,lane_data};

localparam WAIT_ALL=0,FETCH=1,LATCH=2,WORD=3,CRC=4,WAIT_OUT=5;
reg [2:0] state;
reg [7:0] rp,valid_mask;
reg [263:0] read_beat;
reg [255:0] data,packet;
reg [31:0] shift,in_crc,source_crc;
reg [1:0] sub;
reg [9:0] pos;
reg deliver,input_ok;
reg last_word;
reg [31:0] count;
wire [2:0] selected=valid_mask[7]?7:valid_mask[6]?6:valid_mask[5]?5:
 valid_mask[4]?4:valid_mask[3]?3:valid_mask[2]?2:valid_mask[1]?1:0;
wire [31:0] word=data[selected*32+:32];
always @(posedge clk) read_beat<=mem[rp];
always @(posedge clk)begin
 deliver<=0;
 if(clear) begin state<=WAIT_ALL;rp<=0;pos<=0;last_word<=0;in_crc<=32'hffffffff;input_ok<=0;end
 else case(state)
 WAIT_ALL: if(words==1024)state<=FETCH;
 FETCH:state<=LATCH;
 LATCH:begin valid_mask<=read_beat[263:256];data<=read_beat[255:0];rp<=rp+1'b1;state<=WORD;end
 WORD: begin
   valid_mask[selected]<=0;
   shift<=word;sub<=0;
   packet<={word,packet[255:32]};
   if(pos==3)count<=word;
   source_crc<=word;
   if(last_word)begin
    deliver<=1;state<=WAIT_OUT;
   end else state<=CRC;
 end
 CRC: begin
   in_crc<=crc8(in_crc,shift[7:0]);shift<=shift>>8;sub<=sub+1'b1;
   if(sub==3)begin
    last_word<=pos==1022;deliver<=pos[2:0]==7;pos<=pos+1'b1;
    state<=valid_mask!=0 ? WORD : FETCH;
   end
 end
 WAIT_OUT:input_ok<=source_crc==~in_crc;
 default:state<=WAIT_ALL;
 endcase
end

wire [255:0] tile;
wire tile_valid;
user_data_processor core(clk,clear,packet,deliver,tile,tile_valid);
reg [255:0] result[0:127],read_row;
reg [6:0] wr;
reg finished;
wire [255:0] tagged_tile = wr==0 ? {160'b0,count,tile[63:0]} :
                     wr==127 ? {160'b0,source_crc,tile[63:0]} : tile;
always @(posedge clk) if(tile_valid)result[wr]<=tagged_tile;
always @(posedge clk)begin
 if(clear)begin wr<=0;finished<=0;end
 else if(tile_valid)begin wr<=wr+1'b1;if(wr==127)finished<=1;end
end

// Post-raster CRC is computed on the FPGA, over bytes 0..4091 inclusive.
reg [2:0] out_state;
reg [6:0] row;
reg [4:0] byteno;
reg [255:0] serial_data;
reg [31:0] out_crc;
reg ready,fault,active;
reg [2:0] phase;
reg [5:0] segment;
reg [4:0] sending;
reg [127:0] delayed_high;
wire [1:0] local_read=phase[1:0]-2'd1;
wire [6:0] rdaddr=ready ? {sending,local_read} : row;
always @(posedge clk)read_row<=result[rdaddr];
always @(posedge clk)begin
 if(clear)begin row<=0;out_state<=0;ready<=0;out_crc<=32'hffffffff;end
 else case(out_state)
 0:if(finished && input_ok)out_state<=1;
 1:out_state<=2;
 2:begin serial_data<=read_row;byteno<=0;out_state<=3;end
 3:begin
   out_crc<=crc8(out_crc,serial_data[7:0]);serial_data<=serial_data>>8;
   byteno<=byteno+1'b1;
   if(row==127 && byteno==27)begin ready<=1;out_state<=4;end
   else if(byteno==31)begin row<=row+1'b1;out_state<=1;end
 end
 default:out_state<=4;
 endcase
end

// Phase 1 initiates a synchronous RAM read. Low half on 2..5 and high on
// 3..6. Queue full is status only in this IP; never silently stall a segment.
// Poison an ambiguous transfer, forcing the host CRC check to reject it.
always @(posedge clk)begin
 delayed_high<=((sending==31)&&(phase==5)) ? {~out_crc,read_row[223:128]} : read_row[255:128];
 if(clear)begin fault<=0;active<=0;phase<=0;segment<=0;sending<=0;end
 else begin
   if(berr || overflow || ((active || start) && queue_full))fault<=1;
   if(start) begin
     if(!ready || active || segment[5])fault<=1;
     sending<=segment[4:0];segment<=segment+1'b1;active<=1;phase<=1;
   end else if(active)begin
     if(phase==6)begin active<=0;phase<=0;end
     else phase<=phase+1'b1;
   end
 end
end
assign tx_valid=start || active;
assign tx_data=(!ready || fault) ? 256'b0 : {encode(delayed_high),encode(read_row[127:0])};
endmodule
