#include "config.h"

#include <astia/utils/yaml.h>

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail(char* error, size_t error_size, const char* format, ...) {
    va_list arguments;

    if (error != NULL && error_size != 0) {
        va_start(arguments, format);
        vsnprintf(error, error_size, format, arguments);
        va_end(arguments);
    }

    return -1;
}

static int copy_scalar(char* destination, size_t capacity, const struct yaml_value* value,
                       const char* key, char* error, size_t error_size) {
    const char* text = yaml_scalar(value);
    if (text == NULL)
        return fail(error, error_size, "'%s' must be a scalar", key);

    const size_t length = strlen(text);

    if (length + 1 > capacity)
        return fail(error, error_size, "'%s' is too long", key);

    memcpy(destination, text, length + 1);

    return 0;
}

static int parse_u64(const struct yaml_value* value, const char* key, uint64_t* out,
                     char* error, size_t error_size) {
    const char* text = yaml_scalar(value);

    if (text == NULL || text[0] == '\0')
        return fail(error, error_size, "'%s' must be a number", key);

    char* end = NULL;

    errno = 0;

    const unsigned long long parsed = strtoull(text, &end, 10);

    if (errno != 0 || end == text || *end != '\0')
        return fail(error, error_size, "'%s' must be a number", key);

    *out = (uint64_t) parsed;

    return 0;
}

static int parse_u32(const struct yaml_value* value, const char* key, uint32_t* out,
                     char* error, size_t error_size) {
    uint64_t parsed = 0;

    if (parse_u64(value, key, &parsed, error, error_size) != 0)
        return -1;

    if (parsed > UINT32_MAX)
        return fail(error, error_size, "'%s' is out of range", key);

    *out = (uint32_t) parsed;

    return 0;
}

static int parse_allow(const char* text, enum dbusd_permission* out) {
    if (strcmp(text, "send") == 0)
        *out = DBUSD_ALLOW_SEND;
    else if (strcmp(text, "receive") == 0)
        *out = DBUSD_ALLOW_RECEIVE;
    else if (strcmp(text, "own") == 0)
        *out = DBUSD_ALLOW_OWN;
    else
        return -1;

    return 0;
}

static int parse_limits(const struct yaml_value* limits, struct dbusd_config* config,
                        char* error, size_t error_size) {
    if (yaml_type_of(limits) != YAML_MAPPING)
        return fail(error, error_size, "'limits' must be a mapping");

    for (const struct yaml_value* entry = yaml_mapping_first(limits); entry != NULL;
         entry                          = yaml_next(entry)) {
        const char* key = yaml_key(entry);

        if (strcmp(key, "max_message") == 0) {
            if (parse_u64(entry, key, &config->max_message, error, error_size) != 0)
                return -1;
        }
        else if (strcmp(key, "max_connections") == 0) {
            if (parse_u32(entry, key, &config->max_connections, error, error_size) != 0)
                return -1;
        }
        else {
            return fail(error, error_size, "unknown limits key '%s'", key);
        }
    }

    return 0;
}

static int parse_policy(const struct yaml_value* list, struct dbusd_config* config,
                        char* error, size_t error_size) {
    if (yaml_type_of(list) != YAML_SEQUENCE)
        return fail(error, error_size, "'policy' must be a sequence");

    const size_t count = yaml_sequence_count(list);

    for (size_t index = 0; index < count; ++index) {
        if (config->policy_count == DBUSD_MAX_POLICIES)
            return fail(error, error_size, "too many policy entries");

        struct dbusd_policy* policy = &config->policies[config->policy_count];

        const struct yaml_value* item = yaml_sequence_at(list, index);

        if (yaml_type_of(item) != YAML_MAPPING)
            return fail(error, error_size, "policy entry %zu must be a mapping", index);

        for (const struct yaml_value* entry = yaml_mapping_first(item); entry != NULL;
             entry                          = yaml_next(entry)) {
            const char* key = yaml_key(entry);

            if (strcmp(key, "user") == 0) {
                if (copy_scalar(policy->user, sizeof policy->user, entry, key, error,
                                error_size) != 0)
                    return -1;
            }
            else if (strcmp(key, "allow") == 0) {
                if (yaml_type_of(entry) == YAML_SCALAR &&
                    strcmp(yaml_scalar(entry), "all") == 0) {
                    policy->allow_all = 1;

                    continue;
                }

                if (yaml_type_of(entry) != YAML_SEQUENCE)
                    return fail(error, error_size, "'allow' must be 'all' or a sequence");

                const size_t allowed = yaml_sequence_count(entry);

                for (size_t item_index = 0; item_index < allowed; ++item_index) {
                    if (policy->allow_count == DBUSD_MAX_ALLOW)
                        return fail(error, error_size, "too many 'allow' entries");

                    const char* text = yaml_scalar(yaml_sequence_at(entry, item_index));

                    if (text == NULL ||
                        parse_allow(text, &policy->allow[policy->allow_count]) != 0)
                        return fail(error, error_size,
                                    "unknown permission '%s' (send, receive, own)",
                                    text == NULL ? "" : text);

                    ++policy->allow_count;
                }
            }
            else if (strcmp(key, "names") == 0) {
                if (yaml_type_of(entry) != YAML_SEQUENCE)
                    return fail(error, error_size, "'names' must be a sequence");

                const size_t names = yaml_sequence_count(entry);

                for (size_t item_index = 0; item_index < names; ++item_index) {
                    if (policy->name_count == DBUSD_MAX_NAMES)
                        return fail(error, error_size, "too many 'names' entries");

                    if (copy_scalar(policy->names[policy->name_count],
                                    sizeof policy->names[0],
                                    yaml_sequence_at(entry, item_index), "names", error,
                                    error_size) != 0)
                        return -1;

                    ++policy->name_count;
                }
            }
            else {
                return fail(error, error_size, "unknown policy key '%s'", key);
            }
        }

        if (policy->user[0] == '\0')
            return fail(error, error_size, "policy entry %zu has no 'user'", index);

        ++config->policy_count;
    }

    return 0;
}

static int parse_services(const struct yaml_value* list, struct dbusd_config* config,
                          char* error, size_t error_size) {
    if (yaml_type_of(list) != YAML_SEQUENCE)
        return fail(error, error_size, "'services' must be a sequence");

    const size_t count = yaml_sequence_count(list);

    for (size_t index = 0; index < count; ++index) {
        if (config->service_count == DBUSD_MAX_SERVICES)
            return fail(error, error_size, "too many service entries");

        struct dbusd_service* service = &config->services[config->service_count];

        const struct yaml_value* item = yaml_sequence_at(list, index);

        if (yaml_type_of(item) != YAML_MAPPING)
            return fail(error, error_size, "service entry %zu must be a mapping", index);

        for (const struct yaml_value* entry = yaml_mapping_first(item); entry != NULL;
             entry                          = yaml_next(entry)) {
            const char* key = yaml_key(entry);

            if (strcmp(key, "name") == 0) {
                if (copy_scalar(service->name, sizeof service->name, entry, key, error,
                                error_size) != 0)
                    return -1;
            }
            else if (strcmp(key, "exec") == 0) {
                if (copy_scalar(service->exec, sizeof service->exec, entry, key, error,
                                error_size) != 0)
                    return -1;
            }
            else {
                return fail(error, error_size, "unknown service key '%s'", key);
            }
        }

        if (service->name[0] == '\0' || service->exec[0] == '\0')
            return fail(error, error_size, "service entry %zu needs 'name' and 'exec'",
                        index);

        ++config->service_count;
    }

    return 0;
}

void dbusd_config_defaults(struct dbusd_config* config) {
    memset(config, 0, sizeof *config);

    snprintf(config->listen, sizeof config->listen, "%s", "/run/dbus/system_bus_socket");

    config->max_message     = DBUSD_DEFAULT_MAX_MESSAGE;
    config->max_connections = DBUSD_DEFAULT_MAX_CONNECTIONS;
}

int dbusd_config_parse(const char* text, size_t length, struct dbusd_config* config,
                       char* error, size_t error_size) {
    if (text == NULL || config == NULL)
        return -1;

    dbusd_config_defaults(config);

    struct yaml_document document;

    char reason[256] = {0};

    if (yaml_parse(text, length, &document, reason, sizeof reason) != 0)
        return fail(error, error_size, "%s", reason);

    const struct yaml_value* root = yaml_root(&document);

    if (yaml_type_of(root) != YAML_MAPPING) {
        yaml_document_free(&document);

        return fail(error, error_size, "the document must be a mapping");
    }

    int status = 0;

    for (const struct yaml_value* entry      = yaml_mapping_first(root);
         entry != NULL && status == 0; entry = yaml_next(entry)) {
        const char* key = yaml_key(entry);

        if (strcmp(key, "listen") == 0)
            status = copy_scalar(config->listen, sizeof config->listen, entry, key, error,
                                 error_size);
        else if (strcmp(key, "limits") == 0)
            status = parse_limits(entry, config, error, error_size);
        else if (strcmp(key, "policy") == 0)
            status = parse_policy(entry, config, error, error_size);
        else if (strcmp(key, "services") == 0)
            status = parse_services(entry, config, error, error_size);
        else
            status = fail(error, error_size, "unknown key '%s'", key);
    }

    yaml_document_free(&document);

    return status;
}

int dbusd_config_load(const char* path, struct dbusd_config* config, char* error,
                      size_t error_size) {
    FILE* file = fopen(path, "r");
    if (file == NULL)
        return fail(error, error_size, "cannot read %s: %s", path, strerror(errno));

    char   buffer[8192];
    size_t used = fread(buffer, 1, sizeof buffer - 1, file);

    const int failed = ferror(file) != 0;

    fclose(file);

    if (failed)
        return fail(error, error_size, "cannot read %s", path);

    buffer[used] = '\0';

    return dbusd_config_parse(buffer, used, config, error, error_size);
}
