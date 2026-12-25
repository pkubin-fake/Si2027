function ConvertTo-BoardAddress([string]$Value) {
 if ($Value.Trim() -notmatch '^(?:([a-zA-Z_][a-zA-Z_0-9-]*)@)?(\[[0-9a-fA-F:]+\]|[0-9a-fA-F:]+|(?:[0-9]{1,3}\.){3}[0-9]{1,3})(?:/([0-9]{1,3}))?$') {return}
 $login=$Matches[1];$s=$Matches[2].Trim('[',']');$bits=$Matches[3];$ip=$null
 if (!$s.Contains(':') -and !$s.Contains('.')) {return}
 if (![ipaddress]::TryParse($s,[ref]$ip) -or [ipaddress]::IsLoopback($ip)) {return}
 $b=$ip.GetAddressBytes()
 if ($b.Length -eq 4) {
  if ($b[0] -eq 0 -or $b[0] -ge 224 -or [int]$bits -gt 32 -or $s -ne $ip.ToString()) {return}
 } elseif (($b[0] -band 224) -ne 32 -and ($b[0] -band 254) -ne 252 -or [int]$bits -gt 128) {return}
 [PSCustomObject]@{Address=$ip.ToString();Login=$login}
}
