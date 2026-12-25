# 硅基2027：智械危机

这是一套运行在 Windows 主机和香橙派上的第一人称对战游戏。主机负责对局判定、为两名玩家分别渲染画面，并用 NVENC 编码 H.264 视频。香橙派上传键鼠操作、解码并显示画面。第一块板还可以通过 PCIe DMA 把场景数据送入 FPGA，回读投影筛选结果和角色轮廓。

**首次验收请下载 [Si2027-Full-Lab.zip（321 MiB）](https://github.com/pkubin-fake/Si2027/releases/download/v1.0.0/Si2027-Full-Lab.zip)**，在 Windows 上解压。本文所有运行命令都以完整包为准。仓库用于阅读源码和查看报告，直接克隆或下载 GitHub 自动生成的 Source code 会缺少 `assets/`、`data/` 和 `release/`。

| 设备 | 建议验收路线 | 成功标志 |
|---|---|---|
| 只有 Windows 主机 | 第 1–2 步 | 三个角色加载、双视角启动、8 组 RTL 回放通过 |
| 一块普通 ARM64 香橙派 | 第 1–4 步，跳到第 6 步选 1 | 桌面客户端能选角并控制第一人称画面 |
| 一块同型号 FPGA 实验板 | 先完成普通模式并退出，再做第 5–7 步 | 本次板端日志出现 8 个 MATCH，局内可切换叠加层 |
| 两块板 | 分别完成安装，第 6 步选 2、5 或 7 | 双方就绪后同步倒计时，各自看到对方选择的角色 |

> 新板可以使用自己的 MAC 和 IP。完整硬件复现要求实验室同型号板、配套系统及可枚举的 PCIe 端点。如果 Flash 完全空白，请先由实验室按板级资料初始化。仓库包含 SRAM 恢复位流，不含通用首次烧写工具、系统镜像或个人许可证。

![单人训练实机画面，跳过入场动画后的第一人称视角](docs/gameplay.png)

## 1. 在 Windows 准备完整包

登录有仓库访问权限的 GitHub 账号，打开 [课程发行页](https://github.com/pkubin-fake/Si2027/releases/tag/v1.0.0)。完整包已经包含板端全部文件。[板端小包](https://github.com/pkubin-fake/Si2027/releases/download/v1.0.0/Si2027-Board.zip) 仅供单独传输，校验值见 [板端 SHA-256](docs/Si2027-Board.zip.sha256)。

在下载文件夹打开 PowerShell。以下命令将拒绝覆盖已有实验目录。先比对 [完整包 SHA-256](docs/Si2027-Full-Lab.zip.sha256)，确认来源后再解压。

```powershell
$zip = '.\Si2027-Full-Lab.zip'
$expected = '9b199defd7b6e87ca810c152432f80d4ad5f3f63716084af88b444d39d029e40'
if ((Get-FileHash $zip -Algorithm SHA256).Hash -ne $expected) { throw 'Checksum mismatch' }
if (Test-Path C:\Si2027) { throw 'Choose a clean directory' }
Unblock-File -LiteralPath $zip
New-Item -ItemType Directory C:\Si2027
tar.exe -xf $zip -C C:\Si2027
Set-Location C:\Si2027
Get-Item .\Start.cmd, .\verify.sh, .\release\fps_host
Get-Command ssh.exe, scp.exe
wsl -l -v
```

建议使用 Windows 11、WSL2、WSLg、Ubuntu 22.04 x86_64。若未安装，在管理员 PowerShell 执行 `wsl --install -d Ubuntu-22.04`，重启并完成 Ubuntu 用户初始化。启动脚本使用默认发行版，必要时执行 `wsl --set-default Ubuntu-22.04`。若缺少 ssh.exe 或 scp.exe，请在 Windows 可选功能中安装 OpenSSH 客户端。

## 2. 先在主机排除依赖和资源问题

打开 **Ubuntu 终端**，执行以下命令。第一次请在原包上运行，重新编译会改变校验值。

```bash
cd /mnt/c/Si2027
sudo apt update
sudo apt install -y build-essential cmake qt6-base-dev libqt6opengl6-dev qt6-base-dev-tools libx11-dev libxi-dev libxext-dev libgl-dev libglx-dev libopengl-dev libxcb-cursor0 python3 xvfb xauth iverilog ffmpeg fonts-noto-cjk
bash verify.sh
```

最后应看到 `PASS: local render, duel startup and RTL replay`。其中的 FPGA 测试把当前 RTL 仿真结果与随包保存的期望值和历史板端回读逐组比较。此时可以不接板。

**如何检查画面**　v1.0.0 包内的 docs/render.png 截到了黑帧，原自检只判断截图文件非空。请以本页的第一人称截图为参考。在 Ubuntu 项目根目录执行以下命令跳过入场动画，打开 runtime/gameplay.png 核对园区、手枪及界面。只影响这次截图。

```bash
FPS_SKIP_ENTRY=1 FPS_DIRECT_CAPTURE_DELAY_MS=8000 FPS_DIRECT_CAPTURE_PATH="$PWD/runtime/gameplay.png" timeout 60 xvfb-run -a bash local.sh
```

在 Windows 双击 `Local.cmd`，选择角色并点击“准备就绪”。看到入场动画转为手枪第一人称后按 F12 退出。联机前请在 Ubuntu 中测试两帧硬件编码，要求命令正常结束：

```bash
LD_LIBRARY_PATH=/usr/lib/wsl/lib ffmpeg -hide_banner -f lavfi -i color=size=1280x720:rate=60 -frames:v 2 -c:v h264_nvenc -f null -
```

若失败，请先在 Windows 核对 NVIDIA 显卡及驱动，在 WSL 中检查 `nvidia-smi` 和 `ffmpeg -encoders | grep nvenc`。本地画面正常不能证明串流编码可用。

## 3. 初始化香橙派并传输文件

给板子接好显示器、键鼠和网络，使用实验室匹配的系统镜像进入 openEuler 桌面。若采用校园网，先在板上完成网页登录。也可使用主机和板卡互通的局域网。**所有 IP 均在启动时手动填写**，不需要原作者的设备地址。

板端普通用户执行下面的命令。检查系统时间、SSH 服务和网卡地址。若使用无线，记录 wlan0 的 IPv4 或全局 IPv6，去掉斜线及后面的前缀长度。跳过 fe80 开头的地址。有线使用对应以太网地址。登录时核对板上显示的 SSH 指纹。

```bash
date
systemctl is-active sshd
ip -br addr
ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub
```

若 sshd 未启动且实验室允许 SSH，安装 openssh-server 后执行 `sudo systemctl enable --now sshd`。普通板可直接跳到下面的“传输文件”。FPGA 板还需核对以下条件。

### FPGA 板硬件和系统要求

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

### 传输文件

Windows 解压后在项目根目录打开 PowerShell。以下脚本提示输入新板地址，不要加子网前缀。也可用 U 盘复制 fpga 和 client 两个目录。使用全新工作目录，避免混入旧文件。

```powershell
$ip = (Read-Host 'Board IP').Trim()
$hostPart = if ($ip.Contains(':')) { "[$ip]" } else { $ip }
ssh "openEuler@$ip" "mkdir Si2027"
if ($LASTEXITCODE -ne 0) { throw 'Check destination before continuing' }
scp -r .\fpga .\client "openEuler@${hostPart}:Si2027/"
```

首次登录应通过板上显示的 SSH 主机指纹核对设备。接下来的构建在香橙派终端内执行。

## 4. 安装桌面客户端，先验证普通串流

完成文件传输后直接在 **香橙派桌面终端** 运行以下命令。使用登录图形桌面的普通用户，不要 sudo。

```bash
cd ~/Si2027/client
bash BoundaryFPS-OrangePi-10M-arm64.run
```

安装程序校验内嵌压缩包并检查动态库。需要 SDL2、FFmpeg 兼容运行库、FreeType、X11、Xext、flock 和中文字体。源码重建需安装对应开发包、g++ 和 pkg-config，在 client 下普通版运行 bash build-client.sh，FPGA 版运行 bash build-fpga-client.sh。关闭客户端后，把所得 stream_client 或 stream669 替换至对应用户目录 ~/.local/share/boundaryfps-campus/stream_client 或 ~/.local/share/boundaryfps-campus-FPGA0669/stream_client，并保持可执行权限。安装包为已保存的 ARM64 发行版，已在远程 ARM64 板另行验证两套客户端源码均能编译。


可先按第 6 步选 1 试运行。能进入第一人称后按 F12，在 Windows 运行 Stop.cmd。仅验收普通模式时，到这里即可。

## 5. 启用 FPGA 版客户端与 SSH 权限

### 板端检查、编译、安装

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



### 安装 FPGA 客户端

确认本步板端安装输出 INSTALL_OK。板端普通用户执行：

```bash
cd ~/Si2027/client
bash BoundaryFPS-OrangePi-10M-FPGA0669-arm64.run
```

Windows 启动器需要通过 SSH 非交互启动板上的硬件服务。请使用实验室批准的管理员公钥登录方式。Windows 没有可用密钥时，可运行 `ssh-keygen -t ed25519` 创建新密钥，选择未占用的保存路径。仅将 .pub 公钥交由管理员配置，对加密私钥使用本机 SSH 代理。不要复制他人的私钥或开放 root 密码登录。

在 Windows PowerShell 重新输入板卡地址，先交互核对主机指纹，再确认无需交互即可登录。

```powershell
$ip = (Read-Host 'FPGA board IP').Trim()
ssh "root@$ip" "id -u"
ssh -o BatchMode=yes -o StrictHostKeyChecking=yes "root@$ip" true
if ($LASTEXITCODE -ne 0) { throw 'Check SSH key and host identity' }
```

第一条 SSH 应输出 0。第二条应正常返回。无法获得授权时仍可验证普通串流与离线 RTL。

## 6. 开局与双人同步

在 Windows 双击完整包根目录的 **Start.cmd**，按下表输入数字。先启动主机，再打开板端应用。

| 数字 | 玩家 1 | 玩家 2 |
|---|---|---|
| 1 | 普通版 | 无 |
| 2 | 普通版 | 普通版 |
| 4 | 有线 FPGA 版 | 无 |
| 5 | 有线 FPGA 版 | 普通版无线 |
| 6 | 无线 FPGA 版 | 无 |
| 7 | 无线 FPGA 版 | 普通版无线 |

1. 填写香橙派的地址。FPGA 板只填 IP。普通板默认用户名 openEuler，也接受 `用户名@IP`。双人填两台不同设备的地址。
2. FPGA 模式若出现 `LOAD`，先确认板型、编程器、原始端点、驱动未绑定且没有其他 DMA 实验。输入 `LOAD` 会短暂断开 PCIe 并重载 SRAM，不写 Flash。若已有驱动或其他实验占用，请停止并核对，避免强制卸载。
3. 普通版在 SSH 窗口完成登录。连接就绪后保留主机窗口，在香橙派桌面打开对应模式的程序。FPGA 板选择名称带 FPGA 0669 的应用。双人模式下，先选好角色的一方应进入等待页，双方都准备后倒计时 3 秒共同入场。
4. 两名玩家选择不同角色，在同一地点互相观察。核对对手的模型、举枪瞄准和持刀俯仰。WASD 移动，F 拾取，1、2 切主武器，3 切刀，4 切手枪，G、V 投掷，Esc 打开设置。
5. 退出时各端按 F12，再双击主机的 Stop.cmd。停止游戏后 SRAM 配置仍保留，断电重启后按启动器提示重新加载。

## 7. 核对这一次的 FPGA 结果

在 **FPGA 板终端** 执行。日志限定为本次开机，请同时核对最近一轮加载的时间。

```bash
sudo journalctl -b -u osd669-reload -n 100 --no-pager
sudo systemctl is-active osd669
sudo systemctl is-active game-aim669
```

- 本次 LOAD 对应的日志应有 8 条 MATCH。实板新回读写在 `/root/osd669/fine/`，与随包历史回读分开。游戏连接期间两个服务应为 active。已加载且本轮没有执行 LOAD 时，启动器不会重复生成这 8 条记录。
- 在有对手的场景按 P，选择轮廓模式，观察左上角的回传图层、传输柱状图以及随对手移动的轮廓。关闭后再次对照。柱状图只能说明传输活动，判断计算结果还要结合回读比对。
- 主机提供对象数据、投影参数和角色遮罩。FPGA 处理筛选、投影和轮廓，板端程序处理回传结果并参与候选排序。视频仍由主机编码，板端客户端将轮廓叠加到解码画面。控制与视频走独立 SSH TCP 转发，每路目标为 720p60、10 Mbps，实际帧率取决于硬件和网络。

## 8. 复编源码与查阅报告

### 主机

在 Ubuntu 终端进入 /mnt/c/Si2027，执行以下命令。第二条会打开单机窗口，按 F12 退出后再做双人测试。


```bash
bash build.sh
bash local.sh
xvfb-run -a python3 smoke.py
```

build.sh 从 src、data、platform、ui 生成 fps_host 和 fps_server，执行 gate_test（出生点通行）与 edge_check（近战按键边界），成功后安装到 release。默认并行度 4，内存不足可用 JOBS=2 bash build.sh。若移动过项目，指定新目录 BUILD_DIR=$(mktemp -d) bash build.sh。重编会改变发行二进制哈希，校验原包请使用全新解压目录。自检不等于实际双板网络测试。



### FPGA 与板端

在未改动的完整包中运行 `python3 fpga/check.py` 可单独复核 8 组 RTL 向量。板端驱动使用第 5 步的 build 命令编译。若需要从 HDL 重建，请在安装了授权 Gowin V1.9.10.01 的 Linux 环境，进入完整包的 fpga 目录后执行：

```bash
dest=$(mktemp -d)
cp -a fin4 "$dest/"
cd "$dest/fin4"
/opt/Gowin/IDE/bin/gw_sh run.tcl
ls -lh fpga/impl/pnr/pcie_dma_demo.fs
```

保留原始提交目录。新位流的生成时间可能不同，重新综合不自动替换安装用的 fine.fs。原厂工程、恢复位流与最终工程的区别见 [板端说明](fpga/README.md)。[核验记录](docs/Si2027-Verification.md) 记录了重建结果。下载 [时序报告](docs/Si2027-Timing.html) 后在浏览器中打开，查看 div_clk 的 100 MHz 约束、建立与保持余量。

## 9. 常见故障

| 现象 | 排查顺序 |
|---|---|
| 缺模型或校验失败 | 检查下载的是 Full-Lab.zip，解压后根目录包含 assets、data、release。重新编译后请在干净副本上做原包校验 |
| 安装包报缺少动态库 | 按安装器输出查找缺失的 .so。优先使用匹配镜像，也可在本板编译。不要将不同主版本的库强行软链接 |
| 检查脚本报 Unexpected PCIe endpoint | 检查 0000:01:00.0 和 22c2:1100。空白板先完成实验室板级初始化，不要跳过设备检查 |
| 显示等待主机 | 核对模式、SSH 登录、IP 和主机编码。板端控制与视频端口为 57101、57111。检查主机 runtime/server.log 和 runtime/supervisor.err.log |
| 重载失败或自检失败 | 保存本次 journal 日志。编程失败时脚本会尝试使用 ao_0.fs 恢复。RESTORED 仅表示恢复成功。若没有恢复标志或实测不匹配，停止操作，确认板卡空闲后按实验室流程关机断电恢复。不要手动清锁或改写 Flash |

## 10. 交付范围与授权


- src/world.cpp、wire.cpp、direct_client.cpp 分别负责对局、同步和渲染。server.py 负责进程、视频和板端数据通道。campus.ps1 负责输入地址与连接。配置路径相对项目目录解析。
- 模型、园区和动画使用导出的运行资产，包含三套角色基础模型、两套新版服饰以及入场车辆数据。没有收录 Blender 制作历史或废稿。保留 data 下的署名、资产许可和场景来源文件。课程内部验收使用。公开分发前须确认角色、第三方模型和厂商 IP 的许可范围。
- 未包含个人密钥、校园网凭据或 Gowin 授权文件。AAC Honey Badger 的授权说明要求私用，故使用内置替代模型。可由持有授权的使用者在 assets/rifle 放入自己的 weapon.mesh、weapon.json。
- 本轮已在 WSL 上完成主机编译、两项 C++ 测试、三角色加载、双视角启动和 RTL 离线复核。没有新做两台实体客户端的收发测试，也没有重新烧录 FPGA。完整包包含与实验板运行版本匹配的驱动源码、原始 PCIe 示例工程、恢复位流及 FIN4 工程。已在同型号远程板上编译驱动、板端程序和两套客户端。新板需配套系统镜像、内核开发包和编程工具。请先阅读 [新板部署和验证](fpga/README.md)。
