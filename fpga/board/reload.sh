#!/bin/bash
set -eu
cd /root/osd669
source /root/osd669/identity.sh
test ! -S /dev/shm/osd669/hw/osd16.sock
test ! -e /dev/shm/osd669/load-started
test ! -d /sys/module/gowin_demo
test ! -L /sys/bus/pci/devices/0000:01:00.0/driver
install -d -m700 -o openEuler -g openEuler /dev/shm/osd669
touch /dev/shm/osd669/load-started
insmod /root/osd669/gowin_demo.ko
sleep 1
bash sramfine.sh
systemd-run --unit=osd669 --collect --working-directory=/dev/shm/osd669 /root/osd669/boardfine --verified-lab-sram
sleep 1
cd fine
python3 test669.py mesh || { systemctl stop osd669; exit 1; }
