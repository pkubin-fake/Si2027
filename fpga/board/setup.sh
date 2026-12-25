#!/bin/bash
# No PCIe reset, module loading or FPGA programming here.
set -euo pipefail
cd "$(dirname "$0")/.."
die(){ echo "$*" >&2; exit 1; }
mode=${1:-check}
case "$mode" in check|build|install) ;; *) die 'Usage: bash board/setup.sh check|build|install';; esac
test -z "${PYTHONOPTIMIZE:-}" || die 'Disable PYTHONOPTIMIZE'
for tool in gcc g++ make strip modinfo python3 sha256sum insmod rmmod ss flock systemd-run fuser; do
 command -v "$tool" >/dev/null || die "Missing $tool"
done
[[ $(uname -m) == aarch64 && $(uname -r) == '5.10.0+' ]] || die 'Use the matching ARM64 lab image 5.10.0+'
[[ $(id -u openEuler) == 1200 && $(id -g openEuler) == 1200 ]] || die 'openEuler must be UID/GID 1200 on this image'
k=/lib/modules/$(uname -r)/build
[[ -f $k/Makefile && -s $k/Module.symvers ]] || die 'Missing matching kernel-devel'
dev=/sys/bus/pci/devices/0000:01:00.0
[[ $(cat "$dev/vendor") == 0x22c2 && $(cat "$dev/device") == 0x1100 ]] || die 'Unexpected PCIe endpoint'
test -x /opt/Gowin/Programmer/bin/programmer_cli || die 'Missing Gowin Programmer'
mac=$(cat /sys/class/net/eth0/address)
[[ "$mac" =~ ^([0-9a-f]{2}:){5}[0-9a-f]{2}$ ]] || die 'No eth0 identity'
sha256sum --quiet -c board/board.sha256
echo "CHECK PASS kernel=$(uname -r) eth0=$mac"
[[ $mode != check ]] || exit 0
if [[ $mode == build ]]; then
 [[ $EUID != 0 ]] || die 'Build as ordinary user'
 mkdir -p out
 make -C linux/driver mod
 cp linux/driver/gowin_demo.ko out/
 make -C board/status
 cp board/status/dma_concurrent_stress out/
 g++ -O2 -std=c++17 boardfine.cpp -o out/boardfine
 modinfo out/gowin_demo.ko | grep -E 'srcversion|vermagic'
 echo BUILD_OK
 exit 0
fi
[[ $EUID == 0 ]] || die 'Run install as administrator after reviewing the build'
[[ ! -e /root/osd669 && ! -L /root/osd669 ]] || die 'Existing deployment, refusing to overwrite'
[[ $(modinfo -F vermagic out/gowin_demo.ko) == "$(uname -r) "* ]] || die 'Wrong kernel module'
[[ -x out/boardfine && -x out/dma_concurrent_stress ]] || die 'Build first'
echo 'Verify physical model GW5AT-LV138PG484AC1/I0 and single matching cable 1 before continuing.'
read -r -p "Confirm board by entering eth0 MAC ($mac): " answer
[[ $answer == "$mac" ]] || die 'Cancelled'
umask 077
dst=$(mktemp -d /root/osd669-stage.XXXXXXXX)
install -m700 out/boardfine out/dma_concurrent_stress board/{identity,reload,sramfine}.sh "$dst/"
install -m600 out/gowin_demo.ko fine.fs original/impl/pnr/ao_0.fs "$dst/"
mkdir "$dst/fine"
install -m600 board/test669.py *.scene *.expected "$dst/fine/"
echo "$mac" > "$dst/board.mac"
uname -r > "$dst/kernel"
(cd "$dst"; sha256sum *.fs *.ko *.sh boardfine dma_concurrent_stress kernel board.mac fine/* > installed.sha256)
mv -Tn "$dst" /root/osd669
test ! -e "$dst"
echo 'INSTALL_OK. No hardware operation performed.'
