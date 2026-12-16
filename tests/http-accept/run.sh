#!/bin/bash
# usage: run.sh [BUILD_DIR] [PORT]   (default sidecar/build, port 18661; run where the binary runs)
# the phone HTTP server keeps answering while other connections are open and silent, and the app still quits
# (SIGTERM) with them open. needs bash (/dev/tcp) and curl
here=$(cd "$(dirname "$0")" && pwd)
sidecar=$here/../../sidecar
bin=${1:-$sidecar/build}/sidecar
port=${2:-18661}
tmp=$(mktemp -d) || exit 1
pid=
trap '[ -n "$pid" ] && kill "$pid" 2>/dev/null; rm -rf "$tmp"' EXIT

mkdir "$tmp/data"
for f in "$sidecar"/data/*; do
    case $(basename "$f") in settings.json | music-cache.json) ;; *) ln -s "$(realpath "$f")" "$tmp/data/" ;; esac
done

fail() {
    echo "http-accept: FAILED: $1 (log: $tmp/log kept)"
    trap - EXIT
    [ -n "$pid" ] && kill -9 "$pid" 2>/dev/null
    exit 1
}
state() {
    curl -s -m 2 -o /dev/null -w '%{http_code}' "http://127.0.0.1:$port/state"
}

"$bin" --display none --max-sim-time 1e9 --http-port "$port" --data "$tmp/data" > "$tmp/log" 2>&1 &
pid=$!
for _ in $(seq 50); do
    [ "$(state)" = 200 ] && break
    kill -0 "$pid" 2>/dev/null || fail "the app exited (port $port in use?)"
    sleep 0.1
done
[ "$(state)" = 200 ] || fail "no answer at start"

exec 3<>"/dev/tcp/127.0.0.1/$port" || fail "connect"
sleep 0.2
[ "$(state)" = 200 ] || fail "no answer while a connection is silent"

exec 4<>"/dev/tcp/127.0.0.1/$port" || fail "connect"
exec 5<>"/dev/tcp/127.0.0.1/$port" || fail "connect"
printf 'GET /state HTTP/1.1\r\nHost: x\r\n' >&5 # head not finished
sleep 0.2
[ "$(state)" = 200 ] || fail "no answer while three connections are open"

exec 4>&-
[ "$(state)" = 200 ] || fail "no answer after one was closed"

kill -TERM "$pid"
for _ in $(seq 50); do
    kill -0 "$pid" 2>/dev/null || break
    sleep 0.1
done
kill -0 "$pid" 2>/dev/null && fail "the app did not quit with connections open"
wait "$pid"
status=$?
pid=
exec 3>&- 5>&-
[ "$status" = 0 ] || fail "exit status $status"
echo "http-accept: ok"
