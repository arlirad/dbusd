#include "match.h"

#include <stdio.h>
#include <string.h>

void dbusd_matches_clear(struct dbusd_matches* matches) {
    memset(matches, 0, sizeof *matches);
}

static int copy_rule(char* destination, size_t capacity, const char* rule) {
    const size_t length = strlen(rule);

    if (length + 1 > capacity)
        return -1;

    memcpy(destination, rule, length + 1);

    return 0;
}

int dbusd_matches_add(struct dbusd_matches* matches, const char* rule, char* error,
                      size_t error_size) {
    if (matches == NULL || rule == NULL || rule[0] == '\0') {
        if (error != NULL && error_size != 0)
            snprintf(error, error_size, "empty match rule");

        return -1;
    }

    for (size_t index = 0; index < matches->count; ++index) {
        if (strcmp(matches->rules[index], rule) == 0)
            return 0;
    }

    if (matches->count == DBUSD_MATCH_MAX) {
        if (error != NULL && error_size != 0)
            snprintf(error, error_size, "too many match rules");

        return -1;
    }

    if (copy_rule(matches->rules[matches->count], DBUSD_MATCH_TEXT_MAX, rule) != 0) {
        if (error != NULL && error_size != 0)
            snprintf(error, error_size, "match rule is too long");

        return -1;
    }

    ++matches->count;

    return 0;
}

int dbusd_matches_remove(struct dbusd_matches* matches, const char* rule) {
    if (matches == NULL || rule == NULL)
        return -1;

    for (size_t index = 0; index < matches->count; ++index) {
        if (strcmp(matches->rules[index], rule) != 0)
            continue;

        memmove(&matches->rules[index], &matches->rules[index + 1],
                (matches->count - index - 1) * DBUSD_MATCH_TEXT_MAX);

        --matches->count;
        memset(matches->rules[matches->count], 0, DBUSD_MATCH_TEXT_MAX);

        return 0;
    }

    return -1;
}

/* Value of one key in a comma-separated rule, unquoted, or NULL.  The caller
 * provides the buffer for the unquoted text. */
static const char* rule_value(const char* rule, const char* key, char* buffer,
                              size_t capacity) {
    const size_t key_length = strlen(key);

    const char* cursor = rule;

    while (*cursor != '\0') {
        while (*cursor == ' ' || *cursor == ',') {
            ++cursor;
        }

        if (strncmp(cursor, key, key_length) != 0 || cursor[key_length] != '=') {
            // Skip this pair.
            while (*cursor != '\0' && *cursor != ',') {
                ++cursor;
            }

            continue;
        }

        cursor += key_length + 1;

        char quote = 0;

        if (*cursor == '\'' || *cursor == '"')
            quote = *cursor++;

        size_t used = 0;

        while (*cursor != '\0' && (quote != 0 ? *cursor != quote : *cursor != ',')) {
            if (used + 1 < capacity)
                buffer[used++] = *cursor;

            ++cursor;
        }

        buffer[used] = '\0';

        return buffer;
    }

    return NULL;
}

static int field_matches(const char* expected, const char* actual) {
    return expected == NULL || (actual != NULL && strcmp(expected, actual) == 0);
}

static int rule_matches(const char* rule, const struct dbusd_signal* signal) {
    char value[DBUSD_MATCH_TEXT_MAX];

    const char* type = rule_value(rule, "type", value, sizeof value);

    if (type != NULL && strcmp(type, "signal") != 0)
        return 0;

    if (!field_matches(rule_value(rule, "sender", value, sizeof value), signal->sender))
        return 0;

    if (!field_matches(rule_value(rule, "path", value, sizeof value), signal->path))
        return 0;

    if (!field_matches(rule_value(rule, "interface", value, sizeof value),
                       signal->interface))
        return 0;

    if (!field_matches(rule_value(rule, "member", value, sizeof value), signal->member))
        return 0;

    if (!field_matches(rule_value(rule, "destination", value, sizeof value),
                       signal->destination))
        return 0;

    // Keys with argument matching cannot be evaluated without the body; do not
    // pretend they matched.
    if (rule_value(rule, "arg0", value, sizeof value) != NULL)
        return 0;

    return 1;
}

int dbusd_matches_signal(const struct dbusd_matches* matches,
                         const struct dbusd_signal*  signal) {
    if (matches == NULL || signal == NULL)
        return 0;

    for (size_t index = 0; index < matches->count; ++index) {
        if (rule_matches(matches->rules[index], signal))
            return 1;
    }

    return 0;
}
