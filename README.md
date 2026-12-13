# dbusd

D-Bus message bus for Astia, written for this system instead of ported.

The wire protocol is the real D-Bus one (little endian on the wire, both
endiannesses parsed), so existing clients and tools can talk to it. What it
does not inherit is the Linux/systemd machinery: configuration is YAML, and
service activation goes through `daemond` instead of a second supervisor.

## Layout

- `src/message.{h,c}` - message codec: fixed header, header fields, signature
  validation, generic value skipping and the body helpers the broker needs.
- `src/auth.{h,c}` - server side of the SASL handshake (`EXTERNAL` against
  `SO_PEERCRED`, no anonymous access).
- `src/names.{h,c}` - unique names (`:1.N`), well-known name ownership and the
  RequestName/ReleaseName result codes.
- `src/match.{h,c}` - AddMatch rules and signal matching (unmatchable keys
  such as `arg0` never match instead of over-delivering).
- `src/config.{h,c}` - `bus.yaml` parsing on top of libastiautils' YAML subset
  (`vendor/astiautils` is only needed for the host tests; the Astia build
  links the library).
- `tests/message_test.c` - golden vectors produced by libdbus, checked in both
  directions (parse and byte-identical rebuild).
- `tests/config_test.c` - the bus configuration, defaults and rejection paths.
- `tests/auth_test.c` - the handshake, including a byte-at-a-time client.
- `tests/names_test.c` - ownership, replacement and unique-name listing.
- `tests/match_test.c` - rule matching and removal.

## Configuration

```yaml
# /etc/dbusd/bus.yaml
listen: /run/dbus/system_bus_socket
limits:
  max_message: 134217728
  max_connections: 128
policy:
  - user: root
    allow: all
  - user: deploy
    allow: [send, receive, own]
    names: ["org.astia.*"]
services:
  - name: org.astia.networkd
    exec: /sbin/networkd
```

`services` maps a bus name to the command that provides it.  D-Bus
activation belongs to the bus: a call to an unowned name starts the service,
queues the call and delivers it once the name is claimed (`dbusd` hands the
service the bus address and reaps it).  Daemond supervises everything that
does not need the bus.

The policy list is enforced for owning a name, sending and receiving.  A
connection matches an entry by uid (`user:` takes a name, a numeric uid or
`*`) and by the optional `names:` patterns (`*` matches a suffix).  With no
`policy` entries the bus stays open, which is the development default.

## Running

```sh
dbusd --config /etc/dbusd/bus.yaml
# or, for a private bus:
dbusd --listen /tmp/bus.socket
DBUS_SYSTEM_BUS_ADDRESS=unix:path=/tmp/bus.socket dbus-send --system ...
```

## Build and test

Host tests (a C compiler; the broker test also uses dbus-send/dbus-monitor
when installed):

```sh
sh tests/run.sh
```

The Astia binary is built against an Astia sysroot with `build.sh` once the
broker lands.
