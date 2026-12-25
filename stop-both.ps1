$ErrorActionPreference='Stop'
$folders=@((Join-Path $PSScriptRoot 'runtime'))
foreach($folder in $folders){
 if(Test-Path -LiteralPath $folder -PathType Container){
  [IO.File]::WriteAllText((Join-Path $folder 'stop.requested'),'stop')
 }
}
Write-Host '已向当前版本发送停止请求，正在检查服务器状态。'
for($i=0;$i -lt 40;$i++){
 $busy=$false
 foreach($folder in $folders){
  $status=Join-Path $folder 'status.json'
  if(Test-Path -LiteralPath $status){
   try{$info=Get-Content -LiteralPath $status -Raw -Encoding UTF8|ConvertFrom-Json
    if($info.state -notin 'stopped','error' -and (Get-Item -LiteralPath $status).LastWriteTime -gt (Get-Date).AddSeconds(-45)){$busy=$true}
   }catch{$busy=$true}
  }
 }
 if(!$busy){Write-Host '未检测到仍在运行的游戏服务器。';Start-Sleep -Seconds 2;exit 0}
 Start-Sleep -Milliseconds 500
}
Write-Warning '仍未确认服务器退出，请检查服务器窗口。'
exit 1