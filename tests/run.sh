#!/bin/sh
# Host tests: the codec is checked byte for byte against libdbus golden
# vectors, so it needs nothing but a C compiler.
set -eu

root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd)
out=${DBUSD_TEST_BUILD:-${TMPDIR:-/tmp}/dbusd-test}

mkdir -p "$out"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic -I"$root/src" \
    "$root/tests/message_test.c" "$root/src/message.c" -o "$out/message_test"

"$out/message_test"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -Wno-unused-function -D_DEFAULT_SOURCE \
    -I "$root/src" -I "$root/vendor/astiautils/include" \
    "$root/tests/config_test.c" "$root/src/config.c" \
    "$root/vendor/astiautils/src/yaml.c" -o "$out/config_test"

"$out/config_test"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic -I "$root/src" \
    "$root/tests/auth_test.c" "$root/src/auth.c" -o "$out/auth_test"

"$out/auth_test"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic -I "$root/src" \
    "$root/tests/names_test.c" "$root/src/names.c" -o "$out/names_test"

"$out/names_test"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic -I "$root/src" \
    "$root/tests/match_test.c" "$root/src/match.c" -o "$out/match_test"

"$out/match_test"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic \
    -I "$root/src" -I "$root/vendor/astiautils/include" \
    "$root"/src/*.c "$root/vendor/astiautils/src/yaml.c" -o "$out/dbusd"

if pkg-config --exists dbus-1 2>/dev/null; then
    # shellcheck disable=SC2046
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic \
        "$root/tests/activation_service.c" $(pkg-config --cflags --libs dbus-1) \
        -o "$out/activation_service"

    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -pedantic \
        "$root/tests/fd_helper.c" $(pkg-config --cflags --libs dbus-1) \
        -o "$out/fd_helper"

    sh "$root/tests/broker_test.sh" "$out/dbusd" "$out/activation_service" \
        "$out/fd_helper"
else
    sh "$root/tests/broker_test.sh" "$out/dbusd"
fi
