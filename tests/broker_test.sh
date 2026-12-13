#!/bin/sh
# Boot the broker on a private socket and drive it with the reference
# libdbus tools.  Skipped when they are not installed.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
binary=${1:?usage: broker_test.sh <dbusd binary> [activation helper] [fd helper]}

command -v dbus-send >/dev/null 2>&1 || exit 0
command -v dbus-monitor >/dev/null 2>&1 || exit 0

work=$(mktemp -d)

broker=
monitor=

cleanup() {
    if [ -n "$monitor" ]; then
        kill "$monitor" 2>/dev/null || true
    fi
    if [ -n "$broker" ]; then
        kill "$broker" 2>/dev/null || true
    fi
    rm -rf "$work"
}

trap cleanup EXIT INT TERM

uid=$(id -u)

cat >"$work/bus.yaml" <<EOF
listen: $work/socket
limits:
  max_message: 1048576
  max_connections: 8
policy:
  - user: $uid
    allow:
      - send
      - receive
  - user: $uid
    allow:
      - own
    names:
      - org.astia.*
services:
  - name: org.astia.Activated
    exec: echo started > $work/activated; sleep 2
EOF

if [ "$#" -ge 2 ]; then
    cat >>"$work/bus.yaml" <<EOF
  - name: org.astia.AutoStart
    exec: $2 org.astia.AutoStart $work/delivered
EOF
fi

if [ "$#" -ge 3 ]; then
    cat >>"$work/bus.yaml" <<EOF
  - name: org.astia.Fd
    exec: $3 service org.astia.Fd $work/fd-marker
EOF
fi

"$binary" --config "$work/bus.yaml" >"$work/broker.log" 2>&1 &
broker=$!

attempts=0
while [ ! -S "$work/socket" ]; do
    attempts=$((attempts + 1))
    if [ "$attempts" -gt 100 ]; then
        cat "$work/broker.log" >&2
        exit 1
    fi
    sleep 0.1
done

address="unix:path=$work/socket"

dbus-monitor --address "$address" "type='signal'" >"$work/monitor.log" 2>&1 &
monitor=$!

sleep 1

names=$(dbus-send --bus="$address" --print-reply --dest=org.freedesktop.DBus \
    /org/freedesktop/DBus org.freedesktop.DBus.ListNames)

introspection=$(dbus-send --bus="$address" --print-reply --dest=org.freedesktop.DBus \
    /org/freedesktop/DBus org.freedesktop.DBus.Introspectable.Introspect)

echo "$introspection" | grep -q "org.freedesktop.DBus.Peer" || {
    echo "Introspect did not describe the bus:" >&2
    echo "$introspection" >&2
    exit 1
}

echo "$names" | grep -q "org.freedesktop.DBus" || {
    echo "ListNames did not include the bus name:" >&2
    echo "$names" >&2
    exit 1
}

reply=$(dbus-send --bus="$address" --print-reply --dest=org.freedesktop.DBus \
    /org/freedesktop/DBus org.freedesktop.DBus.RequestName \
    string:org.astia.BrokerTest uint32:0)

echo "$reply" | grep -q "uint32 1" || {
    echo "RequestName was not granted:" >&2
    echo "$reply" >&2
    exit 1
}

denied=$(dbus-send --bus="$address" --print-reply --dest=org.freedesktop.DBus \
    /org/freedesktop/DBus org.freedesktop.DBus.RequestName \
    string:org.other.Denied uint32:0 2>&1 || true)

echo "$denied" | grep -q "AccessDenied" || {
    echo "a name outside the policy was not denied:" >&2
    echo "$denied" >&2
    exit 1
}

started=$(dbus-send --bus="$address" --print-reply --dest=org.freedesktop.DBus \
    /org/freedesktop/DBus org.freedesktop.DBus.StartServiceByName \
    string:org.astia.Activated uint32:0)

echo "$started" | grep -q "uint32 1" || {
    echo "StartServiceByName did not start the service:" >&2
    echo "$started" >&2
    exit 1
}

sleep 1

grep -q "started" "$work/activated" || {
    echo "the activated service did not run:" >&2
    cat "$work/broker.log" >&2
    exit 1
}

if [ "$#" -ge 2 ]; then
    # A call to an unowned name starts the service and is delivered once it
    # claims the name; the service then records it.
    dbus-send --bus="$address" --reply-timeout=2000 --print-reply \
        --dest=org.astia.AutoStart /org/astia/AutoStart \
        org.astia.AutoStart.Ping >/dev/null 2>&1 || true

    sleep 1

    grep -q "delivered" "$work/delivered" || {
        echo "the auto-started service did not receive the queued call:" >&2
        cat "$work/broker.log" >&2
        exit 1
    }
fi

if [ "$#" -ge 3 ]; then
    # The fd travels through the broker to an auto-started service and back
    # as a reply.
    "$3" client "$address" || {
        echo "the fd client failed" >&2
        exit 1
    }

    sleep 1

    grep -q "hello uid-ok" "$work/fd-marker" || {
        echo "the service did not receive the passed descriptor:" >&2
        cat "$work/broker.log" >&2
        exit 1
    }
fi

grep -q "NameOwnerChanged" "$work/monitor.log" || {
    echo "the monitor did not see NameOwnerChanged:" >&2
    cat "$work/monitor.log" >&2
    exit 1
}

echo "dbusd broker test ok"
