# 硅基2027：智械危机

Windows 主机运行第一人称对战游戏，统一判定位置、命中和血量，分别渲染两名玩家的视角。香橙派上传键鼠输入，解码并显示 H.264 视频。开启 FPGA 模式后，玩家 1 的香橙派通过 PCIe DMA 发送场景数据，接收 FPGA 返回的候选目标和角色轮廓。

**[下载完整项目 Si2027-Full-Lab.zip（v1.0.1）](https://github.com/pkubin-fake/Si2027/releases/download/v1.0.1/Si2027-Full-Lab.zip)** · [12 页实验报告](docs/Si2027-Report.pdf) · [核验记录](docs/Si2027-Verification.md) · [操作键位](docs/manual.md)

完整包包含源码、运行程序、角色模型、园区资源和板端文件。GitHub 的 Source code 归档和 Git 克隆均缺少运行所需的 `assets/`、`data/`、`release/`。以下命令使用完整包。

![单人训练中的第一人称画面](docs/gameplay.png)

| 验收项目 | 操作步骤 | 通过标准 |
|---|---|---|
| 主机离线测试 | 1、2 | 加载三个角色，启动两个视角，8 组 RTL 回放通过 |
| 普通单人串流 | 1–4，第 6 步选 1 | 在香橙派上完成选角，进入第一人称并转动视角 |
| FPGA 单人串流 | 1–5，第 6 步选 4 或 6，执行第 7 步 | 加载日志中有 8 条 MATCH，按 P 切换轮廓显示 |
| 双人对战 | 分别安装两台客户端，第 6 步选 2、5 或 7 | 双方准备后同步倒计时，进入对局后各自看到对方选择的角色 |

## 1. Windows 主机准备

主机环境为 Windows 11、WSL2、WSLg、Ubuntu 22.04 x86_64 和 Windows OpenSSH 客户端。联机串流使用支持 NVENC 的 NVIDIA 显卡。

将完整包和 [SHA-256 校验文件](https://github.com/pkubin-fake/Si2027/releases/download/v1.0.1/Si2027-Full-Lab.zip.sha256) 下载到同一目录。在该目录打开 PowerShell。以下命令核对文件摘要，解压到新的 `C:\Si2027` 目录，并检查程序、SSH 工具和 WSL 发行版。

```powershell
$zip = '.\Si2027-Full-Lab.zip'
$expected = ((Get-Content -LiteralPath "$zip.sha256" -Raw).Trim() -split '\s+')[0]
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

启动脚本使用 WSL 默认发行版。在 `wsl -l -v` 输出中核对带星号的发行版和版本号 2。

- 首次安装时，在管理员 PowerShell 运行 `wsl --install -d Ubuntu-22.04`，重启后创建 Ubuntu 用户。
- 切换默认发行版用 `wsl --set-default Ubuntu-22.04`。
- 缺少 ssh.exe 或 scp.exe 时，在 Windows 可选功能中安装 OpenSSH 客户端。

## 2. 主机自检与画面验收

在 **Ubuntu 终端** 安装依赖，先校验发行文件，再编译源码。

```bash
cd /mnt/c/Si2027
sudo apt update
sudo apt install -y build-essential cmake qt6-base-dev libqt6opengl6-dev qt6-base-dev-tools libx11-dev libxi-dev libxext-dev libgl-dev libglx-dev libopengl-dev libxcb-cursor0 python3 xvfb xauth iverilog ffmpeg fonts-noto-cjk
bash verify.sh
```

自检通过时显示 `PASS: local render, duel startup and RTL replay`。其中 8 组 RTL 测试逐字节比对仿真结果、期望值和归档的实板回读。

**画面验收**　自检跳过入场动画，延迟 8 秒截图并检查亮度变化。手动重新截图时，在同一终端执行下列命令。打开 `C:\Si2027\runtime\gameplay.png`，对照本页截图核对园区、手枪和状态栏。

```bash
FPS_SKIP_ENTRY=1 FPS_DIRECT_CAPTURE_DELAY_MS=8000 FPS_DIRECT_CAPTURE_PATH="$PWD/runtime/gameplay.png" timeout 60 xvfb-run -a bash local.sh
```

在 Windows 双击 `Local.cmd`，选择角色并点击“准备就绪”。入场动画结束后，视角切换至第一人称。按 F12 退出。

**串流编码验收**　在 Ubuntu 中执行两帧 H.264 硬件编码测试，退出码 0 表示通过。

```bash
LD_LIBRARY_PATH=/usr/lib/wsl/lib ffmpeg -hide_banner -f lavfi -i color=size=1280x720:rate=60 -frames:v 2 -c:v h264_nvenc -f null -
```

编码报错时，在 WSL 中运行 `nvidia-smi` 检查显卡驱动，运行 `ffmpeg -encoders | grep nvenc` 检查编码器。

## 3. 香橙派初始化与文件传输

接好显示器、键鼠和网络，启动 openEuler 桌面。主机和板卡使用互通的局域网或校园网。校园网用户先在板上完成网页认证。

在 **香橙派终端** 检查系统时间、SSH 服务、IP 和 SSH 主机指纹。

```bash
date
systemctl is-active sshd
ip -br addr
ssh-keygen -lf /etc/ssh/ssh_host_ed25519_key.pub
```

确认 sshd 输出 `active`。首次启用 SSH 时安装 openssh-server，执行 `sudo systemctl enable --now sshd`。

无线连接读取 wlan0，有线连接读取对应以太网接口。记录 IPv4 或全局 IPv6 地址，去掉斜线及前缀长度，跳过 fe80 开头的地址。启动器每次手动输入 IP。

### FPGA 板的硬件与系统检查

普通客户端直接进入“传输文件”。FPGA 模式使用以下配置。

| 检查项 | 要求 |
|---|---|
| 实验板 | ARM64 香橙派，GW5AT-LV138PG484AC1/I0，配套 PCIe 接线 |
| 系统 | 板级 openEuler 22.03 LTS-SP4 桌面镜像，内核 `5.10.0+ aarch64` |
| 开发环境 | `kernel-devel-5.10.0+-1.aarch64`，实验板实测 GCC 10.3.1 |
| 账号 | openEuler 的 UID 和 GID 均为 1200 |
| PCIe | `0000:01:00.0`，厂商 ID `0x22c2`，设备 ID `0x1100` |
| 编程器 | Gowin Programmer，cable 1 连接目标 FPGA |

系统镜像、内核开发包和编程工具单独安装。空白 Flash 的板卡先按实验室板级流程初始化，确认系统已枚举 PCIe 端点再加载 SRAM。

```bash
uname -rm
id openEuler
ip -br addr
cat /sys/bus/pci/devices/0000:01:00.0/{vendor,device}
ls /lib/modules/$(uname -r)/build/{Makefile,Module.symvers}
ls /opt/Gowin/Programmer/bin/programmer_cli
```

核对上述输出，确认内核构建目录中有 Makefile 和 Module.symvers。用系统软件源安装构建与诊断工具。

```bash
sudo dnf install gcc gcc-c++ make binutils kmod util-linux iproute psmisc python3 openssh-server
```

### 传输文件

在 **Windows PowerShell** 进入 `C:\Si2027`，输入板卡 IP。首次连接时核对主机指纹。命令在板上新建 `~/Si2027` 并复制两个目录。

```powershell
$ip = (Read-Host 'Board IP').Trim()
$hostPart = if ($ip.Contains(':')) { "[$ip]" } else { $ip }
ssh "openEuler@$ip" "mkdir Si2027"
if ($LASTEXITCODE -ne 0) { throw 'Check destination before continuing' }
scp -r .\fpga .\client "openEuler@${hostPart}:Si2027/"
```

单独传输板端材料时，下载 [Si2027-Board.zip](https://github.com/pkubin-fake/Si2027/releases/download/v1.0.1/Si2027-Board.zip)，核对 [板端 SHA-256](https://github.com/pkubin-fake/Si2027/releases/download/v1.0.1/Si2027-Board.zip.sha256)，解压至板上 `~/Si2027`。

## 4. 安装普通客户端

在 **香橙派图形桌面** 以普通用户打开终端。安装器校验内嵌文件并检查动态库。运行依赖包括 SDL2、FFmpeg、FreeType、X11、Xext、flock 和中文字体。

```bash
cd ~/Si2027/client
bash BoundaryFPS-OrangePi-10M-arm64.run
```

按第 6 步选择 1，进入第一人称后移动并转动视角。按 F12 退出客户端，在 Windows 双击 `Stop.cmd` 结束本局。

## 5. 部署 FPGA 驱动和客户端

### 在香橙派上编译驱动

以普通用户执行以下命令。

```bash
cd ~/Si2027/fpga
bash board/setup.sh check
bash board/setup.sh build
modinfo out/gowin_demo.ko | grep -E 'vermagic|srcversion'
```

`CHECK PASS` 表示设备、内核、工具和文件校验通过。`BUILD_OK` 表示已生成 `out/gowin_demo.ko`、`out/boardfine` 和 `out/dma_concurrent_stress`。核对 vermagic 的首项与 `uname -r` 一致。

### 安装板端程序

确认板型和 cable 1 连接正确，DMA 空闲。使用仅受信任用户可写的工程目录。

```bash
sudo bash board/setup.sh install
```

按提示输入本机 eth0 的 MAC。安装器将驱动、程序、位流和板卡身份写入 `/root/osd669`，已有同名部署时停止。看到 `INSTALL_OK` 后，以桌面普通用户安装 FPGA 客户端。

```bash
cd ~/Si2027/client
bash BoundaryFPS-OrangePi-10M-FPGA0669-arm64.run
```

### 检查主机登录权限

启动器通过 SSH 以 root 身份非交互启动硬件服务。使用实验室授权的 SSH 密钥。首次创建密钥时运行 `ssh-keygen -t ed25519`，选择新路径，将 .pub 公钥交给管理员配置。加密私钥由 Windows SSH 代理管理。

在 **Windows PowerShell** 输入板卡 IP，核对 SSH 主机指纹。

```powershell
$ip = (Read-Host 'FPGA board IP').Trim()
ssh "root@$ip" "id -u"
ssh -o BatchMode=yes -o StrictHostKeyChecking=yes "root@$ip" true
if ($LASTEXITCODE -ne 0) { throw 'Check SSH key and host identity' }
```

第一条 SSH 命令输出 `0`，第二条退出码为 0，表示启动器具备所需的登录权限。

## 6. 启动对局

在 Windows 双击 `Start.cmd`，选择模式。

| 数字 | 玩家 1 | 玩家 2 |
|---|---|---|
| 1 | 普通版 | 无 |
| 2 | 普通版 | 普通版 |
| 4 | 有线 FPGA 版 | 无 |
| 5 | 有线 FPGA 版 | 无线普通版 |
| 6 | 无线 FPGA 版 | 无 |
| 7 | 无线 FPGA 版 | 无线普通版 |

1. 输入每块板的地址。FPGA 板只填 IP，普通板默认用户名为 openEuler，也接受 `用户名@IP`。双人模式分别填两台设备的 IP。
2. 出现 `LOAD` 提示时，确认 PCIe 端点已枚举、驱动未绑定、DMA 空闲。输入 `LOAD` 后，脚本短暂断开 PCIe，将 `fine.fs` 加载到 SRAM，保留 Flash 中的启动配置。
3. 在普通版 SSH 窗口完成登录。主机显示连接就绪后，保留服务器窗口，在各板桌面打开对应客户端。FPGA 应用名称包含 `FPGA 0669`。
4. 双人验收时各选一个不同角色。先准备的玩家进入等待页，双方准备后倒计时 3 秒，同步播放入场动画。进入对局后互相核对角色外观、举枪瞄准和持刀俯仰。
5. FPGA 模式在对局中执行第 7 步。结束时，各端按 F12 退出，主机双击 `Stop.cmd`。断电后 SRAM 配置丢失，下次启动时按提示重新加载。

## 7. 验收 FPGA 回读和轮廓显示

在 **FPGA 板终端** 查看本次开机的加载日志和当前服务状态。

```bash
sudo journalctl -b -u osd669-reload -n 100 --no-pager
sudo systemctl is-active osd669
sudo systemctl is-active game-aim669
```

| 核对项 | 通过标准 |
|---|---|
| 加载自检 | 最近一次 `LOAD` 对应的日志按顺序出现 `MATCH 1` 至 `MATCH 8` |
| 实板回读 | `/root/osd669/fine/` 中的 8 个 .readback 文件与各自的 .expected 逐字节一致 |
| 游戏连接 | `osd669` 和 `game-aim669` 均输出 `active` |
| 画面 | 在有对手的场景按 P 切换轮廓显示，左上角回传图层和主画面轮廓随对手移动 |

每次执行 `LOAD`，板端自检脚本逐组比对回读，数据一致才打印对应的 `MATCH`。复用已加载的服务时，查看最近一次加载的时间。游戏内柱状图显示 DMA 传输量。

主机发送对象数据、投影参数和角色遮罩。FPGA 执行筛选、投影与轮廓计算，板端程序对返回的候选目标排序，客户端将轮廓叠加到解码画面。控制与视频分别通过 SSH TCP 隧道传输，每路视频配置为 720p、60 帧/秒、10 Mbps。

## 8. 从源码重建

### 主机

在 Ubuntu 的 `/mnt/c/Si2027` 目录执行。第二条命令打开单机窗口，按 F12 退出后运行双人启动测试。

```bash
bash build.sh
bash local.sh
xvfb-run -a python3 smoke.py
```

`build.sh` 默认使用 4 个并行任务，执行出生点通行测试和近战按键边界测试，再将程序安装到 `release/`。用 `JOBS=2 bash build.sh` 调整并行度，用 `BUILD_DIR=$(mktemp -d) bash build.sh` 指定新构建目录。

### 香橙派客户端

在板上安装 g++、pkg-config 和第 4 步所列库的开发包。进入 `~/Si2027/client`，按客户端类型编译。关闭客户端后，用编译产物替换对应的可执行文件，保留执行权限。

| 版本 | 编译命令 | 产物 | 安装路径 |
|---|---|---|---|
| 普通版 | `bash build-client.sh` | stream_client | `~/.local/share/boundaryfps-campus/stream_client` |
| FPGA 版 | `bash build-fpga-client.sh` | stream669 | `~/.local/share/boundaryfps-campus-FPGA0669/stream_client` |

### FPGA

在完整包根目录执行 `python3 fpga/check.py` 运行 8 组 RTL 仿真。重新综合使用已授权的 Gowin V1.9.10.01。在 Linux 上进入完整包的 `fpga/` 目录，在工程副本中执行以下命令。

```bash
dest=$(mktemp -d)
cp -a fin4 "$dest/"
cd "$dest/fin4"
/opt/Gowin/IDE/bin/gw_sh run.tcl
ls -lh fpga/impl/pnr/pcie_dma_demo.fs
```

[板端工程说明](fpga/README.md) 列出了原厂工程、FIN4 工程和两份部署位流。下载 [时序报告](docs/Si2027-Timing.html)，在浏览器中查看 `div_clk` 的 100 MHz 约束和时序余量。

## 9. 故障排查

| 现象 | 处理步骤 |
|---|---|
| 缺模型或校验失败 | 核对完整包 SHA-256，确认解压目录包含 assets、data 和 release。在新解压的目录校验原始文件 |
| 安装器提示缺少动态库 | 按输出的 .so 名称安装对应版本，或按第 8 步在本板编译 |
| Unexpected PCIe endpoint | 核对地址 0000:01:00.0 和设备 ID 22c2:1100。端点缺失时先完成板级初始化 |
| 客户端等待主机 | 核对模式、板卡 IP、SSH 登录和编码测试。检查板端控制端口 57101、视频端口 57111，以及主机 runtime/server.log、runtime/supervisor.err.log |
| 加载失败 | 保存加载日志。主位流加载失败时，脚本尝试加载 ao_0.fs，恢复成功打印 RESTORED 并退出。恢复失败时停止实验，确认板卡空闲后按实验室流程断电重启 |
| 回读不匹配 | 自检失败时脚本停止 osd669 服务。保留日志与 .readback 文件，按组号比对 .expected |

## 10. 源码与资源

- 对局规则、状态同步和渲染分别位于 `src/world.cpp`、`src/wire.cpp` 和 `src/direct_client.cpp`。
- `server.py` 管理进程、视频和板端数据通道。`campus.ps1` 读取板卡地址并建立连接。
- 完整包包含三套角色基础模型、两套更新的服饰、园区和入场车辆。步枪使用内置模型。
- 项目用于课程验收。资源署名、许可和场景来源保存在 `data/`。厂商 IP 按授权范围使用。
