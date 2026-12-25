#!/bin/bash
set -euo pipefail
cd /root/osd669
D=/sys/bus/pci/devices/0000:01:00.0
app=/root/osd669/dma_concurrent_stress
orig=/root/osd669/ao_0.fs
exec 9>/run/lock/osd669-load
flock -n 9
echo "6eceff17731941f4e78816bf6215c071ceddfb9cadcd3172c246c4527cf8d727  $orig" |sha256sum -c -
echo "c10d4cce679c02a65a4242761174e055e6e9146aff235ea986c4cf179ee4ef13  fine.fs" |sha256sum -c -
source /root/osd669/identity.sh
check(){ grep -qx 0x22c2 "$D/vendor" && grep -qx 0x1100 "$D/device"; }
check
test -c /dev/gowin_pcie_demo
command -v fuser >/dev/null
if fuser /dev/gowin_pcie_demo; then exit 2; fi
"$app" --status |tee before.log
test "$(grep -c idle=yes before.log)" = 2
load(){
 if test -e "$D/remove";then echo 1 >"$D/remove"; sleep 2;fi
 /opt/Gowin/Programmer/bin/programmer_cli --cable-index 1 --device GW5AT-138B --operation_index 2 --fsFile "$1" >program.log 2>&1 || return 1
 grep -q Finished program.log || return 1
 sleep 5
 echo 1 >/sys/bus/pci/rescan
 for i in {1..15};do if test -r "$D/vendor" && check;then break;fi;sleep 1;done
 check || return 1
 insmod /root/osd669/gowin_demo.ko || return 1
 sleep 1
 "$app" --status |tee after.log && test "$(grep -c idle=yes after.log)" = 2
}
rmmod gowin_demo
if ! load "$PWD/fine.fs";then
 cp program.log failure.log
 if test -d /sys/module/gowin_demo;then rmmod gowin_demo;fi
 load "$orig"
 echo RESTORED
 exit 4
fi
echo READY
