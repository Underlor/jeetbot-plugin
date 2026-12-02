#!/bin/bash
# Makes a 60 s test clip: a white flash and a 1 kHz click once a second, flash and click starting together.
# Play it in a media source to compare picture and sound by eye and by recording.
#
# usage: tools/gen_clapper.sh [out.mp4]      (default: clapper.mp4; needs ffmpeg)
set -eu
out=${1:-clapper.mp4}
ffmpeg -v error -y \
  -f lavfi -i "color=c=black:s=640x360:r=30:d=60" \
  -f lavfi -i "aevalsrc=0.8*sin(2*PI*1000*t)*lt(mod(t\,1)\,0.01):s=48000:c=mono:d=60" \
  -vf "drawbox=x=0:y=0:w=iw:h=ih:color=white:t=fill:enable='lt(mod(t,1),0.1)'" \
  -c:v libx264 -pix_fmt yuv420p -g 30 -c:a aac -b:a 128k -t 60 "$out"
echo "wrote $out"
