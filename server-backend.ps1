param([string]$ConfigPath='')
$ErrorActionPreference='Stop'
$Root=$PSScriptRoot
if(!$ConfigPath){$ConfigPath=Join-Path $Root 'config.json'}
$Run=Join-Path $Root 'runtime'
[void](New-Item -ItemType Directory -Path $Run -Force)
$guard=New-Object Threading.Mutex($false,'Local\BoundaryFPS.Stream.Backend')
if(!$guard.WaitOne(0)){exit 0}
$children=@();$supervisor=$null;$endpoints=@()
$config=Get-Content -LiteralPath $ConfigPath -Raw -Encoding UTF8 | ConvertFrom-Json
$profile=$config.profiles.($config.profile)
$stop=Join-Path $Run 'stop.requested'
Remove-Item -LiteralPath $stop -Force -ErrorAction SilentlyContinue
function Linux-Path([string]$path){return '/mnt/'+$path.Substring(0,1).ToLower()+$path.Substring(2).Replace('\','/')}
function Quote-NativeArgument([string]$value){
    # Windows CommandLineToArgvW escaping, including embedded quotes.
    $builder=New-Object Text.StringBuilder
    [void]$builder.Append([char]34)
    $slashes=0
    foreach($character in $value.ToCharArray()){
        if($character -eq [char]92){$slashes++;continue}
        if($character -eq [char]34){[void]$builder.Append([char]92,(2*$slashes+1))}
        else{[void]$builder.Append([char]92,$slashes)}
        [void]$builder.Append($character);$slashes=0
    }
    [void]$builder.Append([char]92,(2*$slashes))
    [void]$builder.Append([char]34)
    return $builder.ToString()
}
function Invoke-Ssh($p,[string]$command,[string]$tag){
    $arguments=@('-n','-T','-o','BatchMode=yes','-o','ConnectTimeout=4','-o','ServerAliveInterval=3','-o','ServerAliveCountMax=3',[string]$p.ssh,$command)
    $info=New-Object Diagnostics.ProcessStartInfo
    $info.FileName='ssh.exe'
    $info.Arguments=($arguments | ForEach-Object {Quote-NativeArgument $_}) -join ' '
    $info.UseShellExecute=$false;$info.CreateNoWindow=$true
    $info.RedirectStandardInput=$true;$info.RedirectStandardOutput=$true;$info.RedirectStandardError=$true
    $info.StandardOutputEncoding=[Text.Encoding]::UTF8;$info.StandardErrorEncoding=[Text.Encoding]::UTF8
    $process=New-Object Diagnostics.Process
    $process.StartInfo=$info
    try{
        [void]$process.Start();$nativeHandle=$process.Handle
        $process.StandardInput.Close()
        $stdout=$process.StandardOutput.ReadToEndAsync();$stderr=$process.StandardError.ReadToEndAsync()
        $timedOut=!$process.WaitForExit(20000)
        if($timedOut){$process.Kill()}
        $process.WaitForExit()
        $text=$stdout.GetAwaiter().GetResult()+$stderr.GetAwaiter().GetResult()
        if($timedOut){$text+="`nSSH_COMMAND_TIMEOUT: 20 seconds"}
        [IO.File]::WriteAllText((Join-Path $Run "$tag.out.log"),$text,(New-Object Text.UTF8Encoding($false)))
        return (!$timedOut -and $process.ExitCode -eq 0)
    }finally{$process.Dispose()}
}
function Start-Tunnel($p){
    $arguments=@('-n','-T','-N','-o','BatchMode=yes','-o','ConnectTimeout=4','-o','ExitOnForwardFailure=yes','-o','ServerAliveInterval=3','-o','ServerAliveCountMax=3','-R',"127.0.0.1:$($p.remote_control_port):127.0.0.1:$($p.input_port)")
    if($p.transport -eq 'tcp'){$arguments+=@('-L',"127.0.0.1:$($p.local_video_port):127.0.0.1:$($p.remote_video_port)")}
    if($p.id -eq 1 -and $p.dma_allowed){$arguments+=@('-L',"127.0.0.1:$($p.local_dma_port):/run/boundaryfps-dma-overlay.sock")}
    $arguments+=$p.ssh
    return Start-Process ssh.exe -ArgumentList $arguments -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $Run "tunnel-p$($p.id).out.log") -RedirectStandardError (Join-Path $Run "tunnel-p$($p.id).err.log")
}
function Deploy-Client($p){
    $identity=[int]$p.id;$folder=[string]$p.remote_dir
    if($folder -notmatch '^/home/[A-Za-z0-9_.-]+/[A-Za-z0-9_./-]+$'){throw 'Invalid application directory'}
    if($p.desktop_user -notmatch '^[A-Za-z0-9_-]+$'){throw 'Invalid desktop user'}
    if(!(Invoke-Ssh $p "mkdir -p $folder" "mkdir-p$identity")){return $false}
    $url=if($p.transport -eq 'tcp'){"tcp://127.0.0.1:$($p.remote_video_port)?listen=1&tcp_nodelay=1"}else{"udp://0.0.0.0:$($p.video_port)?fifo_size=8192&overrun_nonfatal=1&buffer_size=262144"}
    $client=@{id=$identity;desktop_user=$p.desktop_user;control_port=$p.remote_control_port;video_url=$url;display=$p.display;set_mode=[bool]$p.set_mode;display_mode=$profile.display_mode;args=@()}
    if($p.PSObject.Properties.Name -contains 'client_args'){$client.args=@($p.client_args)}
    if($p.PSObject.Properties.Name -contains 'xauthority'){$client.xauthority=$p.xauthority}
    $local=Join-Path $Run "client-p$identity.json"
    [IO.File]::WriteAllText($local,($client|ConvertTo-Json -Depth 6),(New-Object Text.UTF8Encoding($false)))
    $saved=$ErrorActionPreference
    try{
        $ErrorActionPreference='Continue'
        $reply=& scp.exe -q -o BatchMode=yes -o ConnectTimeout=4 (Join-Path $Root 'bin\stream_client.aarch64') (Join-Path $Root 'remote_client.py') $local "$($p.ssh):$folder/" 2>&1
        $uploadOk=$LASTEXITCODE -eq 0
        $reply | Out-File -LiteralPath (Join-Path $Run "deploy-p$identity.out.log") -Encoding UTF8
    }finally{$ErrorActionPreference=$saved}
    if(!$uploadOk){return $false}
    $prepare="mv -f $folder/stream_client.aarch64 $folder/stream_client; chmod 755 $folder/stream_client; chmod 644 $folder/remote_client.py $folder/client-p$identity.json; if [ "+'"$(id -u)"'+" = 0 ]; then systemctl stop boundaryfps-stream-client.service >/dev/null 2>&1 || true; chown $($p.desktop_user):$($p.desktop_user) $folder; fi; "
    if($p.transport -eq 'udp'){
        $rule='rule family="ipv4" source address="'+$config.host_ip+'/32" port port="'+$p.video_port+'" protocol="udp" accept'
        $prepare+="if [ "+'"$(id -u)"'+" = 0 ]; then firewall-cmd --query-rich-rule='$rule' >/dev/null 2>&1 || firewall-cmd --add-rich-rule='$rule'; fi; "
    }
    return Invoke-Ssh $p ($prepare+"python3 $folder/remote_client.py start $folder/client-p$identity.json") "start-p$identity"
}
try {
    if(@($config.players).Count -ne 2){throw 'Two player endpoints are required'}
    foreach($p in $config.players){
        if($config.mode -eq 'solo'){
            if($p.id -ne 1){continue}

        }
        if($p.ssh -notmatch '^[A-Za-z0-9_.@:\[\]-]+$'){throw 'Invalid SSH target'}
        if($p.id -eq 2 -and $p.dma_allowed){throw 'Player 2 cannot use DMA'}
        if($p.network -eq "campus"){continue} # interactive SSH tunnel managed by campus.ps1
        $endpoints+=@{p=$p;tunnel=$null;deployed=$false;nextTunnel=[datetime]::MinValue;nextDeploy=[datetime]::MinValue}
    }
    $supervisor=Start-Process wsl.exe -ArgumentList @('-e','python3',('"'+(Linux-Path $Root)+'/server.py"'),'--config',('"'+(Linux-Path $ConfigPath)+'"')) -WindowStyle Hidden -PassThru -RedirectStandardOutput (Join-Path $Run 'supervisor.out.log') -RedirectStandardError (Join-Path $Run 'supervisor.err.log')
    $children+=$supervisor
    while(!(Test-Path -LiteralPath $stop)){
        $supervisor.Refresh();if($supervisor.HasExited){break}
        foreach($endpoint in $endpoints){
            $p=$endpoint.p
            $restart=Join-Path $Run "restart-p$($p.id).requested"
            if(Test-Path -LiteralPath $restart){Remove-Item -LiteralPath $restart -Force;$endpoint.deployed=$false;$endpoint.nextDeploy=[datetime]::MinValue}
            if($endpoint.tunnel){$endpoint.tunnel.Refresh()}
            if((!$endpoint.tunnel -or $endpoint.tunnel.HasExited) -and (Get-Date) -ge $endpoint.nextTunnel){
                $endpoint.tunnel=Start-Tunnel $p;$children+=$endpoint.tunnel
                $endpoint.nextTunnel=(Get-Date).AddSeconds(5)
            }
            if(!$endpoint.deployed -and (Get-Date) -ge $endpoint.nextDeploy){
                $endpoint.deployed=Deploy-Client $p
                $endpoint.nextDeploy=(Get-Date).AddSeconds(8)
            }
        }
        Start-Sleep -Milliseconds 500
    }
} catch {
    $_ | Out-File -LiteralPath (Join-Path $Run 'backend-error.log') -Encoding UTF8
} finally {
    [IO.File]::WriteAllText($stop,'stop')
    if($supervisor){$supervisor.Refresh();if(!$supervisor.HasExited){[void]$supervisor.WaitForExit(12000)}}
    foreach($endpoint in $endpoints){
        if($endpoint.deployed){$p=$endpoint.p;[void](Invoke-Ssh $p "python3 $($p.remote_dir)/remote_client.py stop $($p.remote_dir)/client-p$($p.id).json" "stop-p$($p.id)")}
    }
    foreach($child in $children){$child.Refresh();if(!$child.HasExited){Stop-Process -Id $child.Id -ErrorAction SilentlyContinue}}
    $guard.ReleaseMutex();$guard.Dispose()
}


