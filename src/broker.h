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
#define DBUSD_MAX_FDS 8
#define DBUSD_MAX_FD_BATCHES 8
#define DBUSD_PENDING_MAX 16
#define DBUSD_ACTIVATION_TIMEOUT_MS 5000

/* Descriptors to send with the bytes starting at `offset` of the output. */
struct dbusd_fd_batch {
    size_t offset;
    int    fds[DBUSD_MAX_FDS];
    size_t count;
};

struct dbusd_connection {
    int                   used;
    int                   fd;
    int                   id;
    int                   authenticated;
    int                   helloed;
    struct dbus_auth      auth;
    struct dbusd_matches  matches;
    uint8_t               input[DBUSD_IO_BUFFER];
    size_t                input_used;
    uint8_t               output[DBUSD_IO_BUFFER];
    size_t                output_used;
    size_t                output_sent;
    int                   fd_support;
    uint32_t              peer_pid;
    int                   incoming_fds[DBUSD_MAX_FDS];
    size_t                incoming_fd_count;
    struct dbusd_fd_batch batches[DBUSD_MAX_FD_BATCHES];
    size_t                batch_count;
};

/* A method call waiting for its auto-started service to claim the name. */
struct dbusd_pending {
    int      used;
    int      caller_id;
    uint32_t caller_serial;
    char     service[DBUSD_NAME_MAX];
    uint8_t* message;
    size_t   size;
    int      fds[DBUSD_MAX_FDS];
    size_t   fd_count;
    uint64_t deadline_ms;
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
    struct dbusd_pending       pending[DBUSD_PENDING_MAX];
    size_t                     pending_count;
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
