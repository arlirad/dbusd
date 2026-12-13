#include "names.h"

#include <stdio.h>
#include <string.h>

void dbusd_names_init(struct dbusd_names* names) {
    memset(names, 0, sizeof *names);

    names->next_unique = 1;
}

static int is_digit(char value) {
    return value >= '0' && value <= '9';
}

static int is_name_char(char value) {
    return (value >= 'a' && value <= 'z') || (value >= 'A' && value <= 'Z') ||
           is_digit(value) || value == '_' || value == '-';
}

int dbusd_name_valid(const char* name) {
    if (name == NULL || name[0] == '\0' || name[0] == ':')
        return 0;

    const size_t length = strlen(name);
    if (length >= DBUSD_NAME_MAX)
        return 0;

    size_t elements = 0;
    size_t at       = 0;

    while (at <= length) {
        const size_t start = at;

        while (at < length && name[at] != '.') {
            if (!is_name_char(name[at]))
                return 0;

            ++at;
        }

        if (at == start)
            return 0;

        if (is_digit(name[start]))
            return 0;

        ++elements;

        if (at == length)
            break;

        ++at;
    }

    return elements >= 2;
}

int dbusd_unique_valid(const char* name) {
    if (name == NULL || name[0] != ':')
        return 0;

    const char* cursor = name + 1;

    if (!is_digit(*cursor))
        return 0;

    while (is_digit(*cursor)) {
        ++cursor;
    }

    if (*cursor++ != '.' || !is_digit(*cursor))
        return 0;

    while (is_digit(*cursor)) {
        ++cursor;
    }

    return *cursor == '\0';
}

int dbusd_names_add(struct dbusd_names* names, char* unique, size_t capacity) {
    for (int id = 1; id <= DBUSD_MAX_CONNECTIONS; ++id) {
        if (names->connections[id].used)
            continue;

        if (snprintf(unique, capacity, ":1.%d", names->next_unique - 1) < 0)
            return 0;

        ++names->next_unique;

        names->connections[id].used = 1;

        snprintf(names->connections[id].unique, sizeof names->connections[id].unique,
                 "%s", unique);

        return id;
    }

    return 0;
}

static void promote(struct well_known* entry) {
    if (entry->queue_count == 0) {
        entry->owner = 0;
        entry->flags = 0;

        return;
    }

    entry->owner = entry->queue[0].id;
    entry->flags = entry->queue[0].flags;

    memmove(&entry->queue[0], &entry->queue[1],
            (entry->queue_count - 1) * sizeof entry->queue[0]);

    --entry->queue_count;
}

void dbusd_names_remove(struct dbusd_names* names, int id) {
    if (id <= 0 || id > DBUSD_MAX_CONNECTIONS || !names->connections[id].used)
        return;

    names->connections[id].used      = 0;
    names->connections[id].unique[0] = '\0';

    for (size_t index = 0; index < DBUSD_MAX_WELL_KNOWN; ++index) {
        struct well_known* entry = &names->names[index];

        if (entry->owner == id) {
            promote(entry);

            if (entry->owner == 0) {
                entry->name[0] = '\0';
                entry->flags   = 0;
            }

            continue;
        }

        for (size_t queued = 0; queued < entry->queue_count; ++queued) {
            if (entry->queue[queued].id != id)
                continue;

            memmove(&entry->queue[queued], &entry->queue[queued + 1],
                    (entry->queue_count - queued - 1) * sizeof entry->queue[0]);
            --entry->queue_count;
            break;
        }
    }
}

const char* dbusd_names_unique(const struct dbusd_names* names, int id) {
    if (id <= 0 || id > DBUSD_MAX_CONNECTIONS || !names->connections[id].used)
        return NULL;

    return names->connections[id].unique;
}

static struct well_known* find(struct dbusd_names* names, const char* name) {
    for (size_t index = 0; index < DBUSD_MAX_WELL_KNOWN; ++index) {
        if (names->names[index].name[0] != '\0' &&
            strcmp(names->names[index].name, name) == 0)
            return &names->names[index];
    }

    return NULL;
}

static const struct well_known* find_const(const struct dbusd_names* names,
                                           const char*               name) {
    for (size_t index = 0; index < DBUSD_MAX_WELL_KNOWN; ++index) {
        if (names->names[index].name[0] != '\0' &&
            strcmp(names->names[index].name, name) == 0)
            return &names->names[index];
    }

    return NULL;
}

int dbusd_names_owner(const struct dbusd_names* names, const char* name) {
    if (names == NULL || name == NULL)
        return 0;

    if (name[0] == ':') {
        for (int id = 1; id <= DBUSD_MAX_CONNECTIONS; ++id) {
            if (names->connections[id].used &&
                strcmp(names->connections[id].unique, name) == 0)
                return id;
        }

        return 0;
    }

    const struct well_known* entry = find_const(names, name);

    return entry == NULL || entry->owner == 0 ? 0 : entry->owner;
}

int dbusd_names_request(struct dbusd_names* names, int id, const char* name,
                        uint32_t flags, uint32_t* result) {
    if (names == NULL || result == NULL || !dbusd_name_valid(name) ||
        names->connections[id].used == 0)
        return -1;

    struct well_known* entry = find(names, name);
    if (entry == NULL) {
        for (size_t index = 0; index < DBUSD_MAX_WELL_KNOWN; ++index) {
            if (names->names[index].name[0] != '\0')
                continue;

            entry = &names->names[index];

            snprintf(entry->name, sizeof entry->name, "%s", name);

            entry->owner = id;
            entry->flags = flags & DBUSD_NAME_ALLOW_REPLACEMENT;
            *result      = DBUSD_REQUEST_PRIMARY_OWNER;

            return 0;
        }

        *result = DBUSD_REQUEST_IN_QUEUE;

        return 0;
    }

    if (entry->owner == id) {
        entry->flags = flags & DBUSD_NAME_ALLOW_REPLACEMENT;
        *result      = DBUSD_REQUEST_ALREADY_OWNER;

        return 0;
    }

    if ((flags & DBUSD_NAME_REPLACE_EXISTING) != 0 &&
        (entry->flags & DBUSD_NAME_ALLOW_REPLACEMENT) != 0) {
        entry->owner = id;
        entry->flags = flags & DBUSD_NAME_ALLOW_REPLACEMENT;
        *result      = DBUSD_REQUEST_PRIMARY_OWNER;

        return 0;
    }

    if ((flags & DBUSD_NAME_DO_NOT_QUEUE) != 0) {
        *result = DBUSD_REQUEST_EXISTS;

        return 0;
    }

    for (size_t index = 0; index < entry->queue_count; ++index) {
        if (entry->queue[index].id == id) {
            *result = DBUSD_REQUEST_IN_QUEUE;

            return 0;
        }
    }

    if (entry->queue_count < DBUSD_NAME_QUEUE_MAX) {
        entry->queue[entry->queue_count].id    = id;
        entry->queue[entry->queue_count].flags = flags & DBUSD_NAME_ALLOW_REPLACEMENT;

        ++entry->queue_count;
    }

    *result = DBUSD_REQUEST_IN_QUEUE;

    return 0;
}

int dbusd_names_release(struct dbusd_names* names, int id, const char* name,
                        uint32_t* result) {
    if (names == NULL || result == NULL || name == NULL)
        return -1;

    struct well_known* entry = find(names, name);
    if (entry == NULL) {
        *result = DBUSD_RELEASE_NON_EXISTENT;

        return 0;
    }

    if (entry->owner != id) {
        for (size_t index = 0; index < entry->queue_count; ++index) {
            if (entry->queue[index].id != id)
                continue;

            memmove(&entry->queue[index], &entry->queue[index + 1],
                    (entry->queue_count - index - 1) * sizeof entry->queue[0]);
            --entry->queue_count;
            break;
        }

        *result = DBUSD_RELEASE_NOT_OWNER;

        return 0;
    }

    promote(entry);

    if (entry->owner == 0)
        entry->name[0] = '\0';

    *result = DBUSD_RELEASE_RELEASED;

    return 0;
}

size_t dbusd_names_list(const struct dbusd_names* names, char list[][DBUSD_NAME_MAX],
                        size_t capacity) {
    size_t written = 0;

    for (int id = 1; id <= DBUSD_MAX_CONNECTIONS && written < capacity; ++id) {
        if (!names->connections[id].used)
            continue;

        snprintf(list[written++], DBUSD_NAME_MAX, "%s", names->connections[id].unique);
    }

    for (size_t index = 0; index < DBUSD_MAX_WELL_KNOWN && written < capacity; ++index) {
        if (names->names[index].name[0] == '\0')
            continue;

        snprintf(list[written++], DBUSD_NAME_MAX, "%s", names->names[index].name);
    }

    return written;
}

size_t dbusd_names_owned_by(const struct dbusd_names* names, int id,
                            char list[][DBUSD_NAME_MAX], size_t capacity) {
    size_t written = 0;

    for (size_t index = 0; index < DBUSD_MAX_WELL_KNOWN && written < capacity; ++index) {
        if (names->names[index].name[0] == '\0' || names->names[index].owner != id)
            continue;

        snprintf(list[written++], DBUSD_NAME_MAX, "%s", names->names[index].name);
    }

    return written;
}
