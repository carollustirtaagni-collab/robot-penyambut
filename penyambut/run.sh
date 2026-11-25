#!/bin/bash
# Started by the desktop autostart entry. Keeps the screen awake and restarts the player if it exits.
cd "$(dirname "$(readlink -f "$0")")"
xset s off s noblank -dpms 2>/dev/null
gsettings set org.gnome.desktop.session idle-delay 0 2>/dev/null
gsettings set org.gnome.desktop.screensaver lock-enabled false 2>/dev/null
while true; do
    # keep one old log; idle loops every few seconds, so cap it instead of filling the SD card
    [ "$(stat -c%s penyambut.log 2>/dev/null || echo 0)" -gt 5000000 ] && mv -f penyambut.log penyambut.log.1
    # drop NVIDIA decoder chatter printed on every clip start
    python3 penyambut.py 2>&1 | grep --line-buffered -vE 'NvMMLite|NVMEDIA|BlockType|Opening in BLOCKING|^$' >> penyambut.log
    sleep 2
done
