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
