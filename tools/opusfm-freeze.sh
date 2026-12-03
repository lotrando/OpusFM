#!/bin/sh
# opusfm-freeze.sh – run it from a terminal while OpusFM is frozen (it does not react, kill does not end it).
# It writes down on what OpusFM waits: the state of each of its threads, where in the kernel it sleeps, the disks
# and network folders it has open, and the last kernel messages. The report goes to ~/opusfm-freeze-<time>.txt;
# send that file (or paste it to Claude). sudo is asked for once: the kernel stacks can only be read as root.

out="$HOME/opusfm-freeze-$(date +%Y%m%d-%H%M%S).txt"
pids=$(pgrep -x opusfm)
if [ -z "$pids" ]; then
    echo "OpusFM does not run." >&2
    exit 1
fi

{
    echo "== OpusFM freeze report, $(date)"
    echo "== kernel: $(uname -r)"
    for pid in $pids; do
        echo
        echo "== process $pid: $(tr '\0' ' ' < /proc/$pid/cmdline)"
        echo "-- threads (state D = waiting in the kernel, cannot be killed until it returns)"
        for t in /proc/$pid/task/*; do
            tid=${t##*/}
            st=$(awk '/^State:/ {print $2, $3}' "$t/status" 2>/dev/null)
            name=$(cat "$t/comm" 2>/dev/null)
            wchan=$(cat "$t/wchan" 2>/dev/null)
            echo "   $tid  $name  $st  waits in: $wchan"
        done
        echo "-- kernel stacks of the threads that wait (root)"
        for t in /proc/$pid/task/*; do
            st=$(awk '/^State:/ {print $2}' "$t/status" 2>/dev/null)
            case "$st" in
                D|S)
                    if [ "$st" = D ] || [ "${t##*/}" = "$pid" ]; then
                        echo "   thread ${t##*/} ($st):"
                        sudo cat "$t/stack" 2>/dev/null | sed 's/^/      /'
                    fi ;;
            esac
        done
        echo "-- open files on disks, network and FUSE folders"
        ls -l /proc/$pid/fd 2>/dev/null | grep -E '/run/media|/media|/mnt|gvfs|\.avfs|/run/user' | sed 's/^/   /'
    done
    echo
    echo "== FUSE and removable mounts"
    grep -E 'fuse|/run/media|/media|/mnt' /proc/mounts | sed 's/^/   /'
    echo
    echo "== the last kernel messages (USB, disks, I/O errors)"
    sudo dmesg 2>/dev/null | tail -40 | sed 's/^/   /'
    echo
    echo "== the end of OpusFM's log"
    tail -40 "${XDG_CONFIG_HOME:-$HOME/.config}/opusfm/debug.log" 2>/dev/null | sed 's/^/   /'
} > "$out" 2>&1

echo "Written: $out"
