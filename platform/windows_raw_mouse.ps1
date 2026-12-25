param([string]$WindowToken = '', [switch]$SelfTest)
$ErrorActionPreference = 'Stop'
try {
    Add-Type -Path (Join-Path $PSScriptRoot 'windows_raw_mouse.cs') -ReferencedAssemblies System.Windows.Forms.dll,System.Drawing.dll,System.Core.dll
    if ($SelfTest) { [FpsRawMouseBridge]::SelfTest(); exit 0 }
    [FpsRawMouseBridge]::Run($WindowToken)
} catch {
    [Console]::Error.WriteLine($_.Exception.ToString())
    exit 1
}
