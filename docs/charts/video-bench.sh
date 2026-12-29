#!/bin/bash
# Measures 4K video encoding and decoding with ffmpeg, for the benchmark charts. Runs on macOS and Linux.
#
#   video-bench.sh prepare BBB.mp4 DIR    make the two test clips from Big Buck Bunny, once; copy DIR to every computer
#   video-bench.sh cpu DIR                libx264, libx265 and ffmpeg's own decoders
#   video-bench.sh videotoolbox DIR       VideoToolbox: a Mac's own video block, or a card's with WRAP="windfall video"
#   video-bench.sh drm DIR                HEVC decoding on a Raspberry Pi 5's video block, in Linux
#
# FRAMES: pictures to encode (600, or 240 on a CPU). RUNS: runs of each test, of which the best counts (2). FFMPEG: the ffmpeg to use.
set -euo pipefail

FFMPEG=${FFMPEG:-ffmpeg} WRAP=${WRAP:-} RUNS=${RUNS:-2}
RATE="-b:v 20M -g 120"
RAW_FRAMES=120 # 1.5 GB: has to stay in the file cache, or the disk is measured
CLIP_FRAMES=600

run() { $WRAP "$FFMPEG" -hide_banner -nostdin -y "$@"; }

# speed NAME FRAMES ARGS...: ffmpeg's whole run time, starting and stopping included
speed() {
  local name=$1 frames=$2 best= log i seconds; shift 2
  log=$(mktemp "${TMPDIR:-/tmp}/video-bench.XXXXXX")
  for ((i = 0; i < RUNS; i++)); do
    if ! run -v info -benchmark "$@" -f null - >"$log" 2>&1; then echo "$name: failed"; tail -5 "$log"; rm -f "$log"; return; fi
    if ! tr '\r' '\n' <"$log" | grep -q "frame= *$frames "; then echo "$name: not $frames pictures"; tail -5 "$log"; rm -f "$log"; return; fi
    seconds=$(sed -n 's/.*rtime=\([0-9.]*\)s.*/\1/p' "$log" | tail -1)
    best=$(awk -v a="$seconds" -v b="${best:-1e9}" 'BEGIN { print a < b ? a : b }')
  done
  rm -f "$log"
  awk -v n="$name" -v f="$frames" -v s="$best" 'BEGIN { printf "%-34s %8.1f fps  (%d pictures in %.2f s)\n", n, f / s, f, s }'
}

# encode NAME FORMAT ARGS...: the speed, then the quality of the first pictures
encode() {
  local name=$1 format=$2 out="$dir/quality.mp4"; shift 2
  speed "encode $name" "$frames" -stream_loop -1 "${raw[@]}" -frames:v "$frames" -pix_fmt "$format" "$@" $RATE
  if run -v error "${raw[@]}" -pix_fmt "$format" "$@" $RATE "$out"; then
    "$FFMPEG" -hide_banner -nostdin -i "$out" "${raw[@]}" -lavfi "[0:v]format=nv12,settb=AVTB[a];[1:v]settb=AVTB[b];[a][b]psnr" -f null - 2>&1 |
      sed -n 's/.*PSNR.*average:\([0-9.]*\).*/    PSNR \1 dB/p'
    echo "    $(($(wc -c <"$out") * 8 * 60 / RAW_FRAMES / 1000)) kbit/s"
  fi
  rm -f "$out"
}

what=${1:-}
case $what in
prepare)
  mkdir -p "$3"
  # The same ten seconds in both formats, 4K at 60 fps.
  for codec in libx264 libx265; do
    run -v error -ss 60 -i "$2" -frames:v $CLIP_FRAMES -an -vf scale=3840:2160 -pix_fmt yuv420p -c:v $codec -preset medium $RATE \
      -video_track_timescale 60000 "$3/clip-$codec.mp4"
  done
  ls -l "$3"; exit ;;
cpu | videotoolbox | drm) dir=$2 ;;
*) sed -n '2,/^set/p' "$0" | sed '$d;s/^# \{0,1\}//'; exit 1 ;;
esac

h264="$dir/clip-libx264.mp4" hevc="$dir/clip-libx265.mp4"
raw=(-f rawvideo -pix_fmt nv12 -s 3840x2160 -r 60 -i "$dir/raw.nv12")
if [ "$what" != drm ]; then
  [ -s "$dir/raw.nv12" ] || "$FFMPEG" -v error -nostdin -i "$h264" -frames:v $RAW_FRAMES -pix_fmt nv12 -f rawvideo "$dir/raw.nv12"
  cat "$dir/raw.nv12" >/dev/null
fi

"$FFMPEG" -hide_banner -version | head -1
case $what in
cpu)
  frames=${FRAMES:-240}
  encode "H.264, x264 medium" yuv420p -c:v libx264 -preset medium
  encode "H.264, x264 veryfast" yuv420p -c:v libx264 -preset veryfast
  encode "HEVC, x265 medium" yuv420p -c:v libx265 -preset medium -x265-params log-level=error
  encode "HEVC, x265 superfast" yuv420p -c:v libx265 -preset superfast -x265-params log-level=error
  speed "decode H.264, CPU" $CLIP_FRAMES -i "$h264"
  speed "decode HEVC, CPU" $CLIP_FRAMES -i "$hevc" ;;
videotoolbox)
  frames=${FRAMES:-600}
  encode "H.264, VideoToolbox" nv12 -c:v h264_videotoolbox
  encode "HEVC, VideoToolbox" nv12 -c:v hevc_videotoolbox
  # hwdownload fails on pictures from the CPU, so a silent fallback to ffmpeg's own decoder can't pass as the card.
  for codec in "H.264 $h264" "HEVC $hevc"; do
    speed "decode ${codec%% *}, VideoToolbox" $CLIP_FRAMES -hwaccel videotoolbox -hwaccel_output_format videotoolbox_vld \
      -i "${codec#* }" -vf hwdownload,format=nv12
  done ;;
drm)
  speed "decode HEVC, Pi 5 video block" $CLIP_FRAMES -hwaccel drm -hwaccel_output_format drm_prime -i "$hevc" ;;
esac
