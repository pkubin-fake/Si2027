# 从新板开始复现 FPGA 与 DMA

## 硬件与系统

目标是与实验室相同的 ARM64 香橙派、板载 GW5AT-LV138PG484AC1/I0 与同版 PCIe 接线。仅有普通香橙派时，可运行普通客户端和离线仿真。新板网卡地址可以不同。先确认板型、FPGA 丝印与供电，先不要插入其他编程器。不要在未知接线的板子上使用本位流。

用实验室提供的同版板级 openEuler 22.03 LTS-SP4 桌面镜像启动。实测内核为 5.10.0+ aarch64，kernel-devel-5.10.0+-1.aarch64，GCC 10.3.1。系统镜像、与该内核匹配的开发包、Gowin Programmer 和厂商许可由实验室提供。通用 ARM 镜像未必包含这块板的 PCIe 和内核支持。实验板用户 openEuler 的 UID 和 GID 均为 1200，板端服务启动后会降权到该账号。不要通过随意修改现有账号 UID 来适配。

在板上核对：
```bash
uname -rm
id openEuler
ip -br addr
cat /sys/bus/pci/devices/0000:01:00.0/{vendor,device}
ls /lib/modules/$(uname -r)/build/{Makefile,Module.symvers}
ls /opt/Gowin/Programmer/bin/programmer_cli
```

预期 PCIe 端点为 0x22c2、0x1100，设备已由实验板出厂或课程镜像配置并正常枚举。脚本不负责给空白 Flash 首次烧录。若板上完全没有 PCIe 端点，请先按实验室板级初始化流程恢复。安装匹配的开发包后，以下工具可从已配置的 openEuler 软件源补充：
```bash
sudo dnf install gcc gcc-c++ make binutils kmod util-linux iproute psmisc python3 openssh-server
```

## 第一步，传输文件

Windows 解压后在项目根目录打开 PowerShell。以下脚本提示输入新板地址，不要加子网前缀。也可用 U 盘复制 fpga 和 client 两个目录。使用全新工作目录，避免混入旧文件。

```powershell
$ip = (Read-Host 'Board IP').Trim()
$hostPart = if ($ip.Contains(':')) { "[$ip]" } else { $ip }
ssh "openEuler@$ip" "mkdir Si2027"
if ($LASTEXITCODE -ne 0) { throw 'Check destination before continuing' }
scp -r .\fpga .\client "openEuler@${hostPart}:Si2027/"
```

首次登录应通过板上显示的 SSH 主机指纹核对设备。接下来的构建在香橙派终端内执行。

## 第二步，检查、编译、安装

```bash
cd ~/Si2027/fpga
bash board/setup.sh check
bash board/setup.sh build
modinfo out/gowin_demo.ko | grep -E 'vermagic|srcversion'
```

看到 CHECK PASS 和 BUILD_OK 后再安装。构建从 linux/driver/gowin_demo_drv.c 和 linux/include 下的 UAPI 头文件生成内核模块，并构建 boardfine 和 dma_concurrent_stress。prebuilt-arm64 仅用于同版环境比对，脚本优先使用本板现编的 out。不要强制加载 vermagic 不匹配的模块。

确认系统中没有旧部署、其他 DMA 实验或占用设备的程序。核对板型和编程器编号，确认 cable 1 连接本机目标 FPGA。在受信任、无其他用户可写的工程目录中执行：

```bash
sudo bash board/setup.sh install
```

按提示输入本机 eth0 的 MAC。看到 INSTALL_OK 后，程序存放在 /root/osd669，记录的是新板身份。安装不会卸载驱动或写 FPGA，若目标目录已存在会停止。板端所有部署文件均在该目录内。目录名 osd669 和客户端文件名 FPGA0669 为历史兼容名称。

## 第三步，实板验证与联机

1. 在板上已获管理员授权的 SSH 环境中，确认 Windows 可以使用自己的密钥登录目标板。启动器需要通过 root 启动设备服务。只有实验室允许这种访问时才做此步。Windows 执行 ssh -o BatchMode=yes "root@$ip" true 应成功。凭据不随包传输。无权限时只使用普通模式。
2. 在板上桌面以普通用户运行 cd ~/Si2027/client，然后执行 bash BoundaryFPS-OrangePi-10M-FPGA0669-arm64.run。第二台普通板安装不带 FPGA0669 的版本。视频客户端需要 X11、SDL2、FFmpeg、FreeType 和字体。实测 libavcodec.so.58，SDL2 2.0.12。
3. 主机双击 Start.cmd，单人选 6，双人选 7，手填对应 IP。也可以有线选 4 或 5。若启动器提示 LOAD，先确认没有其他实验、硬件完全匹配、可接受 PCIe 短暂中断，然后输入 LOAD。该操作使用 SRAM，不写 Flash。板卡启动状态必须为驱动未绑定，DMA 空闲。启动器首先尝试用原版端点检查 DMA 空闲，再临时加载 fine.fs。
4. 板端可用 sudo journalctl -u osd669-reload -n 80 --no-pager 查看本次日志，要求出现 8 个 MATCH。sudo systemctl is-active osd669 应输出 active。实际回传写入 /root/osd669/fine/，不会改动提交包中的历史回读。算法自检失败时服务停止，不继续游戏。
5. 服务器显示连接就绪后，板上打开对应客户端，进入游戏按 P。主机上的 aimboard.py 由启动器传到板上执行。FPGA 筛选投影并生成轮廓，板上软件根据返回候选排序，客户端叠加显示。按 F12 退出后运行主机 Stop.cmd。停止游戏不会自动清除 FPGA SRAM。
6. 若编程失败，sramfine.sh 尝试回装校验通过的 ao_0.fs。若无 RESTORED 或自检失败，保留 /root/osd669 下日志，停止操作。确认没有其他任务后按实验室流程关机断电，重新上电恢复原启动配置。不要手动清锁、强制卸载驱动或改写 Flash。

## 工程及复核

- original/pcie_dma_demo.gprj 是实验板随附的 PCIe 基础项目。original/impl/pnr/ao_0.fs 是按恢复脚本哈希选择的教学恢复位流。另一个厂商目录的同名位流哈希不同，未用它替换恢复文件。
- fin4/fpga/pcie_dma_demo.gprj 是实际 FIN4 工程，包含 PCIe 厂商 IP、顶层、通道适配器、用户计算逻辑和约束。直接用已授权的 Gowin V1.9.10.01 打开，或在 fin4 的副本内执行 /opt/Gowin/IDE/bin/gw_sh run.tcl。生成文件为 fpga/impl/pnr/pcie_dma_demo.fs。不要在原始存档上直接运行综合覆盖历史报告。
- 历史时序报告位于 fin4/fpga/impl/pnr/pcie_dma_demo_tr_content.html。div_clk 周期 10 ns，最差建立余量 +0.123 ns，保持余量 +0.201 ns，两项 TNS 为零。此结论限于报告覆盖的路径。9.5 ns 是另行施加的压力约束。
- 离线在项目根目录执行 python3 fpga/check.py。每组 4096 字节输入按 128 拍送入 256 位用户逻辑，比较当前仿真、历史期望与历史实板回读。图像输入是主机给出的角色遮罩和对象数据。此测试不访问板卡，不能代替第 3 步。
- 工程包含厂商加密 IP 和教学材料，仅用于有权限的课程环境。请勿公开分发。
