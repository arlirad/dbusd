#include "auth.h"

#include <stdio.h>
#include <string.h>

static void append(struct dbus_auth* auth, const char* text) {
    const size_t length = strlen(text);

    if (length > sizeof auth->output - auth->output_length)
        return;

    memcpy(auth->output + auth->output_length, text, length);

    auth->output_length += length;
}

static void reject(struct dbus_auth* auth) {
    auth->external_challenge = 0;
    auth->state              = DBUS_AUTH_WAIT_LINE;

    append(auth, "REJECTED EXTERNAL\r\n");
}

/* Decode the hex initial response of EXTERNAL into a decimal uid. */
static int decode_uid(const char* hex, size_t length, uint32_t* out) {
    char   digits[32];
    size_t used = 0;

    if (length % 2 != 0 || length / 2 >= sizeof digits)
        return -1;

    for (size_t at = 0; at < length; at += 2) {
        int high = hex[at] >= '0' && hex[at] <= '9'   ? hex[at] - '0'
                   : hex[at] >= 'a' && hex[at] <= 'f' ? hex[at] - 'a' + 10
                   : hex[at] >= 'A' && hex[at] <= 'F' ? hex[at] - 'A' + 10
                                                      : -1;
        int low  = hex[at + 1] >= '0' && hex[at + 1] <= '9'   ? hex[at + 1] - '0'
                   : hex[at + 1] >= 'a' && hex[at + 1] <= 'f' ? hex[at + 1] - 'a' + 10
                   : hex[at + 1] >= 'A' && hex[at + 1] <= 'F' ? hex[at + 1] - 'A' + 10
                                                              : -1;

        if (high < 0 || low < 0)
            return -1;

        digits[used++] = (char) (high * 16 + low);
    }

    digits[used] = '\0';

    if (used == 0)
        return -1;

    uint32_t value = 0;

    for (size_t at = 0; at < used; ++at) {
        if (digits[at] < '0' || digits[at] > '9')
            return -1;

        value = value * 10 + (uint32_t) (digits[at] - '0');
    }

    *out = value;

    return 0;
}

static void external(struct dbus_auth* auth, const char* response, size_t length) {
    uint32_t claimed = 0;

    if (!auth->peer_uid_valid || decode_uid(response, length, &claimed) != 0 ||
        claimed != auth->peer_uid) {
        reject(auth);

        return;
    }

    auth->external_challenge = 0;
    auth->state              = DBUS_AUTH_ACCEPTED;

    char reply[64];

    snprintf(reply, sizeof reply, "OK %s\r\n", auth->guid);
    append(auth, reply);
}

static void process_line(struct dbus_auth* auth) {
    auth->line[auth->line_length] = '\0';

    char* line = auth->line;

    size_t length = auth->line_length;

    while (length > 0 && (line[length - 1] == '\r' || line[length - 1] == '\n')) {
        line[--length] = '\0';
    }

    auth->line_length = 0;

    if (strncmp(line, "AUTH", 4) == 0 && (line[4] == '\0' || line[4] == ' ')) {
        char* mechanism = line + 4;

        while (*mechanism == ' ') {
            ++mechanism;
        }

        char* space = strchr(mechanism, ' ');
        if (space != NULL)
            *space++ = '\0';

        if (strcmp(mechanism, "EXTERNAL") != 0) {
            reject(auth);

            return;
        }

        if (space == NULL) {
            auth->external_challenge = 1;

            append(auth, "DATA\r\n");

            return;
        }

        external(auth, space, strlen(space));
    }
    else if (strncmp(line, "DATA", 4) == 0 && (line[4] == '\0' || line[4] == ' ')) {
        char* response = line + 4;

        while (*response == ' ') {
            ++response;
        }

        if (!auth->external_challenge)
            reject(auth);
        else
            external(auth, response, strlen(response));
    }
    else if (strcmp(line, "BEGIN") == 0) {
        if (auth->state == DBUS_AUTH_ACCEPTED)
            auth->state = DBUS_AUTH_DONE;
        else
            reject(auth);
    }
    else if (strcmp(line, "CANCEL") == 0) {
        reject(auth);
    }
    else if (strncmp(line, "NEGOTIATE_UNIX_FD", 17) == 0) {
        auth->unix_fd = 1;

        append(auth, "AGREE_UNIX_FD\r\n");
    }
    else if (strncmp(line, "ERROR", 5) == 0) {
        reject(auth);
    }
    else {
        reject(auth);
    }
}

void dbus_auth_init(struct dbus_auth* auth, const char* guid, uint32_t peer_uid,
                    int peer_uid_valid) {
    memset(auth, 0, sizeof *auth);

    if (guid != NULL)
        snprintf(auth->guid, sizeof auth->guid, "%s", guid);

    auth->peer_uid       = peer_uid;
    auth->peer_uid_valid = peer_uid_valid;
    auth->state          = DBUS_AUTH_WAIT_NUL;
}

int dbus_auth_feed(struct dbus_auth* auth, const uint8_t* data, size_t size,
                   size_t* consumed) {
    size_t at = 0;

    if (auth == NULL || consumed == NULL || (data == NULL && size != 0))
        return -1;

    while (at < size && auth->state != DBUS_AUTH_DONE &&
           auth->state != DBUS_AUTH_FAILED) {
        const uint8_t byte = data[at];

        if (auth->state == DBUS_AUTH_WAIT_NUL) {
            if (byte != 0) {
                auth->state = DBUS_AUTH_FAILED;

                break;
            }

            auth->state = DBUS_AUTH_WAIT_LINE;

            ++at;
        }
        else if (auth->state == DBUS_AUTH_WAIT_LINE ||
                 auth->state == DBUS_AUTH_ACCEPTED) {
            ++at;

            if (byte == '\n') {
                process_line(auth);

                continue;
            }

            if (auth->line_length == sizeof auth->line - 1) {
                auth->state = DBUS_AUTH_FAILED;

                break;
            }

            auth->line[auth->line_length++] = (char) byte;
        }
    }

    *consumed = at;

    return 0;
}

const uint8_t* dbus_auth_output(const struct dbus_auth* auth, size_t* length) {
    if (auth == NULL || length == NULL)
        return NULL;

    *length = auth->output_length - auth->output_sent;

    return (const uint8_t*) auth->output + auth->output_sent;
}

void dbus_auth_consume_output(struct dbus_auth* auth, size_t length) {
    if (auth == NULL)
        return;

    if (length > auth->output_length - auth->output_sent)
        length = auth->output_length - auth->output_sent;

    auth->output_sent += length;

    if (auth->output_sent == auth->output_length) {
        auth->output_sent   = 0;
        auth->output_length = 0;
    }
}
