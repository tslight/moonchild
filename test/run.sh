#!/bin/sh
# moonchild's tests. A build with the address and undefined behaviour sanitizers
# runs headless, with autostart stripped, in a private runtime dir, and is
# driven through the protocols taskbars and lockers use. TAP output; exits 1 if
# anything failed. Nothing reaches the real session.
set -u
src=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d)
pids=
sock=
pass=0
fail=0

cleanup() {
	for p in $pids; do kill "$p" 2>/dev/null; done
	sleep 0.2
	for p in $pids; do kill -9 "$p" 2>/dev/null; done
	rm -rf "$t"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP

ok() { pass=$((pass + 1)); echo "ok $((pass + fail)) - $1"; }
no() { fail=$((fail + 1)); echo "not ok $((pass + fail)) - $1"; [ -z "${sock:-}" ] || c state 2>&1 | sed 's/^/#   /'; }
check() { d=$1; shift; if "$@"; then ok "$d"; else no "$d"; fi; }
# retry a test for up to 5 seconds
soon() { i=0; while [ $i -lt 50 ]; do "$@" && return 0; sleep 0.1; i=$((i + 1)); done; return 1; }
alive() { kill -0 "$1" 2>/dev/null; }
dead() { ! alive "$1"; }

WP=$(pkg-config --variable=pkgdatadir wayland-protocols)
xrun() { exec env -i PATH="$PATH" XDG_RUNTIME_DIR="$t/run" WAYLAND_DISPLAY="$sock" "$@"; }
c() { (xrun "$t/wltest" "$@"); }
# in the background; $bgpid is the client itself, as the subshell execs it
cbg() { xrun "$t/wltest" "$@" & bgpid=$!; pids="$pids $bgpid"; }
has() { c state | grep -qx "$1"; }
hasnt() { ! has "$1"; }
talks() { c state > /dev/null; }
offscreen() { c state | grep -q "^top $1" && ! c state | grep -q "^top $1.* shown"; }
lastline() { tail -n 1 "$1" | grep -qx "$2"; }
# the order taskbars list windows w to z in
order() { [ "$(c state | sed -n 's/^top \([w-z]\).*/\1/p' | tr -d '\n')" = "$1" ]; }
lines() { [ "$(c state | grep -c "$1")" -eq "$2" ]; }
# how many pixels of colour $2 (grim's bytes) are in the box $1 (x,y wxh) on screen
pixels() {
	(xrun grim -t ppm -g "$1" -) 2>/dev/null | tail -c "$(($(echo "$1" | sed 's/.* \([0-9]*\)x\([0-9]*\)/\1 * \2/') * 3))" |
		od -An -v -tx1 -w3 | grep -c "$2"
}
some() { [ "$(pixels "$1" "$2")" -gt 100 ]; }
none() { [ "$(pixels "$1" "$2")" -eq 0 ]; }
purple=$(sed -n 's/.*selbg *= *0x\(..\)\(..\)\(..\).*/\1 \2 \3/p' "$src/config.h")

echo "# building in $t"
mkdir -p "$t/build/protocols" "$t/run" && chmod 700 "$t/run"
cp "$src/moonchild.c" "$src/Makefile" "$t/build/"
cp "$src/protocols/"*.xml "$t/build/protocols/"
awk '/^static const char \*autostart\[\] = \{/ { print "static const char *autostart[] = { NULL };"; skip = 1; next }
	skip && /^\};/ { skip = 0; next } !skip' "$src/config.h" > "$t/build/config.h"
check "autostart is stripped from the test build" grep -q 'autostart\[\] = { NULL };' "$t/build/config.h"
check "builds without warnings" make -s -C "$t/build" CFLAGS=-Werror
make -s -C "$t/build" clean
cc -c -o "$t/lsan.o" "$src/test/lsan.c"
check "builds with the sanitizers" make -s -C "$t/build" DEBUG=1 \
	CFLAGS='-Werror -fsanitize=address,undefined -fno-omit-frame-pointer' \
	LDFLAGS="-fsanitize=address,undefined $t/lsan.o"

mkdir -p "$t/wl"
for x in "$WP/stable/xdg-shell/xdg-shell.xml" "$WP/staging/ext-workspace/ext-workspace-v1.xml" \
		"$WP/staging/ext-session-lock/ext-session-lock-v1.xml" \
		"$src/protocols/wlr-layer-shell-unstable-v1.xml" \
		"$src/test/wlr-foreign-toplevel-management-unstable-v1.xml"; do
	n=$(basename "$x" .xml)
	wayland-scanner client-header "$x" "$t/wl/$n-client-protocol.h"
	wayland-scanner private-code "$x" "$t/wl/$n-protocol.c"
done
# shellcheck disable=SC2046 # one word per flag
check "the test client builds" cc -std=c11 -Wall -Wextra -Wno-unused-parameter -I"$t/wl" -o "$t/wltest" \
	"$src/test/client.c" "$t"/wl/*.c $(pkg-config --cflags --libs wayland-client)
[ $fail -eq 0 ] || exit 1

echo "# starting moonchild headless"
# under another name: an older session's pkill -x moonchild (swayidle's, a bar's) can't reach it
mv "$t/build/moonchild" "$t/build/mctest"
env -i PATH="$PATH" HOME="$t" XDG_RUNTIME_DIR="$t/run" WLR_BACKENDS=headless WLR_RENDERER=pixman \
	WLR_HEADLESS_OUTPUTS=1 WLR_LIBINPUT_NO_DEVICES=1 \
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=0 UBSAN_OPTIONS=print_stacktrace=1 \
	"$t/build/mctest" > "$t/log" 2>&1 &
mc=$!
pids="$pids $mc"
soon test -S "$t/run/wayland-0"
sock=wayland-0
check "makes \$MOONCHILD, a FIFO" test -p "$t/run/moonchild-$sock"
mctl() { echo "$*" >> "$t/run/moonchild-$sock"; }

check "starts and takes clients" soon talks
check "offers four workspaces" lines '^ws ' 4
check "the first workspace is active" has "ws 1 active"

cbg window a > "$t/a"
check "a window maps, active and shown" soon has "top a active shown"
check "it fills the output" soon lastline "$t/a" "size 1280 720"
cbg window b > "$t/b"; wb=$bgpid
check "a second window takes focus" soon has "top b active shown"
check "the first loses it" has "top a shown"
mctl beside
check "beside splits them side by side" soon lastline "$t/a" "size 636 716"
check "both halves" soon lastline "$t/b" "size 636 716"
mctl below
check "below one above the other" soon lastline "$t/a" "size 1276 356"
mctl below
check "and again unsplits them" soon lastline "$t/a" "size 1280 720"
cbg window h > "$t/h"; wh=$bgpid
soon has "top h active shown"
mctl beside
check "a hidden window takes a half's size too, for the switcher" soon lastline "$t/a" "size 636 716"
mctl beside
check "and the whole again when unsplit" soon lastline "$t/a" "size 1280 720"
kill "$wh"
soon hasnt "top h"

c act a > /dev/null
check "a taskbar can activate a window" soon has "top a active shown"

c ws 2 > /dev/null
check "a taskbar can switch workspace" soon has "ws 2 active"
check "windows elsewhere leave the output" soon offscreen a
c ws 1 > /dev/null
check "and come back with their workspace" soon has "top a active shown"

cbg layer 48; bar=$bgpid
check "an exclusive zone shrinks the windows" soon lastline "$t/a" "size 1232 720"
kill "$bar"
check "and its going gives the space back" soon lastline "$t/a" "size 1280 720"

# the pointer's somewhere on screen: a whole screen's rectangle is under it, no room beside it: the preview at the left
check "no preview before a taskbar asks" none "0,270 280x180" "$purple"
cbg preview b 2 0 0 1280 720; pv=$bgpid
check "a taskbar's hovered window, hidden, is previewed beside its icon" soon some "0,270 280x180" "$purple"
check "an empty rectangle hides it" soon none "0,270 280x180" "$purple"
check "while the taskbar is still there" alive "$pv"
cbg preview b 2 0 0 1 1; pv=$bgpid
sleep 1
check "but not for a rectangle away from the pointer, as other taskbars set for every icon" \
	none "0,0 1280x720" "$purple"

c ws 4 > /dev/null
wins=
for w in x y z; do cbg window $w > /dev/null; wins="$wins $bgpid"; soon has "top $w active shown"; done
c act x > /dev/null
cbg window w > /dev/null; wins="$wins $bgpid"
soon has "top w active shown"
check "a new window opens after the focused one, in taskbars too" soon order xwyz
mctl later
check "later moves the focused window a place later, in taskbars too" soon order xywz
mctl earlier
mctl earlier
check "earlier a place earlier" soon order wxyz
check "still focused" has "top w active shown"
mctl earlier
check "earlier from the first place wraps to the last" soon order xyzw
mctl later
check "and later from the last back to the first" soon order wxyz
mctl move 4 1
check "move 4 1 moves the window at place 4 to place 1" soon order zwxy
check "leaving the focus be" has "top w active shown"
mctl move 1 3
check "and move 1 3 back to place 3" soon order wxzy
mctl follow 2 2
check "follow 2 2 moves the window at place 2 to workspace 2 and follows it" soon has "top x active shown"
check "there" has "ws 2 active"
for w in $wins; do kill "$w"; done
c ws 1 > /dev/null
soon has "top a active shown"

c fs a > /dev/null
check "a taskbar can make a window fullscreen" soon has "top a active shown fullscreen"

c close b
check "a taskbar can close a window" soon grep -qx closed "$t/b"
check "and the client goes" soon dead "$wb"
check "its entry goes" soon hasnt "top b shown"

mctl send 3
check "send 3 moves the window to workspace 3" soon offscreen a
check "without following it" has "ws 1 active"
c ws 3 > /dev/null
soon has "top a active shown fullscreen"
mctl follow 1
check "follow 1 moves it back to 1 and follows it" soon has "ws 1 active"
check "still active" soon has "top a active shown fullscreen"

cbg lock 3 > "$t/lock"
check "a locker can lock" soon grep -qx locked "$t/lock"
mctl quit
sleep 0.5
check "quit can't quit it while locked" alive "$mc"
c ws 3 > /dev/null 2>&1
check "taskbars can't switch workspace while locked" has "ws 1 active"
mctl send 3
check "the locker can unlock" soon grep -qx unlocked "$t/lock"
check "nor did send move windows while locked" soon has "top a active shown fullscreen"

mctl quit
check "quit quits it once unlocked" soon dead "$mc"
alive "$mc" || { wait "$mc"; check "with status 0" [ $? -eq 0 ]; }
check "and removes \$MOONCHILD" [ ! -e "$t/run/moonchild-$sock" ]

if grep -qE 'ERROR: (Address|Leak)Sanitizer|runtime error|ptrace appears to be blocked' "$t/log"; then
	no "no sanitizer errors"
	grep -E -A 20 'ERROR: |runtime error|ptrace appears' "$t/log" | sed 's/^/# /'
else
	ok "no sanitizer errors"
fi

echo "1..$((pass + fail))"
echo "# $pass passed, $fail failed"
[ $fail -eq 0 ] || { echo "# moonchild's log:"; tail -n 30 "$t/log" | sed 's/^/# /'; exit 1; }
