#pragma once

#include <stddef.h>
#include <stdint.h>

/* Server side of the D-Bus SASL handshake.  The caller feeds bytes from the
 * connection and forwards whatever the state machine produces. */

enum dbus_auth_state {
    DBUS_AUTH_WAIT_NUL,
    DBUS_AUTH_WAIT_LINE,
    DBUS_AUTH_ACCEPTED, /* OK sent, waiting for BEGIN */
    DBUS_AUTH_DONE,
    DBUS_AUTH_FAILED,
};

struct dbus_auth {
    enum dbus_auth_state state;
    char                 guid[33];
    uint32_t             peer_uid;
    int                  peer_uid_valid;
    char                 line[512];
    size_t               line_length;
    char                 output[1024];
    size_t               output_length;
    size_t               output_sent;
    int                  external_challenge;
    int                  unix_fd;
};

void dbus_auth_init(struct dbus_auth* auth, const char* guid, uint32_t peer_uid,
                    int peer_uid_valid);

/* Consume as much of `data` as the current state can, store the reply in the
 * auth's output buffer and report how many bytes were consumed. */
int dbus_auth_feed(struct dbus_auth* auth, const uint8_t* data, size_t size,
                   size_t* consumed);

/* Pending reply bytes. */
const uint8_t* dbus_auth_output(const struct dbus_auth* auth, size_t* length);

/* Drop the bytes the caller has written. */
void dbus_auth_consume_output(struct dbus_auth* auth, size_t length);
