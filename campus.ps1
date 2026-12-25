$ErrorActionPreference='Stop'
Set-Location $PSScriptRoot
. "$PSScriptRoot/address.ps1"
$Host.UI.RawUI.WindowTitle='硅基2027：智械危机 · 服务器'
Write-Host '硅基2027：智械危机' -ForegroundColor Cyan
$run=Join-Path $PSScriptRoot runtime
New-Item -ItemType Directory -Path $run -Force|Out-Null
$c=Get-Content ./config.json -Encoding UTF8 -Raw|ConvertFrom-Json
Write-Host '1  单人无线 · 校园网（普通版，无 DMA）'
Write-Host '2  双人普通版（均无 DMA）'
Write-Host '6  单人无线 · 校园网（支持 FPGA / DMA）' -ForegroundColor Cyan
Write-Host '7  双人无线 · 校园网（玩家 1 使用 FPGA / DMA，玩家 2 普通版）' -ForegroundColor Cyan
Write-Host '4  单人有线 · FPGA 板'
Write-Host '5  双人 · FPGA 板 有线 + 玩家 2 校园网'
$m=(Read-Host '选择模式').Trim()
if($m -notin '1','2','4','5','6','7'){throw '模式无效'}
$useFpga=$m -in '4','5','6','7'
$c.mode=if($m -in '2','5','7'){'duel'}else{'solo'}
$c.profile='performance'
$links=@()
foreach($player in $c.players){
 if($player.id -eq 2 -and $c.mode -eq 'solo'){continue}
 $board=$player.id -eq 1 -and $useFpga
 $user='openEuler'
 $hint=if($board){'玩家 1 的 FPGA 板地址（使用 root）'}else{"玩家 $($player.id) 的地址（可填 用户名@IP，默认 openEuler）"}
 do {
  $raw=(Read-Host "$hint IPv4 或 IPv6").Trim()
  if(!$raw){throw '已取消连接'}
  $parsed=ConvertTo-BoardAddress $raw
  if(!$parsed){Write-Host '请输入可达的单播 IP，跳过 fe80 地址。';continue}
  if($board -and $parsed.Login -and $parsed.Login -cne 'root'){Write-Host 'FPGA 板模式请只填 IP 地址。';$parsed=$null;continue}
  $addr=$parsed.Address
  if($player.id -eq 2 -and $addr -eq $c.players[0].ip){Write-Host '请填写另一台设备的 IP。';$parsed=$null;continue}
  if($parsed.Login){$user=$parsed.Login}
 }until($parsed)
 $player.ip=$addr
 $player|Add-Member network campus -Force
 $player|Add-Member osd669 $board -Force
 $player.dma_allowed=$board
 $player.transport='tcp'
 if($board){
  $target="root@$addr"
  $host669=$target
  $scpHost=if($addr.Contains(':')){"root@[$addr]"}else{$target}
  $player.ssh=$target
  & ssh.exe -n -o BatchMode=yes -o StrictHostKeyChecking=yes -o ConnectTimeout=6 $target 'if ss -H -lnt sport = :57101 | grep -q .; then exit 42; fi; test -S /dev/shm/osd669/hw/osd16.sock && systemctl is-active osd669'
  if($LASTEXITCODE -eq 42){throw 'FPGA 板游戏控制端口 57101 已被占用。请先停止旧服务器。若刚拔掉网线，旧隧道可能仍在等待超时，请稍后重试。无需重载 FPGA。'}
  if($LASTEXITCODE -eq 255){throw '请先使用 ssh root@板卡IP 核对主机指纹和密钥登录，再重试'}
  if($LASTEXITCODE -ne 0){
   $reload=Read-Host 'FPGA 未就绪。如果刚重启且没有其他实验，输入 LOAD 重新加载 SRAM（PCIe 会短暂断开，不写 Flash）'
   if($reload -cne 'LOAD'){throw '已取消加载'}
   & ssh.exe -n -o BatchMode=yes -o StrictHostKeyChecking=yes $target 'systemd-run --wait --collect --unit=osd669-reload /bin/bash /root/osd669/reload.sh'
   if($LASTEXITCODE -ne 0){throw '加载或回读自检失败，请检查板上日志'}
  }
  $links+=@{target=$target;inputPort=$player.input_port;videoPort=$player.local_video_port;dmaPort=$player.local_dma_port}
  continue
 }
 $target="$user@$addr"
 $player.ssh=$target
 $links+=@{target=$target;inputPort=$player.input_port;videoPort=$player.local_video_port}
}
$mutex=New-Object Threading.Mutex($false,'Local\BoundaryFPS.Stream.Backend')
try{$free=$mutex.WaitOne(0)}catch [System.Threading.AbandonedMutexException]{$free=$true}
if(!$free){throw '已有服务在运行，请先用Stop.cmd关闭并等几秒再启动'}
$mutex.ReleaseMutex();$mutex.Dispose()
if($useFpga){
$opts=@('-o','BatchMode=yes','-o','StrictHostKeyChecking=yes','-o','ConnectTimeout=6')
$stage=& ssh.exe -n @opts $host669 'mktemp -d /run/game-aim.XXXXXX'
if($LASTEXITCODE -or $stage -cnotmatch '^/run/game-aim\.[A-Za-z0-9]{6}$'){throw '无法准备测试目录'}
& scp.exe @opts .\aimboard.py ($scpHost + ":" + $stage + "/")
if($LASTEXITCODE){throw '上传失败'}
& ssh.exe -n @opts $host669 "cd $stage && chmod 755 . && chmod 644 aimboard.py && (systemctl stop game-aim669.service 2>/dev/null || true) && systemd-run --unit=game-aim669 --collect --uid=openEuler /usr/bin/python3 $stage/aimboard.py && sleep 1 && systemctl is-active game-aim669 && test -S /dev/shm/osd669/assist/osd16.sock"
if($LASTEXITCODE){throw '测试服务未启动'}
}
$cfg=Join-Path $run campus.json
$c|ConvertTo-Json -Depth 9|Set-Content $cfg -Encoding UTF8
$tunnels=@()
try{
 foreach($link in $links){
  if($link.dmaPort){Write-Host "正在建立 FPGA 板的连接，目标为 $($link.target)"}else{Write-Host "连接 $($link.target)，请在 SSH 窗口核对设备指纹并登录。"}
  $argsList=@('-N','-T','-o','ExitOnForwardFailure=yes','-o','ConnectTimeout=8','-o','ServerAliveInterval=4','-o','ServerAliveCountMax=3','-R',"127.0.0.1:57101:127.0.0.1:$($link.inputPort)",'-L',"127.0.0.1:$($link.videoPort):127.0.0.1:57111",$link.target)
  if($link.dmaPort){
   $argsList=@('-o','BatchMode=yes','-o','StrictHostKeyChecking=yes','-L',"127.0.0.1:$($link.dmaPort):/dev/shm/osd669/assist/osd16.sock")+$argsList
  }
  $errLog=Join-Path $run "ssh-$($link.videoPort).log"
  if($link.dmaPort){
   Set-Content -LiteralPath $errLog -Value '' -Encoding ASCII
   $argsList=@('-E',('"' + $errLog + '"'))+$argsList
  }
  $window=if($link.dmaPort){'Hidden'}else{'Normal'}
  $proc=Start-Process ssh.exe -ArgumentList $argsList -WindowStyle $window -PassThru
  $tunnels+=$proc
  $limit=(Get-Date).AddSeconds(120)
  do{
   Start-Sleep -Milliseconds 500
   if($proc.HasExited){
    $detail=if($link.dmaPort){Get-Content -LiteralPath $errLog -Tail 4 -Encoding UTF8}else{'请核对 SSH 窗口中的登录信息'}
    throw "游戏隧道建立失败，SSH 退出码 $($proc.ExitCode)。$detail"
   }
   if((Get-Date) -gt $limit){throw "等待 SSH 监听本机视频端口 $($link.videoPort) 超过 120 秒，请检查登录状态和端口占用。"}
  }until(Get-NetTCPConnection -State Listen -LocalPort $link.videoPort -OwningProcess $proc.Id -ErrorAction SilentlyContinue)
 }
 if($m -eq '2'){Write-Host '两台香橙派均打开普通客户端，保持此窗口开启。'}elseif($m -in '5','7'){Write-Host '双人连接已就绪。玩家 1 在 FPGA 板上打开 FPGA 校园网客户端，进场后按 P 切换。玩家 2 打开普通校园网客户端。请保持服务器窗口开启。'}
 elseif($useFpga){Write-Host '请在 FPGA 板上打开 FPGA 校园网客户端，进场后按 P 切换。'}
 else{Write-Host '隧道已就绪。保持窗口打开，在香橙派点击校园网图标。退出请运行Stop.cmd。'}
 & "$PSScriptRoot\server-backend.ps1" -ConfigPath $cfg
}finally{foreach($t in $tunnels){if(!$t.HasExited){$t.Kill()}}}


