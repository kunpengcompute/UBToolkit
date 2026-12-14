#!/bin/bash
set -u
echo "start to run /opt/ubbase.sh" >> /var/log/messages

modprobe ubfi
modprobe ummu-core
modprobe ummu
modprobe ubus
modprobe hisi_ubus
modprobe ubase
modprobe ubl
modprobe unic
modprobe cdma
modprobe ubcore
modprobe uburma
modprobe ipourma tx_ring_size=16 rx_ring_size=32 page_level=16 ctp_sl=6
modprobe udma dfx_switch=1 jfc_arm_mode=2
modprobe ubagg
modprobe obmm mem_allocator_granu=2M
modprobe cis
modprobe sentry_reporter
modprobe sentry_remote_reporter
echo 0 > /proc/sys/kernel/numa_balancing
echo "success to run ubbase.sh" > /var/log/messages
