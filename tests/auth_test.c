#include "../src/auth.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                             \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

static const char guid[] = "0123456789abcdef0123456789abcdef";

static void feed(struct dbus_auth* auth, const void* data, size_t size) {
    size_t consumed = 0;

    CHECK(dbus_auth_feed(auth, (const uint8_t*) data, size, &consumed) == 0);
    CHECK(consumed == size);
}

static void take(struct dbus_auth* auth, char* out, size_t capacity) {
    size_t length = 0;

    const uint8_t* data = dbus_auth_output(auth, &length);

    if (length + 1 > capacity)
        length = capacity - 1;

    if (data != NULL)
        memcpy(out, data, length);

    out[length] = '\0';

    dbus_auth_consume_output(auth, length);
}

static void test_external_accepts_the_peer_uid(void) {
    struct dbus_auth auth;

    dbus_auth_init(&auth, guid, 1000, 1);

    const char handshake[] = "\0AUTH EXTERNAL 31303030\r\n";
    char       reply[64];

    feed(&auth, handshake, sizeof handshake - 1);
    take(&auth, reply, sizeof reply);

    CHECK(strcmp(reply, "OK 0123456789abcdef0123456789abcdef\r\n") == 0);
    CHECK(auth.state == DBUS_AUTH_ACCEPTED);

    feed(&auth, "BEGIN\r\n", 7);
    take(&auth, reply, sizeof reply);

    CHECK(reply[0] == '\0');
    CHECK(auth.state == DBUS_AUTH_DONE);
}

static void test_external_rejects_a_claimed_uid(void) {
    struct dbus_auth auth;

    dbus_auth_init(&auth, guid, 1000, 1);

    const char handshake[] = "\0AUTH EXTERNAL 31303031\r\n"; // 1001
    char       reply[64];

    feed(&auth, handshake, sizeof handshake - 1);
    take(&auth, reply, sizeof reply);

    CHECK(strcmp(reply, "REJECTED EXTERNAL\r\n") == 0);
    CHECK(auth.state == DBUS_AUTH_WAIT_LINE);
}

static void test_external_needs_peer_credentials(void) {
    struct dbus_auth auth;

    dbus_auth_init(&auth, guid, 0, 0);

    const char handshake[] = "\0AUTH EXTERNAL 30\r\n"; // uid 0
    char       reply[64];

    feed(&auth, handshake, sizeof handshake - 1);
    take(&auth, reply, sizeof reply);

    CHECK(strcmp(reply, "REJECTED EXTERNAL\r\n") == 0);
}

static void test_external_challenge(void) {
    struct dbus_auth auth;

    dbus_auth_init(&auth, guid, 1000, 1);

    const char hello[] = "\0AUTH EXTERNAL\r\n";
    char       reply[64];

    feed(&auth, hello, sizeof hello - 1);
    take(&auth, reply, sizeof reply);
    CHECK(strcmp(reply, "DATA\r\n") == 0);

    feed(&auth, "DATA 31303030\r\n", 16);
    take(&auth, reply, sizeof reply);
    CHECK(strcmp(reply, "OK 0123456789abcdef0123456789abcdef\r\n") == 0);
}

static void test_rejections(void) {
    struct dbus_auth auth;

    char reply[64];

    dbus_auth_init(&auth, guid, 1000, 1);
    feed(&auth, "\0AUTH ANONYMOUS\r\n", 17);
    take(&auth, reply, sizeof reply);
    CHECK(strcmp(reply, "REJECTED EXTERNAL\r\n") == 0);

    // Without the leading NUL the parser stops at the first byte.
    dbus_auth_init(&auth, guid, 1000, 1);

    size_t consumed = 0;

    CHECK(dbus_auth_feed(&auth, (const uint8_t*) "AUTH EXTERNAL 31303030\r\n", 24,
                         &consumed) == 0);
    CHECK(auth.state == DBUS_AUTH_FAILED);
}

static void test_byte_at_a_time(void) {
    struct dbus_auth auth;

    dbus_auth_init(&auth, guid, 0, 1);

    const char handshake[] = "\0AUTH EXTERNAL 30\r\n";
    char       reply[64];

    for (size_t at = 0; at < sizeof handshake - 1; ++at) {
        size_t consumed = 0;

        CHECK(dbus_auth_feed(&auth, (const uint8_t*) handshake + at, 1, &consumed) == 0);
        CHECK(consumed == 1);
    }

    take(&auth, reply, sizeof reply);
    CHECK(strcmp(reply, "OK 0123456789abcdef0123456789abcdef\r\n") == 0);
}

static void test_unix_fd_negotiation(void) {
    struct dbus_auth auth;

    dbus_auth_init(&auth, guid, 1000, 1);

    char reply[64];

    feed(&auth, "\0AUTH EXTERNAL 31303030\r\n", 25);
    take(&auth, reply, sizeof reply);
    CHECK(strcmp(reply, "OK 0123456789abcdef0123456789abcdef\r\n") == 0);

    feed(&auth, "NEGOTIATE_UNIX_FD\r\n", 19);
    take(&auth, reply, sizeof reply);
    CHECK(strcmp(reply, "AGREE_UNIX_FD\r\n") == 0);
    CHECK(auth.unix_fd == 1);
}

int main(void) {
    test_external_accepts_the_peer_uid();
    test_unix_fd_negotiation();
    test_external_rejects_a_claimed_uid();
    test_external_needs_peer_credentials();
    test_external_challenge();
    test_rejections();
    test_byte_at_a_time();

    if (failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", failures);

        return 1;
    }

    printf("dbusd auth tests ok\n");

    return 0;
}
