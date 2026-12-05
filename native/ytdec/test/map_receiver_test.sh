#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Host test of the central-display map receiver (map/map_receiver.cpp) with a fake AVB bridge that
# replays real stream-15 packets (test/map_fake/fake_avb.cpp) and a fake decoder
# (test/map_fake/decoder_msdk.h). Checks the state line the app shows the reason from, the frame
# file, that a join that fails is retried in the same process, heading-up's square disc, and that a
# picture already heading-up (flowing down the screen while the car heads east) is not turned again.
#
#   sh test/map_receiver_test.sh            (from native/ytdec; CXX as for make test)
set -eu
CXX=${CXX:-c++}
here=$(cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/run"
bin="$work/mytube-map-host"
$CXX -std=c++14 -O1 -Wall -Wextra -Werror -pthread \
    -I"$here/test/map_fake" -I"$here/src" -I"$here/map" \
    -DMAP_OUTPUT="\"$work/frame\"" -DMAP_STATUS_DIR="\"$work/run\"" -DMAP_REJOIN_S=2 \
    -DMAP_CODING="\"$work/coding\"" -DMAP_WOC_DIR="\"$work/woc\"" \
    -o "$bin" "$here/map/map_receiver.cpp" "$here/map/avb_source.cpp" "$here/map/rtp_h264.cpp" "$here/src/mgvf.cpp" \
    "$here/test/map_fake/fake_avb.cpp"
export FAKE_RTP="$here/test/data/stream15_start.rtp"

fails=0
# run <name> <seconds> <expected state> <frame: yes|no> [VAR=value ...]
run() {
    name=$1 secs=$2 want=$3 frame=$4
    shift 4
    rm -f "$work/frame" "$work/run/map-status"
    env "$@" "$bin" 2>"$work/err" &
    pid=$!
    sleep "$secs"
    got=$(sed -n 's/^state=\([a-z-]*\).*/\1/p' "$work/run/map-status" 2>/dev/null || true)
    if [ -f "$work/frame" ]; then have=yes; else have=no; fi
    alive=yes
    kill -0 "$pid" 2>/dev/null || alive=no
    kill "$pid" 2>/dev/null || true
    wait "$pid" 2>/dev/null || true
    if [ "$got" = "$want" ] && [ "$have" = "$frame" ] && [ "$alive" = yes ]; then
        echo "ok   $name: state=$got, frame file $have"
    else
        echo "FAIL $name: state=$got (want $want), frame file $have (want $frame), running $alive"
        sed 's/^/     /' "$work/err"
        fails=$((fails + 1))
    fi
}

run 'no stream from the phone'                3 no-stream   no  FAKE_SCENARIO=none
run 'stream starts after the join'            3 showing     yes FAKE_SCENARIO=full
run 'joined mid-stream: no SPS'               5 no-keyframe no  FAKE_SCENARIO=late
run 'mid-stream, then the phone reconnects'  13 showing     yes FAKE_SCENARIO=reconnect
run 'join fails: still retrying'              2 joining     no  FAKE_SCENARIO=full FAKE_JOIN_FAILS=1000
run 'join fails twice, then the stream starts' 5 showing    yes FAKE_SCENARIO=startup FAKE_JOIN_FAILS=2 FAKE_START_MS=2600
run 'joined, sees nothing: joins again'       5 showing     yes FAKE_SCENARIO=full FAKE_STALE_JOINS=1

# the status file is replaced whole and is readable by the app (0644)
FAKE_SCENARIO=none "$bin" 2>/dev/null & pid=$!
sleep 2
mode=$(stat -c %a "$work/run/map-status")
line=$(cat "$work/run/map-status")
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$mode" = 644 ] && echo "$line" | grep -Eq '^state=no-stream packets=0 nal=0 sps=0 pps=0 idr=0 frames=0 errors=0 rejoins=[01] ki=\? woc=none wocpk=0 up=north$'; then
    echo "ok   status file: 0644, one line: $line"
else
    echo "FAIL status file: mode $mode, line '$line'"; fails=$((fails + 1))
fi

# what else sees the stream: the cluster coding and waze-on-cluster's join and packets; with nothing
# received it joins again after 2 s, then 4 s (MAP_REJOIN_S=2 here)
python3 - "$work/coding" <<'PY'
import sys
b = bytearray(0x1030)
b[0x28] = 0x09
b[0x2c + 0x75a] = 9 << 1
open(sys.argv[1], 'wb').write(b)
PY
mkdir -p "$work/woc"
printf 'avb: joined media_transport.avb_streaming.15\nudp: listening on 127.0.0.1:20557\nfifo: reading x\nrtp: packets=4321 nals=4321 aus=10\n' > "$work/woc/probe.txt"
FAKE_SCENARIO=none "$bin" 2>/dev/null & pid=$!
sleep 7
line=$(cat "$work/run/map-status")
kill "$pid"; wait "$pid" 2>/dev/null || true
if echo "$line" | grep -Eq '^state=no-stream packets=0 .* rejoins=2 ki=9 woc=joined wocpk=4321 up=north$'; then
    echo "ok   coding, waze-on-cluster, joins again: $line"
else
    echo "FAIL coding, waze-on-cluster, joins again: '$line'"; fails=$((fails + 1))
fi
rm -rf "$work/coding" "$work/woc"

# the daemon's directory made after the receiver started (boot order): the line is written once it is there
rmdir "$work/run" 2>/dev/null || rm -rf "$work/run"
FAKE_SCENARIO=none "$bin" 2>/dev/null & pid=$!
sleep 2
mkdir -p "$work/run"
sleep 2
got=$(sed -n 's/^state=\([a-z-]*\).*/\1/p' "$work/run/map-status" 2>/dev/null || true)
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$got" = no-stream ]; then
    echo "ok   directory made later: state=$got written once it exists"
else
    echo "FAIL directory made later: state=$got"; fails=$((fails + 1))
fi

# a decoder that cannot start ends the process with its reason, for systemd to restart it
rm -f "$work/run/map-status"
set +e
FAKE_SCENARIO=full FAKE_DECODER_INIT_FAIL=1 timeout 5 "$bin" 2>/dev/null
code=$?
set -e
got=$(sed -n 's/^state=\([a-z-]*\).*/\1/p' "$work/run/map-status")
if [ "$code" = 1 ] && [ "$got" = decoder-init-failed ]; then
    echo "ok   decoder init failure: exit 1, state=$got"
else
    echo "FAIL decoder init failure: exit $code, state=$got"; fails=$((fails + 1))
fi

# heading-up (driveview-d's map-view line): the frame is the turned 480x480 disc, the heading eased in
# and said on the line; north-up again: the whole 1088x480 picture, the last one written again at once
# the line replaced whole, as driveview-d writes it (rename)
view() { printf '%s\n' "$1" > "$work/run/.view"; mv "$work/run/.view" "$work/run/map-view"; }
size() { python3 -c 'import struct,sys; b=open(sys.argv[1],"rb").read(16); print("%dx%d" % struct.unpack("<II", b[8:16]))' "$work/frame" 2>/dev/null || echo none; }
rm -f "$work/frame" "$work/run/map-status"
view 'up=heading deg=90'
FAKE_SCENARIO=full "$bin" 2>"$work/err" & pid=$!
sleep 3
s1=$(size); l1=$(cat "$work/run/map-status")
view 'up=heading deg=200'
sleep 2
l2=$(cat "$work/run/map-status")
view 'up=heading deg=-'
sleep 1.5
s3=$(size); l3=$(cat "$work/run/map-status")
view 'up=north'
sleep 1.5
s4=$(size); l4=$(cat "$work/run/map-status")
rm -f "$work/run/map-view"
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$s1" = 480x480 ] && echo "$l1" | grep -Eq '^state=showing .* up=heading deg=90 pic=north told=0$' \
   && echo "$l2" | grep -Eq ' up=heading deg=200 pic=north told=0$' && [ "$s3" = 480x480 ] && echo "$l3" | grep -Eq ' up=heading deg=- pic=north told=0$' \
   && [ "$s4" = 1088x480 ] && echo "$l4" | grep -Eq '^state=showing .* up=north$'; then
    echo "ok   heading-up: disc $s1 at 90, eased to 200, unknown heading held, north-up $s4"
else
    echo "FAIL heading-up: $s1 '$l1' / '$l2' / $s3 '$l3' / $s4 '$l4'"; sed 's/^/     /' "$work/err"; fails=$((fails + 1))
fi

# the phone's own heading-up (bird's-eye) view: driving east at 50 km/h the picture flows down, not
# left - after three seconds of that it is written whole, as sent; flowing left it stays turned
for flow in '0 30' '-30 0'; do
    rm -f "$work/frame" "$work/run/map-status"
    view 'up=heading deg=90 kmh=50'
    FAKE_SCENARIO=full FAKE_DECODER_FLOW="$flow" "$bin" 2>"$work/err" & pid=$!
    sleep 1.5
    s1=$(size)
    sleep 5.5
    s2=$(size); l2=$(cat "$work/run/map-status")
    rm -f "$work/run/map-view"
    kill "$pid"; wait "$pid" 2>/dev/null || true
    if [ "$flow" = '0 30' ]; then want=1088x480 pic=ahead; what="flowing down: heading-up already, shown as sent"
    else want=480x480 pic=north; what="flowing against the heading: north-up, turned"; fi
    if [ "$s1" = 480x480 ] && [ "$s2" = "$want" ] && echo "$l2" | grep -Eq " up=heading deg=90 pic=$pic told=[3-9]\$"; then
        echo "ok   $what: $s1 then $s2 ($l2)"
    else
        echo "FAIL $what: $s1 then $s2 '$l2'"; sed 's/^/     /' "$work/err"; fails=$((fails + 1))
    fi
done
# going slowly, or turning: nothing told
rm -f "$work/frame" "$work/run/map-status"
view 'up=heading deg=90 kmh=10'
FAKE_SCENARIO=full FAKE_DECODER_FLOW='0 30' "$bin" 2>"$work/err" & pid=$!
sleep 5
s1=$(size); l1=$(cat "$work/run/map-status")
rm -f "$work/run/map-view"
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$s1" = 480x480 ] && echo "$l1" | grep -Eq ' pic=north told=0$'; then
    echo "ok   at 10 km/h nothing told: still turned"
else
    echo "FAIL at 10 km/h: $s1 '$l1'"; fails=$((fails + 1))
fi

# 0.1.13, the app's half on the line (w=, h=): the turned frame is that size (filling the half), its line says
# so (fill=, car=, lbl=); a new size is taken at once; the bird's-eye view is that size too (cropped)
rm -f "$work/frame" "$work/run/map-status"
view 'up=heading deg=135 kmh=0 w=960 h=720 zoom=1.8'
FAKE_SCENARIO=full "$bin" 2>"$work/err" & pid=$!
sleep 3
s1=$(size); l1=$(cat "$work/run/map-status")
view 'up=heading deg=135 kmh=0 w=788 h=432 zoom=2.3'
sleep 2.5
s2=$(size); l2=$(cat "$work/run/map-status")
view 'up=north'
sleep 1.5
s3=$(size)
rm -f "$work/run/map-view"
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$s1" = 960x720 ] && echo "$l1" | grep -Eq '^state=showing .* up=heading deg=135 pic=north told=0 fill=960x720 car=0 lbl=[0-9]+$' \
   && [ "$s2" = 788x432 ] && echo "$l2" | grep -Eq ' fill=788x432 car=0 lbl=[0-9]+$' && [ "$s3" = 1088x480 ]; then
    echo "ok   filling the half: $s1, then $s2 at once, north-up $s3 ($l1)"
else
    echo "FAIL filling the half: $s1 '$l1' / $s2 '$l2' / $s3"; sed 's/^/     /' "$work/err"; fails=$((fails + 1))
fi
# MyTube 0.1.18: no heading yet (deg=-) with the half's size: the half filled north-up, then turned once it comes
rm -f "$work/frame" "$work/run/map-status"
view 'up=heading deg=- kmh=- w=960 h=720 zoom=1.8'
FAKE_SCENARIO=full "$bin" 2>"$work/err" & pid=$!
sleep 3
s1=$(size); l1=$(cat "$work/run/map-status")
view 'up=heading deg=90.0 kmh=50 w=960 h=720 zoom=1.8'
sleep 2
s2=$(size); l2=$(cat "$work/run/map-status")
rm -f "$work/run/map-view"
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$s1" = 960x720 ] && echo "$l1" | grep -Eq ' up=heading deg=- pic=north told=0 fill=960x720 ' \
   && [ "$s2" = 960x720 ] && echo "$l2" | grep -Eq ' up=heading deg=90 pic=north told=[0-9]+ fill=960x720 '; then
    echo "ok   no heading yet: the half filled north-up ($l1), then turned to 90"
else
    echo "FAIL no heading yet: $s1 '$l1' / $s2 '$l2'"; sed 's/^/     /' "$work/err"; fails=$((fails + 1))
fi
rm -f "$work/frame" "$work/run/map-status"
view 'up=heading deg=90 kmh=50 w=960 h=720 zoom=1.8'
FAKE_SCENARIO=full FAKE_DECODER_FLOW='0 30' "$bin" 2>"$work/err" & pid=$!
sleep 7
s1=$(size); l1=$(cat "$work/run/map-status")
rm -f "$work/run/map-view"
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$s1" = 960x720 ] && echo "$l1" | grep -Eq ' pic=ahead told=[3-9] fill=960x720 '; then
    echo "ok   bird's-eye view fills the half too: $s1 ($l1)"
else
    echo "FAIL bird's-eye view filled: $s1 '$l1'"; sed 's/^/     /' "$work/err"; fails=$((fails + 1))
fi
# a size out of bounds is not taken: the disc, as for an older app
rm -f "$work/frame" "$work/run/map-status"
view 'up=heading deg=90 w=5000 h=720'
FAKE_SCENARIO=full "$bin" 2>"$work/err" & pid=$!
sleep 3
s1=$(size); l1=$(cat "$work/run/map-status")
rm -f "$work/run/map-view"
kill "$pid"; wait "$pid" 2>/dev/null || true
if [ "$s1" = 480x480 ] && echo "$l1" | grep -Eq ' pic=north told=0$'; then
    echo "ok   a size out of bounds: the disc ($s1)"
else
    echo "FAIL a size out of bounds: $s1 '$l1'"; fails=$((fails + 1))
fi

[ "$fails" = 0 ] && echo "map_receiver_test: all checks passed" || { echo "map_receiver_test: $fails failed"; exit 1; }
