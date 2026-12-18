# High-atomic reserve on a 60 MB camera: 4.4.94 with and without the patch

Evidence for thingino-firmware pull request #2592
("linux 4.4.94: no high-atomic reserve when 1% of the zone is below a pageblock").

Two Wyze Cam v4 (T41NQ, about 60 MB for Linux, zone Normal 15096 pages, 4 MB pageblocks,
`min_free_kbytes` 980) side by side on one access point, same master commit, one kernel with the
patch and one without. After two runs the firmware was swapped between the cameras.

## Files

- `atomic-failures.png` — share of failed `GFP_ATOMIC` requests of order 2 and 3, four runs.
- `memory-cost.png` — MemFree, Cached and the number of HighAtomic pageblocks in the same runs.
- `hatest/hatest.c`, `hatest/Makefile` — the test module (out-of-tree, built against the camera's
  kernel tree; nothing is written to flash).
- `sampler.sh` — what was read on the camera every 5 s (`/proc/meminfo`, `/proc/buddyinfo`,
  `/proc/pagetypeinfo`, `/proc/vmstat`, `/proc/hatest`) and every minute (recorder, Wi-Fi, card,
  CPU, network counters).
- `headroom-trial1.txt`, `headroom-trial2.txt` — the two tmpfs-fill trials.

## Load

Each camera streams RTSP to a reader, records to its SD card and serves a 1 GiB file from the card
over HTTP (5.3 MB/s over Wi-Fi), the two cameras in turn. Every 10 minutes 20 JPEG snapshots, every
30 minutes a Wi-Fi scan. The kernel log is followed through `/dev/kmsg`.

## Test module

`insmod hatest.ko period_ms=100 orders=0x0e hold=8 burst=1`: from a timer, one
`alloc_pages(GFP_ATOMIC | __GFP_NOWARN, order)` per tick, the order cycling through 1, 2, 3; the
blocks of the last 8 ticks (about 0.8 s) are held. Counters per order in `/proc/hatest`. This is the method of
the commit that introduced the reserve (0aaa29a56e4f), scaled down.

## Runs

| run | patch on | reserve on the unpatched kernel after |
|---|---|---|
| 1 | camera 2 | 51 min |
| 2, both rebooted | camera 2 | 39 min |
| 3, firmware swapped | camera 3 | 72 min |
| 4, both rebooted | camera 3 | 228 min |

The numbers are in the pull request comment.
