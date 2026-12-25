`timescale 1ns/1ps
module tb;
reg clk=0,rst=1,arm=0,sop=0,eop=0,start=0,full=0;
reg [7:0] mask=0;
reg [255:0] data=0;
wire [255:0] tx;
wire valid;
osd_bridge dut(clk,rst,arm,sop,eop,mask,data,start,full,tx,valid);
always #5 clk=~clk;
integer mode,i,j,n,rc,cycles,k,p,b,iter;
reg [31:0] wordmem[0:1023];
reg [127:0] lo;
reg [255:0] result[0:127];
function [31:0] flip;
 input [31:0] v;
 begin flip={v[7:0],v[15:8],v[23:16],v[31:24]};end
endfunction
function [127:0] restore;
 input [127:0] x;
 begin restore=~{flip(x[31:0]),flip(x[63:32]),flip(x[95:64]),flip(x[127:96])};end
endfunction
task receive;
 input integer last;
 begin
 for(i=0;i<last;i=i+32)begin
  n=0;
  for(j=0;j<5;j=j+1)begin
   sop=j==0;eop=j==4;mask=0;data=0;
   for(k=7;k>=0;k=k-1)
    if(j==0 && k>=6)mask[k]=1;
    else if(n<32)begin
     data[32*k+:32]=flip(wordmem[i+n]);mask[k]=1;n=n+1;
    end
   @(negedge clk);
   sop=0;eop=0;mask=0;
   repeat((i+j+iter)%3)@(negedge clk);
  end
 end
 end
endtask
task rearm;
 begin arm=1;@(negedge clk);arm=0;repeat(3)@(negedge clk);end
endtask
initial begin
 repeat(3)@(negedge clk);rst=0;iter=0;
 forever begin
   rc=$fscanf(32'h80000000,"%d",mode);
   if(rc!=1)$finish;
   for(i=0;i<1024;i=i+1)begin
    rc=$fscanf(32'h80000000,"%h",wordmem[i]);if(rc!=1)$fatal(1,"short scene");
   end
   rearm;
   if(mode==1)begin receive(256);rst=1;repeat(3)@(negedge clk);rst=0;rearm;end
   if(mode==2)begin receive(1024);repeat(6500)@(negedge clk);rearm;end
   if(mode==7)receive(992);else receive(1024);
   if(mode==5)begin start=1;@(negedge clk);start=0;end
   cycles=0;
   while(!dut.ready && cycles<70000000)begin cycles=cycles+1;@(negedge clk);end
   $display("STATE %d %d",cycles,dut.ready);
   for(b=0;b<32;b=b+1)begin
     for(p=0;p<7;p=p+1)begin
       start=(p==0);full=(mode==4 && p==3 && b==5);#1;
       if(!valid)$fatal(1,"invalid phase");
       if(p>=3)result[b*4+p-3]={restore(tx[255:128]),lo};
       if(p>=2 && p<=5)lo=restore(tx[127:0]);
       @(negedge clk);
     end
     start=0;full=0;
     if(valid)$fatal(1,"extra phase");
     repeat((b%4)+1)@(negedge clk);
   end
   for(i=0;i<128;i=i+1)$display("%064h",result[i]);
   $fflush();iter=iter+1;
 end
end
endmodule
