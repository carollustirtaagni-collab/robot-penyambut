#!/bin/bash
# Convert any video (phone/WhatsApp, portrait or landscape) to what the player expects:
# 1024x600 with black borders (aspect kept), 30 fps, H.264 (HW encoder) + AAC stereo if the input has audio.
# nv3dsink can't keep aspect ratio itself, so this is done once per file instead of at play time.
# nvvidconv is pinned to the source size: otherwise it negotiates 1024x600 and stretches before videoscale pads.
# usage: siapkan_video.sh <input> <nama>   ->  ~/media/<nama>.mp4   (e.g. nama = idle, loop2)
#        OUT_DIR=~/media-natal siapkan_video.sh <input> idle   ->  video tema Natal
set -e
IN="$1"; NAME="$2"
W=${W:-1024}; H=${H:-600}  # screen size
[ -f "$IN" ] && [[ "$NAME" =~ ^[A-Za-z0-9_-]+$ ]] || { echo "usage: $0 <input> <nama>"; exit 1; }
OUT_DIR=${OUT_DIR:-$HOME/media}  # tema Natal: OUT_DIR=~/media-natal
OUT="$OUT_DIR/$NAME.mp4"; TMP="$OUT_DIR/.tmp_$NAME.mp4"

INFO=$(gst-discoverer-1.0 -v "$IN" 2>/dev/null)
SW=$(echo "$INFO" | grep -m1 -E '^\s+Width:' | awk '{print $2}')
SH=$(echo "$INFO" | grep -m1 -E '^\s+Height:' | awk '{print $2}')
[ -n "$SW" ] && [ -n "$SH" ] || { echo "GAGAL: tidak ada video di $IN"; exit 1; }
AUDIO=""
if echo "$INFO" | grep -q 'audio:'; then
    AUDIO="d. ! queue ! audioconvert ! audioresample ! audio/x-raw,rate=44100,channels=2 ! voaacenc bitrate=128000 ! aacparse ! m."
fi

gst-launch-1.0 -q -e filesrc location="$IN" ! decodebin name=d \
    d. ! queue ! nvvidconv ! video/x-raw,format=I420,width=$SW,height=$SH ! videoflip method=automatic \
       ! videoscale add-borders=true ! video/x-raw,width=$W,height=$H,pixel-aspect-ratio=1/1 \
       ! videorate ! video/x-raw,framerate=30/1 \
       ! nvvidconv ! 'video/x-raw(memory:NVMM)' ! nvv4l2h264enc bitrate=4000000 ! h264parse ! mp4mux name=m \
       ! filesink location="$TMP" \
    $AUDIO 2>&1 | grep -vE 'NvMMLite|NVMEDIA|BlockType|H264:|bBlitMode|Allocating|Opening in BLOCKING|^$' || true

gst-discoverer-1.0 "$TMP" 2>/dev/null | grep -q 'video:' || { echo "GAGAL konversi $IN"; rm -f "$TMP"; exit 1; }
mv -f "$TMP" "$OUT"  # atomic: the player never sees a half-written file
echo "OK $OUT ($(gst-discoverer-1.0 "$OUT" 2>/dev/null | grep Duration | xargs))"
