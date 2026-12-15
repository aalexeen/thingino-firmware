# Wyze Cam v4 on the mainline 7.4 kernel

Profile: `configs/cameras-exp/wyze_cam4_t41nq_os04d10_atbm6062s_k7`
(T41NQ, OS04D10 sensor, ATBM6062S Wi-Fi on SDIO, 16 MB NOR).

State on 2026-12-15: two cameras have run 7.4.0-rc6 of the `ingenic-7.4`
kernel branch. The first has been on it since 2026-12-14 and did a night of
continuous recording; the second was flashed from factory firmware straight
to this build. What follows is what the profile needs, what was measured,
how the cameras were flashed without a serial console, and what is still
open.

## What the profile needs

| Change | Why |
|---|---|
| `0900-…-describe-MSC1-for-SDIO-Wi-Fi.patch` | the generic T41 board had no `&msc1`, so no Wi-Fi host |
| `0901-…-add-the-IPU-and-draw-box-nodes.patch`, `ipu-t41` in the module list | libimp's OSD goes through `/dev/ipu` |
| `package/ingenic-sdk/0012` | the OS04D10 sensor driver for 7.x |
| `package/ingenic-sdk/0013` | the T41's IPU and draw-box (`ipu-t41.ko`), from the vendor 4.4.94 kernel |
| `package/ingenic-sdk/0014` | main stream at half rate after boot, see below |
| `package/ingenic-sdk/0015`…`0021` | the ISP adapter sleeping, or leaking, under the firmware's locks |
| `CONFIG_PREEMPT=y` in `t41.generic.config` | as the vendor 4.4.94 kernel; see below |
| the profile, with `S29sdcard-fix` in its overlay | see "Card slot" |

```sh
GROUP=exp CAMERA=wyze_cam4_t41nq_os04d10_atbm6062s_k7 ./build-container.sh cleanbuild
```

A change to the profile's `thingino.json` is not picked up by an incremental
build; use `cleanbuild`. The images that were tested had the exFAT change
for 7.x (pull request 2593) merged in as well.

## Main stream at 12.5 fps after boot

Without `0014` and with `CONFIG_PREEMPT_VOLUNTARY` the main stream ran at
12.5 fps after every cold boot (7 of 7), and at 25 fps after a restart of the
streamer.

The ISP firmware object (`libt41-firmware.fw`) reads the scaler's queue of
finished buffers to the end for channel 1, but takes exactly one entry per
"frame done" interrupt for channels 0 and 2. When two frames of channel 0
finish before one pass of the handler, one entry stays in the queue for good:
the handler reports the frame before last on every pass, and with two buffers
the channel runs at half rate until the stream is restarted. The status
register of the channel 0 queue (`0x133f017c`) then shows one entry too many
in every sample.

The firmware requests the `isp-m0` interrupt with `IRQF_ONESHOT`, so the line
stays masked until its thread has run, and under `CONFIG_PREEMPT_VOLUNTARY`
that thread cannot preempt kernel code; after boot that code is XZ
decompression of squashfs blocks, 20 to 65 ms at a time. The vendor kernel is
built with `CONFIG_PREEMPT=y` and does not show the defect.

`0014` wraps the interrupt handler in the open adapter (`tx-isp-abi.c`) and
leaves only the newest entry in the queues of channels 0 and 2 before the
firmware runs, as the firmware does for channel 1 itself. Module parameters
in `/sys/module/tx_isp_t41/parameters/`: `msca_fifo_fix` (switch),
`msca_fifo_drained`, `msca_fifo_seen`, `msca_fifo_mismatch`.

## Measured

Frames are counted as the sum of `buf_qcnt` of a channel in
`/proc/jz/isp/isp-fs` over 10 s. The sensor's nominal rate is 24.9865 fps.

First camera, night of 2026-12-14, 8 h 58 min, recording to the card:

| | |
|---|---|
| Frames per 10 s, 106 samples | 248 to 253 on both channels |
| Recorder | 108 segments of 300 s in a row |
| Kernel log after second 51 | empty: no BUG, Oops or WARNING |
| `msca_fifo_drained`, `msca_fifo_mismatch`, `lock_leaks` | 0 |
| Memory available | 12.2 to 12.8 MB, level |

Second camera, 2026-12-15, flashed from factory firmware, default settings:

| | |
|---|---|
| Sensor, flash, Wi-Fi | `os04d10 chip found @ 0x3c`, JEDEC `5e4018`, `chipver=0x5a` |
| First boot, no saved settings | on Wi-Fi and SSH 43 s after the kernel started |
| Frames per 10 s, first boot | 250/250, 250/250, 251/250 (main/sub) |
| Frames per 10 s, after a reboot | 250/251, 250/251, 250/250 |
| Kernel log | no BUG, Oops or WARNING |
| Card, 32 GB SDHC | found 1.5 s into the boot |
| Memory | 58.6 MB for Linux, 27.7 MB available with no recording |

On the second camera the card was unmounted and pulled out while the camera
ran. A direct read of the card that was no longer there failed with an I/O
error (`mmc0: tried to HW reset card, got error -145`). In that moment the
channel 0 queue held two entries once; the adapter dropped the older one
(`msca_fifo_drained=1,0,0`) and both channels stayed at 250 to 251 frames per
10 s. This is the path of `0014` taken on hardware with full preemption on.

Also seen on the first camera: sensor at 2560x1440, HEVC main and 640x360 sub
over RTSP, OSD on both streams, AAC-LC capture, an AX88772C USB adapter as
`eth0`, a 512 GB card (exFAT and FAT32), in-kernel WireGuard, IR LEDs and the
day/night switch.

## Open

- One frame of the main channel is lost about every 100 s when cron starts
  several scripts in the same second: the `rvd` thread that returns the ISP
  buffer gets the CPU too late. With the `rvd` threads at nice -15 there was
  none in 540 s. Not fixed.
- One kernel fault in the `Encoder-0` thread (`epc=ra=0x1`) after 593 s of
  uptime on 2026-12-14, before `0015`…`0021`. Not seen again; cause not found.
- The kernel did not notice the card being pulled out: `mmcblk0` stayed until
  the read above. Not looked into.
- `0018` and `0019` cover paths that did not run on the hardware; they were
  exercised in QEMU only, with `CONFIG_DEBUG_ATOMIC_SLEEP`.
- Not tested: speaker and two-way audio, motion detection, the setup portal's
  access point on hardware (it comes up in QEMU), runs of days.

## Pins

Read from the camera under the vendor 4.4.94 kernel and checked by driving
them:

| Pin | Finding |
|---|---|
| GPIO 61 (PB29) | card slot supply, active low: high stops the card |
| GPIO 59 (PB27) | kept low by 4.4; high for 5 s changes neither the card nor Wi-Fi; purpose not found |
| GPIO 58 (PB26) | card detect |
| PC2..PC7, function 0 | MSC1, the Wi-Fi module |
| PA12, PA13 function 1 | I2C0, the sensor at 0x3c |
| PA15 function 1 | sensor MCLK, 24 MHz |
| PB23, PB24 function 0 | UART1, the console, 115200 8N1 |

The profile names GPIO 59 as `gpio.wlan` only so that `thingino-kopt` enables
MSC1 and keeps the line low.

## Card slot

After a cold power-up a SanDisk 512 GB card is at times enumerated as
`SD032`, 30.6 MiB, with no partition. It happens under 4.4.94 and under 7.4.
One unbind and bind of the card host makes it enumerate as the SDXC card it
is. `S29sdcard-fix` in the profile's overlay does that before the automounter
runs. It is a workaround; the cause is not found. A 32 GB SDHC card did not
show it.

## Flashing without a serial console

Neither camera had a UART wired.

From Thingino on 4.4.94: `sysupgrade` to the 7.4 image and back was rehearsed
in QEMU (`scripts/qemu-dev`, with a card image), including the return of the
settings from the `backup` partition, and then done on the camera. The
partition layout changes (`2304k(kernel)`), so it is a full flash.

From factory firmware: the stock SD installer for this camera
(`wltechblog/thingino-installers`, `wyze-cam-4`) flashes whichever file on
the card has the name it expects for the sensor it detects. With
`thingino-wyze_cam4_t41nq_os04d10_atbm6062s.bin` replaced by the 7.4 image it
backed up the factory flash, wrote the image and verified it. A `uenv.txt` on
the same card with `wlan_ssid=` and `wlan_pass=` (a passphrase or the 64-digit
PSK) put the camera on Wi-Fi on its first boot, with no portal; SSH then
takes the build's default root password. The same card and image were run in
QEMU first (`up IMAGE --soc t41nq --sensor os04d10 --wifi-chip atbm6062s
--portal --wifi SSID:PASS --sd card.img --sd-cd PB26`).

`credentials_from_card` in `S38wpa_supplicant` reads `uenv.txt` once per
boot. A card that is mounted later than that leaves the camera in its portal;
a power cycle is another attempt.

The way back when a kernel does not reach the init scripts is a FAT32 card
with `autoupdate-full.bin`: the bootloader reads FAT only and writes the
whole image, environment included. When the camera's environment is kept
instead, compare `mtdparts`, `data_addr` and `data_size` of the image with
the camera's first: an image whose rootfs partition grew booted into a panic
loop with the old values.

A full flash wipes the overlay. Settings listed in `/etc/cfg-backup.list`
come back by themselves; anything else added to the camera has to be put
back by hand.
