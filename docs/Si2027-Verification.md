# 硅基2027：智械危机 · 复现核验记录

提交主包为 Si2027-Full-Lab.zip。解压后先读 README.md，上板前读 fpga/README.md。Si2027-Board.zip 是供单独传输的板端子集。运行时手动填写地址。

## 来源与重建

经实验室主机登录尾号 05F6 的香橙派，在临时目录独立编译，未更换运行中的驱动或 FPGA 配置。

- 驱动来自 opimsoc/chapter-2.10.2-pcie_test/gowin_pcie_demo_arm64。按 5.10.0+ aarch64 内核编译后，模块 srcversion 与已加载模块相同，均为 01898E2CB00A593CCBEC66E。学生练习目录存在未完成代码，未采用。
- 原厂工程来自 opimsoc/chapter-2.10.2-pcie_dma_demo。工程文件和所引用源码已与 dma-lab/fpga-readonly 副本核对。恢复文件 ao_0.fs 与原恢复脚本指定的 SHA-256 一致。
- 最终工程来自 osd16_lab_r1/fin4。在 fin4 下执行 /opt/Gowin/IDE/bin/gw_sh run.tcl 成功。导出的两份位流均有 28831 行。将新文件第 24 行 Created Time 注释换为原时间后，全文件逐字节相同。安装仍使用原 fine.fs。
- 见同目录 Si2027-Timing.html。div_clk 约束 100 MHz，报告估计最高 101.240 MHz，建立余量 +0.123 ns，保持余量 +0.201 ns，两项 TNS 均为 0 ns。未报告有效分析路径的时钟不在此结论内。

## 验收范围

完整包在独立目录解压，校验清单、8 组 RTL 仿真与历史回读对照、三角色资源加载及离线双人启动检查通过。两种板端客户端已编译。没有对全新板执行首次安装、加载、DMA 实测或恢复。请在同型号、已完成 PCIe 初始化的实验板上按指南完成最后的硬件验收。系统镜像、内核开发包、厂商工具及授权需由实验室提供。私用步枪模型采用内置替代版本。

## SHA-256

~~~text
6eceff17731941f4e78816bf6215c071ceddfb9cadcd3172c246c4527cf8d727  ao_0.fs
c10d4cce679c02a65a4242761174e055e6e9146aff235ea986c4cf179ee4ef13  fine.fs
11ba41b97d3f1662353f3d779bf90672a7d06506c021e978249c9adf2f64d7a4  本次重建的 pcie_dma_demo.fs
~~~ 
