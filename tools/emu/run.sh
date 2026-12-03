#!/bin/sh
# Amiberry (CyberStorm PPC / WarpOS) inside a nested Xephyr display.
#   run.sh start [config.uae] | stop | shot OUT.png | shell | type "COMMAND"
# Only an instance started with a config from this directory is
# ever killed; an Amiberry on the user's own display is left alone.
DISP=${EMU_DISPLAY:-:7}
DIR=$(cd "$(dirname "$0")" && pwd)
AMIBERRY=${AMIBERRY:-/var/lib/flatpak/exports/bin/com.blitterstudio.amiberry}
mine() {
	for p in $(pgrep -x amiberry); do
		tr "\0" " " </proc/$p/cmdline | grep -qF "$DIR/" && echo $p
	done
}
case "${1:-start}" in
start)
	CFG=${2:-$DIR/wos-xephyr.uae}
	if ! DISPLAY=$DISP xdpyinfo >/dev/null 2>&1; then
		Xephyr "$DISP" -screen 1100x860 -ac -nolisten tcp >"$DIR/xephyr.log" 2>&1 &
		i=0; while [ $i -lt 10 ] && ! DISPLAY=$DISP xdpyinfo >/dev/null 2>&1; do sleep 0.5; i=$((i+1)); done
	fi
	DISPLAY=$DISP nohup "$AMIBERRY" -G --config "$CFG" >"$DIR/amiberry.log" 2>&1 &
	echo "Amiberry started on $DISP with $CFG" ;;
stop)
	# Amiberry ignores SIGTERM while a guest socket call is blocked on the
	# host (an agent waiting in accept): ask first, then insist.
	for p in $(mine); do kill $p; done
	i=0; while [ $i -lt 10 ] && [ -n "$(mine)" ]; do sleep 0.5; i=$((i+1)); done
	for p in $(mine); do kill -9 $p; done ;;
status)
	[ -n "$(mine)" ] && echo running || echo stopped ;;
shot)
	DISPLAY=$DISP import -window root "${2:?shot OUT.png}" ;;
shell)
	# Workbench: Right-Amiga+E (Execute Command), "newshell".
	python3 "$DIR/xin.py" move -1500 -1500 move 300 500 click sleep 1 chord Super_R e sleep 2 type newshell key Return sleep 3 ;;
reboot)
	"$0" stop; sleep 3; "$0" start "$2" >/dev/null; sleep 38; "$0" shell
	"$0" type "cd Dev:wosdbg"; sleep 1 ;;
type)
	python3 "$DIR/xin.py" type "$2" key Return ;;
*) echo "usage: $0 start [config.uae]|stop|status|shot OUT.png|shell|type CMD"; exit 1 ;;
esac
