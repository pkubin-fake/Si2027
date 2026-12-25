# FPGA 工程与板端部署

新板安装按[项目首页](../README.md)第 3–7 步操作。第 3 步检查板型、内核与 PCIe 端点，第 5 步编译安装，第 6 步加载 SRAM，第 7 步核验回读。

## 工程与位流

| 路径 | 用途 |
|---|---|
| `original/pcie_dma_demo.gprj` | 原厂 PCIe 示例工程 |
| `original/impl/pnr/ao_0.fs` | 恢复位流，SHA-256 与原恢复脚本一致 |
| `fin4/fpga/pcie_dma_demo.gprj` | FIN4 工程，包含 PCIe IP、通道适配器、计算逻辑与时序约束 |
| `fin4/run.tcl` | Gowin 工程构建脚本，在 fin4 的副本中执行 |
| `fine.fs` | 游戏加载到 SRAM 的位流 |
| `linux/driver/gowin_demo_drv.c`、`linux/include/` | 内核驱动和用户空间接口定义 |

## 脚本执行顺序

1. `board/setup.sh check` 核对硬件标识、内核开发文件、账号、工具与文件校验值。
2. `board/setup.sh build` 在板上编译驱动和两个用户程序。安装器读取 `out/` 中的编译产物。
3. `board/setup.sh install` 在 `/root/osd669` 记录 eth0 地址、内核版本和部署文件校验值。安装和加载分两步执行。
4. 主机收到 `LOAD` 后调用板端 `reload.sh`。脚本检查板卡身份、驱动绑定与服务状态，加载驱动，再调用 `sramfine.sh` 检查 DMA 空闲状态、加载位流并重新枚举 PCIe 设备。
5. 主位流加载成功后启动 osd669 服务，执行 `test669.py mesh`。脚本逐组写入 .readback 文件，与 .expected 一致后才输出 MATCH。主位流加载失败时进入恢复流程，恢复成功输出 RESTORED 并退出。

## 两类核验

- **离线仿真**　在项目根目录运行 `python3 fpga/check.py`。每组 4096 字节，按 128 拍、每拍 256 位传输。程序核对帧标识、CRC、期望值和历史实板回读。
- **实板测试**　检查最近一次加载日志中的 MATCH 1 至 MATCH 8。新回读位于板端 `/root/osd669/fine/`，历史回读位于提交包的 `fpga/`。

[复编结果与位流校验值](../docs/Si2027-Verification.md) · [时序报告](../docs/Si2027-Timing.html)
