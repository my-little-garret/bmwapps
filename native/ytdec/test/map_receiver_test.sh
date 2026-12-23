#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Host test of the central-display map receiver (map/map_receiver.cpp) with a fake AVB bridge that
# replays real stream-15 packets (test/map_fake/fake_avb.cpp) and a fake decoder
# (test/map_fake/decoder_msdk.h). Checks the state line the app shows the reason from, the frame
# file, and that a join that fails is retried in the same process.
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
    -DMAP_CODING="\"$work/coding\"" -DMAP_WOC_DIR="\"$work/woc\"" -DMAP_WOC_COMPONENT="\"$work/woc-component.json\"" \
    -DMAP_PROC="\"$work/proc\"" \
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
if [ "$mode" = 644 ] && echo "$line" | grep -Eq '^state=no-stream packets=0 nal=0 sps=0 pps=0 idr=0 frames=0 errors=0 rejoins=[01] ki=\? woc=none wocpk=0 lost=0 drop=0 kf=off wocmap=none wocwhy=none wocver=\? src=\? view=\?$'; then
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
if echo "$line" | grep -Eq '^state=no-stream packets=0 .* rejoins=2 ki=9 woc=joined wocpk=4321 lost=0 drop=0 kf=off wocmap=none wocwhy=none wocver=\? src=\? view=\?$'; then
    echo "ok   coding, waze-on-cluster, joins again: $line"
else
    echo "FAIL coding, waze-on-cluster, joins again: '$line'"; fails=$((fails + 1))
fi
rm -rf "$work/coding" "$work/woc"

# 0.1.26 (service 0.1.20). field <line> <key>: a key's value in the status line
field() { echo "$1" | tr ' ' '\n' | sed -n "s/^$2=//p"; }
# check <name> <scenario> <seconds> <expected: a shell test on $line> [VAR=value ...]: runs, then evaluates
check() {
    name=$1 secs=$3 want=$4
    sc=$2
    shift 4
    rm -f "$work/frame" "$work/run/map-status"
    env FAKE_SCENARIO="$sc" "$@" "$bin" 2>"$work/err" & pid=$!
    sleep "$secs"
    line=$(cat "$work/run/map-status" 2>/dev/null || true)
    framed=no; [ -f "$work/frame" ] && framed=yes   # (the receiver removes it as it exits)
    kill "$pid" 2>/dev/null || true; wait "$pid" 2>/dev/null || true
    if eval "$want"; then
        echo "ok   $name: $line"
    else
        echo "FAIL $name: $line"; sed 's/^/     /' "$work/err"; fails=$((fails + 1))
    fi
}

# the phone's burst while the decode is held up for 1 s (the movie's decoder restarting on the GPU): the
# queue keeps it all (a socketpair kept ~185 packets: the rest lost, and the map smudged from then on)
check 'decode held up 1 s in a burst: nothing lost' burst 4 \
    '[ "$(field "$line" state)" = showing ] && [ "$(field "$line" lost)" = 0 ] && [ "$(field "$line" drop)" = 0 ] && [ "$(field "$line" frames)" -ge 1500 ]' \
    FAKE_DECODE_STALL_MS=1000

# without Maps on cluster's request folder (none, or before 0.16.10): kf=off, nothing written
mkdir -p "$work/woc"
check 'a lost packet, no request folder: counted, nothing asked' lossy 3 \
    '[ "$(field "$line" lost)" = 1 ] && [ "$(field "$line" kf)" = off ] && [ ! -e "$work/woc/keyframe/request" ]'

# with it: a loss asks the phone for a keyframe once (it answers; the loss is over)
mkdir -p "$work/woc/keyframe"
check 'a lost packet: one keyframe request, answered' lossy 4 \
    '[ "$(field "$line" lost)" = 1 ] && [ "$(field "$line" kf)" = 1 ] && [ "$(cat "$work/woc/keyframe/request")" = "keyframe 900000001" ] && grep -q "keyframe request seen" "$work/err" && [ ! -e "$work/woc/keyframe/.mytube-request.tmp" ]' \
    FAKE_KF_REQUEST="$work/woc/keyframe/request"
rm -f "$work/woc/keyframe/request"

# joined after the stream's start: asks at once, the phone's keyframe shows the map (no reconnect)
check 'joined mid-stream: asks for the start, shows the map' late 3 \
    '[ "$(field "$line" state)" = showing ] && [ "$(field "$line" kf)" = 1 ] && [ "$framed" = yes ]' \
    FAKE_KF_REQUEST="$work/woc/keyframe/request"
rm -f "$work/woc/keyframe/request"

# a phone that does not answer: asked again 2, 4 s on (3 requests in 7.5 s), not more often
check 'no answer: asked again 2 and 4 s later' late 8 \
    '[ "$(field "$line" state)" = no-keyframe ] && [ "$(field "$line" kf)" = 3 ]'
rm -rf "$work/woc/keyframe"

# 0.1.28: the folder is the account's Maps on cluster runs as (hmi_5000 on the car), not root's as 0.1.26 wanted.
# Needs root and an account to give it to: skipped without.
if [ "$(id -u)" = 0 ]; then
    mkdir -p "$work/woc/keyframe"; chown 5000 "$work/woc" "$work/woc/keyframe"
    check 'the request folder of Maps on cluster'"'"'s own account: asked' lossy 4 \
        '[ "$(field "$line" kf)" = 1 ] && grep -q "keyframe request seen" "$work/err"' FAKE_KF_REQUEST="$work/woc/keyframe/request"
    rm -f "$work/woc/keyframe/request"; chown 5001 "$work/woc/keyframe"
    check 'a request folder of another account: not used' lossy 3 '[ "$(field "$line" kf)" = off ] && [ ! -e "$work/woc/keyframe/request" ]'
    rm -rf "$work/woc/keyframe"
else
    echo "skip the request folder of another account (needs root)"
fi
mkdir -p "$work/woc/keyframe" "$work/elsewhere"
echo keep > "$work/elsewhere/file"; ln -s "$work/elsewhere/file" "$work/woc/keyframe/.mytube-request.tmp"
check 'a link left at the request'"'"'s temporary name: not followed' lossy 3 \
    '[ "$(field "$line" kf)" = 1 ] && [ "$(cat "$work/elsewhere/file")" = keep ] && [ "$(cat "$work/woc/keyframe/request")" = "keyframe 900000001" ] && [ ! -L "$work/woc/keyframe/request" ]' \
    FAKE_KF_REQUEST="$work/woc/keyframe/request"
rm -f "$work/woc/keyframe/request"
check 'the decoder gives the sequence up: a keyframe asked, the map back' full 5 \
    '[ "$(field "$line" state)" = showing ] && [ "$(field "$line" kf)" = 1 ] && [ "$(field "$line" src)" = 1088x480 ]' \
    FAKE_GIVE_UP_AT=20 FAKE_KF_REQUEST="$work/woc/keyframe/request"
rm -rf "$work/woc/keyframe"

# 0.1.28: the map is one area of the phone's picture (Maps on cluster 0.18.0+, view_area.h)
L="$work/woc/layouts"
mkdir -p "$L" "$work/proc/4242"
echo carplay > "$work/proc/4242/comm"
session() {   # as waze-on-cluster 0.20.0's preload writes it (wocpatch.c)
    printf 'woclayoutsession 1\npid 4242\ngen builtin\narea 0 1088 480 0 0 8 368 534 72 woc/map\narea 1 1920 720 0 0 1920 720 0 0 woc/panel\narea 2 1632 720 144 0 1000 560 316 80 my_app/wide\nend\n' > "$L/.s"
    mv "$L/.s" "$L/carplay.session"
}
session
check 'a 1920x720 picture: the map'"'"'s 1088x480 of it' full 3 \
    '[ "$(field "$line" state)" = showing ] && [ "$(field "$line" src)" = 1920x720 ] && [ "$(field "$line" view)" = 1088x480-0-0 ] && grep -q "area 1088x480+0+0 of 1920x720, before the sequence" "$work/err"' \
    FAKE_SOURCE=1920x720
check 'a 1088x480 picture with areas declared: whole' full 3 '[ "$(field "$line" src)" = 1088x480 ] && [ "$(field "$line" view)" = whole ]'
printf 'active 7 2 0\n' > "$L/carplay.active"
check 'another area active: that one' full 3 '[ "$(field "$line" view)" = 1632x720-144-0 ]' FAKE_SOURCE=1920x720
printf 'active 8 2 13\n' > "$L/carplay.active"
check 'an area the phone did not take: the first' full 3 '[ "$(field "$line" view)" = 1088x480-0-0 ]' FAKE_SOURCE=1920x720
rm -f "$L/carplay.active"
( sleep 2; printf 'active 9 2 0\n' > "$L/.a"; mv "$L/.a" "$L/carplay.active" ) &
check 'switched while the map shows' full 4 \
    '[ "$(field "$line" view)" = 1632x720-144-0 ] && grep -q "area 1632x720+144+0 of 1920x720, running" "$work/err"' FAKE_SOURCE=1920x720
rm -f "$L/carplay.active"
( sleep 2; rm -f "$L/carplay.session" ) &
check 'the file gone while carplay runs: its areas kept' full 4 '[ "$(field "$line" view)" = 1088x480-0-0 ]' FAKE_SOURCE=1920x720
check 'no session: whole' full 3 '[ "$(field "$line" view)" = whole ]' FAKE_SOURCE=1920x720
printf 'woclayoutsession 1\npid 4242\noff the render has no view socket\nend\n' > "$L/carplay.session"
check 'areas off: whole' full 3 '[ "$(field "$line" view)" = whole ]'
printf 'woclayoutsession 1\npid 4242\ngen x\narea 0 1088 480 1000 0 8 368 534 72 woc/map\nend\n' > "$L/carplay.session"
check 'an area outside the picture: not taken' full 3 '[ "$(field "$line" view)" = whole ]' FAKE_SOURCE=1920x720
session; echo other > "$work/proc/4242/comm"
check 'the table of a carplay that is gone: whole' full 3 '[ "$(field "$line" view)" = whole ]' FAKE_SOURCE=1920x720
rm -rf "$L" "$work/proc"

# Maps on cluster's map on the cluster, from its status.json, and its version
printf '{"version": "0.17.1", "id": "waze-on-cluster"}\n' > "$work/woc-component.json"
printf '{"ev":"status","state":"starting","target":"map","page":"decode","reason":"the stock map holds the slot","upload_cap_kb_per_s":0,"upload_reason":"","hide_bmw_guidance":1,"guide_disabled":0,"cluster":1,"hud":0}\n' > "$work/woc/status.json"
check 'Maps on cluster waits for the slot' none 2 \
    '[ "$(field "$line" wocmap)" = starting ] && [ "$(field "$line" wocwhy)" = stock-slot ] && [ "$(field "$line" wocver)" = 0.17.1 ]'
printf '{"ev":"status","state":"idle","target":"map","page":"decode","reason":"","cluster":1,"hud":0,"bmw_route":1}\n' > "$work/woc/status.json"
check 'Maps on cluster: off for BMW route' none 2 '[ "$(field "$line" wocmap)" = idle ] && [ "$(field "$line" wocwhy)" = bmw-route ]'
printf '{"ev":"status","state":"showing","target":"map","page":"map","reason":"","cluster":1,"hud":0}\n' > "$work/woc/status.json"
check 'Maps on cluster shows its map' none 2 '[ "$(field "$line" wocmap)" = showing ] && [ "$(field "$line" wocwhy)" = none ]'
rm -rf "$work/woc" "$work/woc-component.json"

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

[ "$fails" = 0 ] && echo "map_receiver_test: all checks passed" || { echo "map_receiver_test: $fails failed"; exit 1; }
