#pragma once

#include "auth.h"
#include "config.h"
#include "match.h"
#include "names.h"

#include <stddef.h>
#include <stdint.h>

#define DBUSD_BROKER_CONNECTIONS 32
#define DBUSD_IO_BUFFER 16384
#define DBUSD_SCRATCH 16384

struct dbusd_connection {
    int                  used;
    int                  fd;
    int                  id;
    int                  authenticated;
    int                  helloed;
    struct dbus_auth     auth;
    struct dbusd_matches matches;
    uint8_t              input[DBUSD_IO_BUFFER];
    size_t               input_used;
    uint8_t              output[DBUSD_IO_BUFFER];
    size_t               output_used;
    size_t               output_sent;
};

struct dbusd_broker {
    int                        listen_fd;
    const struct dbusd_config* config;
    struct dbusd_names         names;
    struct dbusd_connection    connections[DBUSD_BROKER_CONNECTIONS];
    char                       guid[33];
    char                       address[DBUSD_PATH_MAX];
    uint32_t                   next_serial;
    int                        running;
    uint32_t                   policy_uid[DBUSD_MAX_POLICIES];
    int                        policy_wildcard[DBUSD_MAX_POLICIES];
    uint8_t                    scratch[DBUSD_SCRATCH];
};

/* Fill the broker state and generate this bus's GUID. */
void dbusd_broker_init(struct dbusd_broker* broker, const struct dbusd_config* config);

/* Create and listen on `path` (parent directories are created when
 * possible).  Returns 0 on success. */
int dbusd_broker_listen(struct dbusd_broker* broker, const char* path);

/* Serve until dbusd_broker_stop().  Returns 0 after a stop request. */
int dbusd_broker_run(struct dbusd_broker* broker);

void dbusd_broker_stop(struct dbusd_broker* broker);
