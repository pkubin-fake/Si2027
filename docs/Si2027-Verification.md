# 硅基2027：智械危机 · 复现核验记录

## 已完成的测试

| 环境 | 测试 | 结果 |
|---|---|---|
| Windows / WSL | 独立目录解压和文件校验 | 完整包 SHA-256 与清单一致，包内文件校验通过 |
| WSL | 游戏启动 | 三个角色加载完成，双视角加入同一对局 |
| Icarus Verilog | 8 组 RTL 仿真 | 每组 4096 字节，仿真结果、期望值和归档实板回读逐字节一致 |
| 05F6 实验板 | ARM64 编译 | 驱动、板端程序、普通版和 FPGA 版客户端均编译通过 |
| Gowin | FIN4 重新综合与布局布线 | 重建位流与部署位流仅第 24 行创建时间注释不同 |

新板验收使用[部署指南](../README.md)第 7 步的加载日志、回读文件和服务状态。

## 源码与构建结果

- **驱动**　源码来自 `opimsoc/chapter-2.10.2-pcie_test/gowin_pcie_demo_arm64`。在 5.10.0+ aarch64 下编译后，生成模块和实验板已加载模块的 srcversion 均为 `01898E2CB00A593CCBEC66E`。
- **原厂工程**　`opimsoc/chapter-2.10.2-pcie_dma_demo` 的工程文件及引用源码与 `dma-lab/fpga-readonly` 副本一致。恢复位流 ao_0.fs 的 SHA-256 与原恢复脚本一致。
- **FIN4**　工程来自 `osd16_lab_r1/fin4`。执行 `/opt/Gowin/IDE/bin/gw_sh run.tcl` 后，重建位流和部署位流各有 28,831 行。统一 Created Time 注释后，两个文件逐字节一致。

## div_clk 时序

[布局布线时序报告](Si2027-Timing.html) 中，div_clk 约束为 100 MHz，工具报告的最高频率为 101.240 MHz。

| 分析项目 | 最差余量 | 总负余量 |
|---|---:|---:|
| 建立时间 | +0.123 ns | 0 ns |
| 保持时间 | +0.201 ns | 0 ns |

## 位流 SHA-256

~~~text
6eceff17731941f4e78816bf6215c071ceddfb9cadcd3172c246c4527cf8d727  ao_0.fs
c10d4cce679c02a65a4242761174e055e6e9146aff235ea986c4cf179ee4ef13  fine.fs
11ba41b97d3f1662353f3d779bf90672a7d06506c021e978249c9adf2f64d7a4  本次重建的 pcie_dma_demo.fs
~~~
