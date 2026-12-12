#!/bin/sh
# Copyright (C) 2026-2027 Dyne.org foundation
# Designed, written and maintained by Denis Roio <jaromil@dyne.org>
# SPDX-License-Identifier: GPL-3.0-or-later
set -eu
dir=$1
manager_command=$2
server=
manager=
cleanup() {
    if [ -n "$manager" ]; then kill "$manager" 2>/dev/null || :; fi
    if [ -n "$server" ]; then kill "$server" 2>/dev/null || :; fi
    if [ -n "$manager" ]; then wait "$manager" 2>/dev/null || :; fi
    if [ -n "$server" ]; then wait "$server" 2>/dev/null || :; fi
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

umask 077
exec 2>"$dir/stderr"
: >"$dir/log-started"
# Keep this session's inode even if another connection updates the installed copy.
ln -- "$dir/upload/Xsixel" "$dir/upload/session-Xsixel"
mv -fT -- "$dir/upload/Xsixel" "${HOME:?}/.local/lib/sixel-desktop/Xsixel"

export XAUTHORITY="$dir/authority"
: >"$XAUTHORITY"
cookie=$(od -An -N16 -tx1 /dev/urandom | tr -d ' \n')
[ "${#cookie}" -eq 32 ]
# FamilyWild with an empty display number. Xsixel chooses the display via -displayfd.
printf 'ffff 0000 0000 0012 4d49542d4d414749432d434f4f4b49452d31 0010 %s\n' "$cookie" |
    xauth -q -f "$XAUTHORITY" nmerge -

# Give the background server the SSH PTY stdin so device replies and input reach it.
xsixel="$dir/upload/session-Xsixel"
set -- -auth "$XAUTHORITY" -nolisten tcp -displayfd 4
help=$("$xsixel" -help 2>&1) || :
case $help in
    *'-sixel-plus '*) ;; # The server negotiates SIXEL+ itself.
    *)
        case $help in
            *'-autoresize '*) set -- "$@" -autoresize ;;
            *'-localcursor '*) set -- "$@" -localcursor ;;
        esac
        case $help in
            *'-rgb24 '*) set -- "$@" -rgb24 ;;
        esac
        case $help in
            *'-frame-acks '*) set -- "$@" -frame-acks ;;
        esac
        ;;
esac
exec 3<&0
"$xsixel" "$@" <&3 3<&- 4>"$dir/display" &
server=$!
exec 3<&-

attempt=0
until [ -s "$dir/display" ]; do
    if ! kill -0 "$server" 2>/dev/null || [ "$attempt" -ge 200 ]; then
        printf '%s\n' 'Xsixel did not start. Check its runtime libraries, XKB data and fonts on this host.' >&2
        exit 1
    fi
    sleep 0.05
    attempt=$((attempt + 1))
done
IFS= read -r display < "$dir/display"
case "$display" in ''|*[!0-9]*) exit 1;; esac
export DISPLAY=":$display"
# Some X11 clients require an authority entry for the exact display.
printf 'add %s . %s\n' "$DISPLAY" "$cookie" | xauth -q -f "$XAUTHORITY"
unset cookie
if [ "$manager_command" = wmaker ]; then
    set -- wmaker --dont-restore --no-autolaunch --static
else
    set -- "$manager_command"
fi
"$@" >/dev/null &
manager=$!
while kill -0 "$server" 2>/dev/null && kill -0 "$manager" 2>/dev/null; do
    sleep 0.1
done
if ! kill -0 "$server" 2>/dev/null; then
    wait "$server"
    server=
else
    wait "$manager"
    manager=
fi
