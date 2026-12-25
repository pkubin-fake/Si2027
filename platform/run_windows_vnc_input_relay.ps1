param(
    [Parameter(Mandatory=$true)][string]$Board,
    [int]$Port = 45456,
    [string]$WindowTitle = "MobaXterm"
)
$ErrorActionPreference = "Stop"
$source = Join-Path $PSScriptRoot "windows_vnc_input_relay.cs"
Add-Type -Path $source -ReferencedAssemblies System.Windows.Forms.dll,System.Drawing.dll,System.Core.dll,System.dll
[BoundaryVncInputRelay]::Run($Board, $Port, $WindowTitle)
