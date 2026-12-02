#!/bin/bash
# Pre-creates the Advanced-output profile "bench" (MKV, tracks 1+2, 320x180@10, x264 ultrafast CRF 35) and selects it.
# OBS 32+ ignores SetProfileParameter(Output/Mode) at runtime, so the profile exists before OBS starts. usage: mkprofile.sh <obs config dir>
C=$1; P="$C/basic/profiles/bench"; mkdir -p "$P" /tmp/rec
cat > "$P/basic.ini" <<INI
[General]
Name=bench
[Video]
BaseCX=320
BaseCY=180
OutputCX=320
OutputCY=180
FPSType=0
FPSCommon=10
[Audio]
SampleRate=48000
ChannelSetup=Stereo
[Output]
Mode=Advanced
[AdvOut]
RecType=Standard
RecFormat2=mkv
RecEncoder=obs_x264
RecTracks=3
RecUseRescale=false
RecFilePath=/tmp/rec
TrackIndex=1
Encoder=obs_x264
Track1Bitrate=160
Track2Bitrate=160
INI
echo '{"preset":"ultrafast","rate_control":"CRF","crf":35}' > "$P/recordEncoder.json"
echo '{"preset":"ultrafast","rate_control":"CRF","crf":35}' > "$P/streamEncoder.json"
# OBS 32 keeps the selected profile in user.ini ([Basic]); OBS 31 in global.ini -> write both
for f in user.ini global.ini; do
  [ -f "$C/$f" ] || touch "$C/$f"
  python3 - "$C/$f" <<PY
import sys, configparser
p = sys.argv[1]; cp = configparser.ConfigParser(interpolation=None); cp.optionxform = str; cp.read(p)
if "Basic" not in cp: cp["Basic"] = {}
cp["Basic"]["Profile"] = "bench"; cp["Basic"]["ProfileDir"] = "bench"
cp.write(open(p, "w"), space_around_delimiters=False)
PY
done
