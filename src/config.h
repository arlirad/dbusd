#pragma once

#include <stddef.h>
#include <stdint.h>

#define DBUSD_PATH_MAX 256
#define DBUSD_NAME_MAX 256
#define DBUSD_UNIT_MAX 128
#define DBUSD_USER_MAX 64
#define DBUSD_MAX_POLICIES 32
#define DBUSD_MAX_NAMES 16
#define DBUSD_MAX_ALLOW 8
#define DBUSD_MAX_SERVICES 64
#define DBUSD_DEFAULT_MAX_MESSAGE (128u * 1024u * 1024u)
#define DBUSD_DEFAULT_MAX_CONNECTIONS 128u

enum dbusd_permission {
    DBUSD_ALLOW_SEND,
    DBUSD_ALLOW_RECEIVE,
    DBUSD_ALLOW_OWN,
};

struct dbusd_policy {
    char                  user[DBUSD_USER_MAX];
    int                   allow_all;
    enum dbusd_permission allow[DBUSD_MAX_ALLOW];
    size_t                allow_count;
    char                  names[DBUSD_MAX_NAMES][DBUSD_NAME_MAX];
    size_t                name_count;
};

/* A bus name mapped to the command that provides it.  dbusd starts the
 * service itself (D-Bus activation); daemond is not involved. */
struct dbusd_service {
    char name[DBUSD_NAME_MAX];
    char exec[DBUSD_PATH_MAX];
};

struct dbusd_config {
    char                 listen[DBUSD_PATH_MAX];
    uint64_t             max_message;
    uint32_t             max_connections;
    struct dbusd_policy  policies[DBUSD_MAX_POLICIES];
    size_t               policy_count;
    struct dbusd_service services[DBUSD_MAX_SERVICES];
    size_t               service_count;
};

/* Defaults: /run/dbus/system_bus_socket, 128 MiB messages, 128 connections,
 * no policies and no services. */
void dbusd_config_defaults(struct dbusd_config* config);

/* Parse a bus.yaml document.  Returns 0 on success; on failure returns -1 and
 * writes a line-numbered reason into `error`. */
int dbusd_config_parse(const char* text, size_t length, struct dbusd_config* config,
                       char* error, size_t error_size);

/* Read and parse `path`. */
int dbusd_config_load(const char* path, struct dbusd_config* config, char* error,
                      size_t error_size);
