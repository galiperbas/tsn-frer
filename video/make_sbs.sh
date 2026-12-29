#!/bin/bash
# Side-by-side comparison video: left the receiver without FRER (reactive CNC), right the receiver with FRER.
# Usage: bash make_sbs.sh <reactive_rx.ts> <sent.ts> <t0_s> <outage_s> <disturbance_end_s> <out.mp4>
set -e
RX=$1; TX=$2; T0=$3; OUT_S=$4; BAD_END=$5; OUT=$6
F=/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf
FM=/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf
T1=$(python3 -c "print($T0+$OUT_S)")
S0=$(python3 -c "print($T0-0.5)")
D=2.5
LBL="drawtext=fontfile=$F:fontsize=22:fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=6:x=10:y=10"
TIM="drawtext=fontfile=$FM:fontsize=20:fontcolor=white:box=1:boxcolor=black@0.6:boxborderw=5:x=10:y=h-36:text='t = %{eif\:trunc(n/24)\:d}.%{eif\:mod(trunc(n*100/24)\,100)\:d\:2} s   frame %{n}'"
ffmpeg -v error -y -err_detect ignore_err -i "$RX" -err_detect ignore_err -i "$TX" -filter_complex "
 [0:v]fps=24,scale=640:360,setpts=PTS-STARTPTS,
   $LBL:text='NO FRER (reactive CNC)',$TIM,
   drawbox=x=0:y=0:w=iw:h=ih:color=red:t=12:enable='between(t,$T0,$T1)',
   drawtext=fontfile=$F:fontsize=26:fontcolor=white:box=1:boxcolor=red@0.85:boxborderw=8:x=(w-tw)/2:y=h/2-60:text='LINK FAILED - PACKET LOSS (175.6 ms)':enable='between(t,$T0,$T1)',
   drawtext=fontfile=$F:fontsize=20:fontcolor=black:box=1:boxcolor=yellow@0.85:boxborderw=6:x=(w-tw)/2:y=h-80:text='corrupted / frozen':enable='between(t,$T1,$BAD_END)'[a];
 [1:v]fps=24,scale=640:360,setpts=PTS-STARTPTS,
   $LBL:text='WITH FRER (802.1CB)',$TIM,
   drawbox=x=0:y=0:w=iw:h=ih:color=lime:t=12:enable='between(t,$T0,$T1)',
   drawtext=fontfile=$F:fontsize=26:fontcolor=black:box=1:boxcolor=lime@0.85:boxborderw=8:x=(w-tw)/2:y=h/2-60:text='LINK FAILED - SECOND PATH, NO LOSS':enable='between(t,$T0,$T1)'[b];
 [a][b]hstack=inputs=2,split[m1][m2];
 [m2]trim=start=$S0:duration=$D,setpts=4*(PTS-STARTPTS),
   drawtext=fontfile=$F:fontsize=24:fontcolor=white:box=1:boxcolor=blue@0.8:boxborderw=8:x=(w-tw)/2:y=60:text='REPLAY - 4x SLOWER'[slow];
 [m1][slow]concat=n=2:v=1:a=0,format=yuv420p[v]" \
 -map "[v]" -c:v libx264 -preset veryfast -crf 20 -r 24 "$OUT"
echo "written: $OUT"
