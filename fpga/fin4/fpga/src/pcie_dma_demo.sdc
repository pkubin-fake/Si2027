// The generated PCIe datapath clock runs at 100 MHz.  Sign off the implemented
// design against its real 10 ns period; report any additional Fmax margin
// separately instead of treating a 105.263 MHz over-constraint as runtime.
create_clock -name div_clk -period 10.0 -waveform {0 5} [get_pins {uut_div2/CLKOUT}]
//create_clock -name cfg_clk -period 9.5 -waveform {0 4.75} [get_pins {uut_div7/CLKOUT}]
//create_clock -name div_clk -period 20 -waveform {0 10} [get_pins {uut_div2/CLKOUT}]
//create_clock -name cfg_clk -period 20 -waveform {0 10} [get_pins {uut_div7/CLKOUT}]
//set_clock_groups -exclusive -group [get_clocks {div_clk}] -group [get_clocks {cfg_clk}]
