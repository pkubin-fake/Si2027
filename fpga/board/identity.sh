# Sourced only by the deployment owned by root.
check_si_board(){
 local b=/sys/bus/pci/devices/0000:01:00.0
 [[ $(uname -m) == aarch64 && $(uname -r) == "$(cat /root/osd669/kernel)" ]] || return 1
 [[ $(cat /sys/class/net/eth0/address) == "$(cat /root/osd669/board.mac)" ]] || return 1
 [[ $(id -u openEuler) == 1200 && $(id -g openEuler) == 1200 ]] || return 1
 [[ $(cat "$b/vendor") == 0x22c2 && $(cat "$b/device") == 0x1100 ]] || return 1
 [[ -x /opt/Gowin/Programmer/bin/programmer_cli ]] || return 1
 (cd /root/osd669 && sha256sum --quiet -c installed.sha256) || return 1
}
check_si_board || { echo 'Board identity, kernel, programmer or checksum mismatch' >&2; exit 1; }
