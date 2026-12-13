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

void dbusd_names_remove(struct dbusd_names* names, int id) {
    if (id <= 0 || id > DBUSD_MAX_CONNECTIONS || !names->connections[id].used)
        return;

    names->connections[id].used      = 0;
    names->connections[id].unique[0] = '\0';

    for (size_t index = 0; index < DBUSD_MAX_WELL_KNOWN; ++index) {
        if (names->names[index].owner == id) {
            names->names[index].owner   = 0;
            names->names[index].name[0] = '\0';
            names->names[index].flags   = 0;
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

    *result = (flags & DBUSD_NAME_DO_NOT_QUEUE) != 0 ? DBUSD_REQUEST_EXISTS
                                                     : DBUSD_REQUEST_IN_QUEUE;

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
        *result = DBUSD_RELEASE_NOT_OWNER;

        return 0;
    }

    entry->name[0] = '\0';
    entry->owner   = 0;
    entry->flags   = 0;
    *result        = DBUSD_RELEASE_RELEASED;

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
