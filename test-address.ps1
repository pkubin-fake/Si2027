. "$PSScriptRoot/address.ps1"
foreach($v in '192.168.50.100','openEuler@192.168.50.101/24','2001:db8::1','[2001:db8::2]/64','fd00::1'){if(!(ConvertTo-BoardAddress $v)){throw $v}}
foreach($v in '127.0.0.1','::1','fe80::1','0.0.0.0','999.1.1.1','example.org','1.1.1.1/64','x;echo bad'){if(ConvertTo-BoardAddress $v){throw $v}}
'Address checks PASS'
