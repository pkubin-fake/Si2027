set script_dir [file dirname [file normalize [info script]]]
set project_dir [file join $script_dir fpga]
open_project [file join $project_dir pcie_dma_demo.gprj]
set_option -top_module top
set_option -include_path [file join $project_dir src include]
set_option -rw_check_on_ram 1
set_option -place_option 3
set_option -route_option 1
run all
exit
