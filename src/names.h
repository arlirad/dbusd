#pragma once

#include <stddef.h>
#include <stdint.h>

#define DBUSD_MAX_CONNECTIONS 64
#define DBUSD_MAX_WELL_KNOWN 128
#define DBUSD_NAME_MAX 256
#define DBUSD_UNIQUE_MAX 16
#define DBUSD_NAME_QUEUE_MAX 16

/* RequestName flags and results (D-Bus values). */
enum {
    DBUSD_NAME_ALLOW_REPLACEMENT = 1,
    DBUSD_NAME_REPLACE_EXISTING  = 2,
    DBUSD_NAME_DO_NOT_QUEUE      = 4,

    DBUSD_REQUEST_PRIMARY_OWNER = 1,
    DBUSD_REQUEST_IN_QUEUE      = 2,
    DBUSD_REQUEST_EXISTS        = 3,
    DBUSD_REQUEST_ALREADY_OWNER = 4,

    DBUSD_RELEASE_RELEASED     = 1,
    DBUSD_RELEASE_NOT_OWNER    = 2,
    DBUSD_RELEASE_NON_EXISTENT = 3,
};

struct dbusd_queued {
    int      id;
    uint32_t flags;
};

/* Unique names (:1.N) and well-known name ownership.  Connections are
 * identified by a small integer id; id 0 is never valid. */
struct dbusd_names {
    struct connection {
        int  used;
        char unique[DBUSD_UNIQUE_MAX];
    } connections[DBUSD_MAX_CONNECTIONS + 1];

    struct well_known {
        char                name[DBUSD_NAME_MAX];
        int                 owner;
        uint32_t            flags;
        struct dbusd_queued queue[DBUSD_NAME_QUEUE_MAX];
        size_t              queue_count;
    } names[DBUSD_MAX_WELL_KNOWN];

    int next_unique;
};

void dbusd_names_init(struct dbusd_names* names);

/* Publish a connection and its unique name.  Returns the id or 0 when the
 * table is full. */
int dbusd_names_add(struct dbusd_names* names, char* unique, size_t capacity);

void dbusd_names_remove(struct dbusd_names* names, int id);

const char* dbusd_names_unique(const struct dbusd_names* names, int id);

/* Owning connection of a unique or well-known name, or 0. */
int dbusd_names_owner(const struct dbusd_names* names, const char* name);

int dbusd_names_request(struct dbusd_names* names, int id, const char* name,
                        uint32_t flags, uint32_t* result);

int dbusd_names_release(struct dbusd_names* names, int id, const char* name,
                        uint32_t* result);

/* Well-known names a connection currently owns.  Returns the number written
 * (bounded by capacity). */
size_t dbusd_names_owned_by(const struct dbusd_names* names, int id,
                            char list[][DBUSD_NAME_MAX], size_t capacity);

/* Every published name (unique and well-known), bounded by capacity.
 * Returns the number written. */
size_t dbusd_names_list(const struct dbusd_names* names, char list[][DBUSD_NAME_MAX],
                        size_t capacity);

int dbusd_name_valid(const char* name);
int dbusd_unique_valid(const char* name);
