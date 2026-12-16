# Runs on the camera through "ssh ... sh -s"; nothing is installed there.
# One sample every 5 s, each line tagged:
#   S uptime MemFree MemAvailable Buffers Cached Shmem Slab SReclaimable SUnreclaim Dirty Writeback AnonPages   (kB)
#   F free blocks of zone Normal per order 0..10 (/proc/buddyinfo)
#   T <migratetype> free blocks per order 0..10 (/proc/pagetypeinfo)
#   K pageblocks: Unmovable Movable Reclaimable HighAtomic
#   V selected /proc/vmstat counters (this kernel has no VM event counters: allocation failures
#     can be counted from the kernel log only)
#   H /proc/hatest when the test module is loaded: counters of its high-order atomic allocations
# and once a minute:
#   R recorder status (json)
#   W Wi-Fi signal
#   D epoch, card sectors, card mounted, min_free_kbytes, card kB used, card kB available
#   P kswapd0 utime stime (ticks), then the cpu line of /proc/stat: user nice system idle iowait irq softirq
#   N wlan0 rx_bytes rx_packets rx_errs rx_drop tx_bytes tx_packets tx_errs tx_drop,
#     Tcp RetransSegs InErrs, Ip InDiscards OutDiscards, softnet dropped (sum over CPUs, decimal)
n=0
while :; do
	echo "S $(cut -d' ' -f1 /proc/uptime) $(awk '{v[$1]=$2} END{print v["MemFree:"],v["MemAvailable:"],v["Buffers:"],v["Cached:"],v["Shmem:"],v["Slab:"],v["SReclaimable:"],v["SUnreclaim:"],v["Dirty:"],v["Writeback:"],v["AnonPages:"]}' /proc/meminfo)"
	awk '/zone +Normal/{printf "F"; for(i=5;i<=NF;i++) printf " %s",$i; print ""}' /proc/buddyinfo
	awk '/^Node +0, zone +Normal, type +(Unmovable|Movable|Reclaimable|HighAtomic) /{printf "T %s",$6; for(i=7;i<=NF;i++) printf " %s",$i; print ""}
	     /^Node +0, zone +Normal +[0-9]/{print "K",$5,$6,$7,$8}' /proc/pagetypeinfo
	echo "V $(awk '/^(nr_free_pages|nr_inactive_file|nr_active_file|nr_anon_pages|nr_slab_unreclaimable|nr_pages_scanned|nr_free_cma) /{printf "%s=%s ",$1,$2}' /proc/vmstat)"
	[ -r /proc/hatest ] && echo "H $(tr '\n' ' ' < /proc/hatest)"
	if [ $((n % 12)) -eq 0 ]; then
		echo "R $(raptorctl rmr status 2>/dev/null | cut -c1-700)"
		echo "W $(wpa_cli -i wlan0 signal_poll 2>/dev/null | tr '\n' ' ')"
		echo "D $(date -u +%s) $(cat /sys/block/mmcblk0/size 2>/dev/null) $(grep -c ' /mnt/mmcblk0p1 ' /proc/mounts) $(cat /proc/sys/vm/min_free_kbytes) $(df -k /mnt/mmcblk0p1 2>/dev/null | awk 'NR==2{print $3,$4}')"
		echo "P $(awk '{print $14,$15}' /proc/$(pidof kswapd0)/stat 2>/dev/null) $(awk '/^cpu /{print $2,$3,$4,$5,$6,$7,$8}' /proc/stat)"
		echo "N $(awk '/wlan0:/{sub(/^.*wlan0:/,""); print $1,$2,$3,$4,$9,$10,$11,$12}' /proc/net/dev) $(awk '/^Tcp:/&&h{for(i=1;i<=NF;i++) if(n[i]=="RetransSegs"||n[i]=="InErrs") printf "%s ",$i} /^Tcp:/&&!h{for(i=1;i<=NF;i++) n[i]=$i; h=1}' /proc/net/snmp)$(awk '/^Ip:/&&h{for(i=1;i<=NF;i++) if(n[i]=="InDiscards"||n[i]=="OutDiscards") printf "%s ",$i} /^Ip:/&&!h{for(i=1;i<=NF;i++) n[i]=$i; h=1}' /proc/net/snmp)$(s=0; while read -r a b c; do s=$((s + 0x$b)); done < /proc/net/softnet_stat; echo $s)"
	fi
	n=$((n + 1))
	sleep 5
done
