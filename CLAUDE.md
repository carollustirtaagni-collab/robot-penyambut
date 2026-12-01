# Jetson Nano — remote workspace

Claude runs on the Windows laptop. All Jetson work happens over SSH. Claude Code / VS Code Remote
cannot run ON the Jetson: Ubuntu 18.04 + glibc 2.27 is too old for them.

## Purpose: welcome robot (robot penyambut) media player
- PS4 controller → (Bluetooth) ESP32. ESP32 → UART → STM32 Discovery (drives the actuators).
  ESP32 → USB serial → Jetson: commands to play pre-made video + sound on the robot's screen.
- Jetson keeps the **desktop GUI** (graphical.target), do NOT switch to headless.
- Autostart ON again since 2026-11-27 (was off 11-26..27); reboot test passed the same day (user). To disable: rename `~/.config/autostart/penyambut.desktop`
  to `.desktop.off` and `pkill -f run.sh; pkill -f penyambut.py`. 2026-11-26: idle loop fixed (restart on EOS; seek-after-EOS froze after 1 loop),
  run.sh filters NVIDIA log spam + rotates log at 5 MB, `siapkan_video.sh <input> <nama>` converts any video to
  1024x600 letterboxed 30 fps (nv3dsink stretches, ignores set_render_rectangle). `~/media/1.mp4` = user's ✕ video.
- **2026-11-27 mode suara**: videos are silent loops, buttons only play sounds on top. `PLAY <n>` = sound
  `~/media/suara/<n>.(wav|mp3|ogg)` (video keeps looping, new sound cuts the old one); `STOP` = loop `idle.mp4`
  (= user's "loop 1", R3 failsafe); `VIDEO <name>` = loop `<name>.mp4` (L3 → `loop2.mp4`). STOP (R3) ends the running
  sound (sound pipeline → NULL, never a mute); VIDEO (L3) leaves it playing (user's request). run.sh forces the USB card as default sink, unmuted, 100% (on 2026-11-27
  Pulse had fallen back to the unconnected onboard `platform-sound` sink → no sound).
  Buttons → visual: ✕1 □2 △3 ○4 R1=5 R2=6 L1=7 L2=8 (sounds = UKSW Dies Natalis narrations), R3=9, L3=10.
  Player tested on the Jetson via a pty. Both ESP32s uploaded 2026-11-27; kontrol: all 10 buttons verified with the
  PS4. Full chain verified by the user 2026-11-27 (sounds audible, R3 stops sound, L3 switches video).
- **2026-12-01 tema Natal: ACTIVE** (natal.on present): event over; user wants no controller, 1 silent video loop +
  Christmas songs. `touch ~/proyek/penyambut/natal.on` → run.sh sets MEDIA_DIR=~/media-natal LAGU_DIR=~/media-natal/lagu:
  loops `~/media-natal/idle.mp4`, plays every song in `lagu/` in name order then wraps (folder re-read per song,
  broken files skipped), serial ignored. `rm natal.on` = back to controller mode. Tested with placeholder songs.
  Media: idle.mp4 = selamat-natal.mp4 (30 s); lagu/1-natal.MP3 (137 MB, 1 h 35 min). Add songs: copy as-is to lagu/;
  new video: `OUT_DIR=~/media-natal siapkan_video.sh <file> idle`.
- Player: `penyambut/` → Jetson `~/proyek/penyambut/`. Media in `~/media/` (115200 baud, /dev/ttyUSB0). Autostart: `~/.config/autostart/penyambut.desktop`
  → `run.sh` (restart loop, log `penyambut.log`). Self-check: `python3 penyambut.py --demo`.
  Gotchas: nvoverlaysink hangs on the 2nd clip → nv3dsink drawing into a GTK fullscreen window. Screen 1024x600.
  Autologin (gdm3) on; screen lock/idle disabled via gsettings. Test clips with tones: `~/media-test/`.
- ESP32 sketches: `esp32/`. Robot = DevKitC V4 WiFi MAC 68:25:DD:E7:E1:04. Kontrol (remote) since 2026-11-25 =
  WiFi MAC 88:57:21:8E:4A:8C (the other programmer's old controller board; BT = WiFi+2). Old kontrol 80:F3:DA:42:EB:18
  is retired (still has kontrol firmware; robot ignores it). Changing the remote = edit KONTROL_MAC in esp32_robot,
  re-upload robot, upload esp32_kontrol to the new board, re-pair PS4. Identify boards by `esptool read-mac`.
  `esp32_kontrol`: core `esp32-bluepad32:esp32` 4.1.0 (NOT esp32:esp32). PS4 allowlist 8C:41:F2:83:74:41 (since 2026-11-27; old stick BD:4D:DF:9D:66:E5 removed), D-pad,
  L-stick Y = maju, R-stick X = rotasi, ✕○□△ = visual 1-4; Packet struct with seq counter.
  `esp32_robot`: core esp32:esp32 3.3.12. ESP-NOW ch 11, LR OFF (since 2026-11-28: ch 1 + LR gave 17-40 pkt/s with dropouts in a room of ~1000 people next to router "551" on ch 1; after: 0 fail, user confirmed no lag in the full room; kontrol sends only when the previous packet finished = no stale queue) from kontrol only → Serial2 GPIO17 TX/16 RX 115200 `M <dpad> <maju> <rotasi>` @50 Hz (dpad bits 1 atas, 2 bawah,
  4 kanan, 8 kiri; failsafe `M 0 0 0` after 300 ms) and USB `PLAY 1..4` to Jetson; debug lines start with `#`.
  Re-verified after the role swap 2026-11-20: PS4 re-paired, ~50 pkt/s 0 fail, dpad/maju/rotasi/PLAY ok.
  Laptop ports then: kontrol COM4, robot COM6 (may change). Failsafe verified: kontrol held in reset → robot
  "link HILANG -> M 0 0 0" within 0.3 s, recovers on its own. Kontrol also checks the PS4 MAC itself (disconnects others).
  Serial monitor tip: open ports with dtr=rts=False, otherwise opening resets the board.
  Full chain verified 2026-11-20: PS4 → kontrol → ESP-NOW → robot ESP32 (CP2102, /dev/ttyUSB0 on Jetson) →
  player switches clips instantly, back to idle at clip end. `~/media` holds labelled test clips idle/1-4 (with tones).
  Audio: USB sound card C-Media 0d8c:0014 (ALSA card 2) = PulseAudio default sink (auto), player stream goes there.
  Sink volume set to 100% on 2026-11-25 (46% was inaudible); speaker on the GREEN/headphone jack. Volume knob = speaker.
  Not yet: real video content (re-enable autostart only once the real videos are in ~/media).
- STM32F4 Discovery (omni 4 roda): `stm32/stm32_receiver/` = our version of altilize/Greeter-Robot-Microcontroller
  `stm32_receiver` (motor pins, omni kinematics, 300 ms failsafe unchanged; ramp unchanged 333/667 PWM/s; 2026-11-27 wheel lag was the old PS4 stick, not the ramp); only the parser now reads
  `M <dpad> <maju> <rotasi>` (Y = maju·100%, Z = rotasi·60%, D-pad 40 PWM overrides; X/strafe only from D-pad).
  FQBN `STMicroelectronics:stm32:Disco:pnum=DISCO_F407VG,usb=CDCgen,upload_method=swdMethod` (onboard ST-LINK,
  STM32CubeProgrammer installed). Flashed 2026-11-25; data path verified (50 Hz, err=0, X/Y/Z + wheel PWM correct
  for every input); physical wheel directions confirmed correct by the user 2026-11-26. Debug = USB CDC on the micro-USB
  (CN5, showed up as COM11), NOT the ST-LINK VCP; it only sends while the host sets DTR (pyserial dtr=True). Previous firmware backup: `stm32/backup/firmware_lama_2026-11-25.bin` (1 MB @0x08000000).
  `stm32/Greeter-Robot-Microcontroller/` = untouched clone of the other programmer's repo (reference only; their
  ESP32 sketches use a different protocol `X,Y,Z` / `BTN:PLAY n` and are NOT used).
- 2026-11-25: after mounting in the robot + switching to barrel jack, Jetson stuck at NVIDIA logo once; fixed by
  reseating the microSD (same as the earlier mmcblk0 -110). Weak point = SD seating; secure it before events.

## Access
- `ssh jetson` → r2c@100.95.91.1 (Tailscale, stable IP, works from any network). Key auth, no password.
  Alias lives in `C:\Users\USER\.ssh\config`. LAN fallback: `ssh jetson-lan` (10.226.93.64 on WiFi "551" since 2026-11-28, was 172.11.6.128; DHCP, may change;
  check `ip -br -4 addr` on the Jetson). Laptop Tailscale sometimes goes "offline" after a network change →
  user reconnects from the tray icon.
- Multi-line remote commands: use the Bash tool with a heredoc to avoid PowerShell quoting breakage:
  `ssh jetson bash -s <<'EOF' ... EOF`. The "post-quantum key exchange" warning from Git Bash ssh is harmless.
- **sudo needs the user's password.** Claude must not type it: give the user the exact command to run
  themselves (in `ssh jetson` or on the Jetson terminal).

## Workflow
- Source of truth: this folder on the laptop (`D:\02-proyek\jetson-nano\<proyek>\`). Edit here.
- Deploy: `scp -r <proyek> jetson:~/proyek/`, then run with `ssh jetson "cd ~/proyek/<proyek> && python3 main.py"`.
- Long-running jobs: run detached (`nohup ... > log.txt 2>&1 &` or `tmux`) so a dropped SSH doesn't kill them.

## Hardware
- NVIDIA Jetson Nano Developer Kit **B01** 4 GB (carrier P3450, module P3448-0000, SD-card boot).
- microSD: SanDisk Extreme 128 GB A2, rootfs 118 GB.
- Power (since 2026-11-25, in the robot): barrel jack **5V only (never >5V)**, J48 jumper ON. Still **5W mode**
  (nvpmodel -m 1) on purpose: video decode only needs ~20% CPU, 5W = less heat and more power margin.
  Input voltage (needs sudo): `sudo cat /sys/devices/50000000.host1x/546c0000.i2c/i2c-6/6-0040/iio:device0/in_voltage0_input` (mV, POM_5V_IN).
- No built-in Wi-Fi; uses a USB Wi-Fi dongle (wlan0).
- I/O: `/dev/i2c-0..8`, UART `/dev/ttyTHS1` (40-pin header pins 8/10), user `r2c` is in groups gpio, i2c, video,
  dialout (added 2026-11-19).

## Software (JetPack 4.6.x / L4T **R32.7.6**, kernel 4.9.337-tegra — apt-upgraded from 32.7.1 on 2026-11-19; final line for Nano)
- Ubuntu 18.04.6, Python **3.6.9**, CUDA 10.2, cuDNN 8.2.1, TensorRT 8.2.1, OpenCV 4.1.1 (with CUDA, preinstalled).
- pip3 + jetson-stats (`jtop`) installed. Many modern packages dropped Python 3.6:
  pin old versions. PyTorch must be NVIDIA's JetPack 4.6 wheel, not PyPI.
- RAM 4 GB shared CPU/GPU: watch with `jtop`/`tegrastats`. Swap: zram 2×989M + `/swapfile` 4 GB (in fstab).
- One-time tuning script: `setup/setup_optimize.sh` (already run).

## Recovery notes (if it ever stops booting)
- Stuck on NVIDIA logo → QSPI firmware mismatch. Fix: jumper FC REC↔GND (J50, under module), micro-USB to
  a Linux host, run `D:\07-installer\jetson-nano-flash\flash_qspi.sh` from Ubuntu live USB (L4T R32.7.1 package
  is in `D:\07-installer\jetson-nano\`). Windows sees recovery mode as device "APX" (USB 0955:7F21).
  NOTE: QSPI is now 32.7.6 (updated by apt). Flashing QSPI 32.7.1 only matches a freshly reflashed 32.7.1 SD;
  for the current SD use the R32.7.6 L4T package instead.
- Kernel log `mmcblk0: error -110` → reseat microSD / check power.
- Reflash SD from Windows (admin): `D:\07-installer\jetson-nano-flash\flash.ps1 -Disk <n>`
  (image `D:\07-installer\jetson-nano\jetson-nano-jp461-sd-card-image.zip`, verifies by read-back).
- Tailscale node key: disable key expiry for `r2c-desktop` in the admin console, or it drops off after 180 days.
