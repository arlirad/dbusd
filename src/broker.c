#define _GNU_SOURCE 1

#include "broker.h"

#include "message.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <sys/wait.h>

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// Older libc headers predate the kernel's SO_PEERCRED support; the option and
// the structure are the Linux ones either way.
#ifndef SO_PEERCRED
#define SO_PEERCRED 17
struct ucred {
    pid_t pid;
    uid_t uid;
    gid_t gid;
};
#endif

#define DBUSD_BUS_NAME "org.freedesktop.DBus"
#define DBUSD_BUS_PATH "/org/freedesktop/DBus"

static const char bus_introspection[] =
    "<!DOCTYPE node PUBLIC \"-//freedesktop//DTD D-BUS Object Introspection 1.0//EN\"\n"
    " \"http://www.freedesktop.org/standards/dbus/1.0/introspect.dtd\">\n"
    "<node>\n"
    "  <interface name=\"org.freedesktop.DBus\">\n"
    "    <method name=\"Hello\"><arg direction=\"out\" type=\"s\"/></method>\n"
    "    <method name=\"RequestName\"><arg direction=\"in\" type=\"s\"/>"
    "<arg direction=\"in\" type=\"u\"/><arg direction=\"out\" type=\"u\"/></method>\n"
    "    <method name=\"ReleaseName\"><arg direction=\"in\" type=\"s\"/>"
    "<arg direction=\"out\" type=\"u\"/></method>\n"
    "    <method name=\"ListNames\"><arg direction=\"out\" type=\"as\"/></method>\n"
    "    <method name=\"GetNameOwner\"><arg direction=\"in\" type=\"s\"/>"
    "<arg direction=\"out\" type=\"s\"/></method>\n"
    "    <method name=\"NameHasOwner\"><arg direction=\"in\" type=\"s\"/>"
    "<arg direction=\"out\" type=\"b\"/></method>\n"
    "    <method name=\"AddMatch\"><arg direction=\"in\" type=\"s\"/></method>\n"
    "    <method name=\"RemoveMatch\"><arg direction=\"in\" type=\"s\"/></method>\n"
    "    <method name=\"GetId\"><arg direction=\"out\" type=\"s\"/></method>\n"
    "    <method name=\"GetConnectionUnixUser\"><arg direction=\"in\" type=\"s\"/>"
    "<arg direction=\"out\" type=\"u\"/></method>\n"
    "    <method name=\"GetConnectionUnixProcessID\">"
    "<arg direction=\"in\" type=\"s\"/><arg direction=\"out\" type=\"u\"/></method>\n"
    "    <signal name=\"NameOwnerChanged\"><arg type=\"s\"/><arg type=\"s\"/>"
    "<arg type=\"s\"/></signal>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Introspectable\">\n"
    "    <method name=\"Introspect\"><arg direction=\"out\" type=\"s\"/></method>\n"
    "  </interface>\n"
    "  <interface name=\"org.freedesktop.DBus.Peer\">\n"
    "    <method name=\"Ping\"/>\n"
    "    <method name=\"GetMachineId\"><arg direction=\"out\" type=\"s\"/></method>\n"
    "  </interface>\n"
    "</node>\n";

static uint32_t load_u32(const uint8_t* data, int big_endian) {
    if (big_endian)
        return (uint32_t) data[0] << 24 | (uint32_t) data[1] << 16 |
               (uint32_t) data[2] << 8 | data[3];

    return (uint32_t) data[3] << 24 | (uint32_t) data[2] << 16 | (uint32_t) data[1] << 8 |
           data[0];
}

static void store_u32(uint8_t* data, uint32_t value) {
    data[0] = (uint8_t) value;
    data[1] = (uint8_t) (value >> 8);
    data[2] = (uint8_t) (value >> 16);
    data[3] = (uint8_t) (value >> 24);
}

static void close_fds(const int* fds, size_t count) {
    for (size_t index = 0; index < count; ++index) {
        if (fds[index] >= 0)
            close(fds[index]);
    }
}

/* Total size the fixed header declares, even before the body arrived. */
static size_t declared_size(const uint8_t* data, size_t size) {
    if (size < DBUS_HEADER_SIZE || (data[0] != 'l' && data[0] != 'B'))
        return 0;

    const int big_endian = data[0] == 'B';

    const uint32_t body_length   = load_u32(data + 4, big_endian);
    const uint32_t fields_length = load_u32(data + 12, big_endian);

    const size_t fields_end = (size_t) DBUS_HEADER_SIZE + fields_length;

    if (fields_end < DBUS_HEADER_SIZE)
        return 0;

    const size_t body_offset = (fields_end + 7u) & ~(size_t) 7u;

    if (body_offset > DBUS_MAX_MESSAGE || body_length > DBUS_MAX_MESSAGE - body_offset)
        return 0;

    return body_offset + body_length;
}

static struct dbusd_connection* connection_by_id(struct dbusd_broker* broker, int id) {
    if (id == 0)
        return NULL;

    for (int index = 0; index < DBUSD_BROKER_CONNECTIONS; ++index) {
        if (broker->connections[index].used && broker->connections[index].id == id)
            return &broker->connections[index];
    }

    return NULL;
}

static void append_raw(struct dbusd_connection* connection, const uint8_t* data,
                       size_t size) {
    if (size > sizeof connection->output - connection->output_used) {
        fprintf(stderr, "dbusd: output buffer full, dropping %zu bytes\n", size);

        return;
    }

    memcpy(connection->output + connection->output_used, data, size);

    connection->output_used += size;
}

static int append_message(struct dbusd_connection* connection, uint8_t type,
                          uint8_t flags, uint32_t serial,
                          const struct dbus_fields* fields, const void* body,
                          uint32_t body_length) {
    size_t written = 0;

    if (dbus_message_build(connection->output + connection->output_used,
                           sizeof connection->output - connection->output_used, &written,
                           type, flags, serial, fields, body, body_length) != 0) {
        fprintf(stderr, "dbusd: message does not fit the output buffer\n");

        return -1;
    }

    connection->output_used += written;

    return 0;
}

static void emit_name_owner_changed(struct dbusd_broker* broker, const char* name,
                                    const char* old_owner, const char* new_owner);

static void owner_changed(struct dbusd_broker* broker, const char* name,
                          const char* old_unique, int new_owner);

static void flush_activation(struct dbusd_broker* broker, const char* name,
                             struct dbusd_connection* owner);

static uint64_t now_ms();

static void reply_error_serial(struct dbusd_broker*     broker,
                               struct dbusd_connection* connection, uint32_t reply_serial,
                               const char* name, const char* text);

static int build_delivery(struct dbusd_broker* broker, struct dbusd_connection* source,
                          const struct dbus_header* header, const uint8_t* data,
                          uint8_t* out, size_t capacity, size_t* written);

static void close_connection(struct dbusd_broker*     broker,
                             struct dbusd_connection* connection) {
    if (!connection->used)
        return;

    char unique[DBUSD_UNIQUE_MAX] = {0};

    const char* name = dbusd_names_unique(&broker->names, connection->id);

    if (name != NULL)
        snprintf(unique, sizeof unique, "%s", name);

    const int helloed = connection->helloed;

    char owned[DBUSD_MAX_WELL_KNOWN][DBUSD_NAME_MAX];

    const size_t owned_count =
        dbusd_names_owned_by(&broker->names, connection->id, owned, DBUSD_MAX_WELL_KNOWN);

    connection->used = 0;

    dbusd_names_remove(&broker->names, connection->id);

    for (size_t index = 0; index < owned_count; ++index) {
        owner_changed(broker, owned[index], unique,
                      dbusd_names_owner(&broker->names, owned[index]));
    }

    dbusd_matches_clear(&connection->matches);

    close_fds(connection->incoming_fds, connection->incoming_fd_count);

    connection->incoming_fd_count = 0;

    for (size_t index = 0; index < connection->batch_count; ++index) {
        close_fds(connection->batches[index].fds, connection->batches[index].count);
    }

    connection->batch_count = 0;

    for (size_t index = 0; index < DBUSD_PENDING_MAX; ++index) {
        struct dbusd_pending* pending = &broker->pending[index];

        if (!pending->used || pending->caller_id != connection->id)
            continue;

        close_fds(pending->fds, pending->fd_count);
        free(pending->message);

        *pending = (struct dbusd_pending){0};

        --broker->pending_count;
    }

    if (connection->fd >= 0)
        close(connection->fd);

    connection->fd = -1;

    if (helloed)
        emit_name_owner_changed(broker, unique, unique, "");
}

void dbusd_broker_init(struct dbusd_broker* broker, const struct dbusd_config* config) {
    memset(broker, 0, sizeof *broker);

    broker->listen_fd = -1;
    broker->config    = config;
    broker->running   = 1;

    dbusd_names_init(&broker->names);

    for (size_t index = 0; index < config->policy_count; ++index) {
        const char* user = config->policies[index].user;

        broker->policy_uid[index] = UINT32_MAX;

        if (strcmp(user, "*") == 0) {
            broker->policy_wildcard[index] = 1;

            continue;
        }

        char* end = NULL;

        unsigned long number = strtoul(user, &end, 10);

        if (end != user && *end == '\0') {
            broker->policy_uid[index] = (uint32_t) number;

            continue;
        }

        struct passwd* entry = getpwnam(user);
        if (entry != NULL)
            broker->policy_uid[index] = entry->pw_uid;
    }

    struct timespec now = {0, 0};

    clock_gettime(CLOCK_REALTIME, &now);

    const uint64_t seed = (uint64_t) now.tv_sec * 1000000007u ^
                          (uint64_t) now.tv_nsec * 2654435761u ^
                          ((uint64_t) getpid() << 32);

    uint64_t state = seed;

    for (int index = 0; index < 32; index += 2) {
        // splitmix64: one step per byte pair.
        state += 0x9e3779b97f4a7c15u;

        uint64_t value = state;

        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9u;
        value = (value ^ (value >> 27)) * 0x94d049bb133111ebu;
        value ^= value >> 31;

        static const char hex[] = "0123456789abcdef";

        broker->guid[index]     = hex[(value >> 4) & 0xf];
        broker->guid[index + 1] = hex[value & 0xf];
    }
}

static int make_parents(const char* path) {
    char buffer[DBUSD_PATH_MAX];

    if (strlen(path) + 1 > sizeof buffer)
        return -1;

    strcpy(buffer, path);

    char* slash = strrchr(buffer, '/');

    if (slash == NULL || slash == buffer)
        return 0;

    *slash = '\0';

    for (char* cursor = buffer + 1; *cursor != '\0'; ++cursor) {
        if (*cursor != '/')
            continue;

        *cursor = '\0';

        (void) mkdir(buffer, 0755);

        *cursor = '/';
    }

    (void) mkdir(buffer, 0755);

    return 0;
}

int dbusd_broker_listen(struct dbusd_broker* broker, const char* path) {
    if (broker == NULL || path == NULL || path[0] == '\0')
        return -1;

    (void) make_parents(path);

    const int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        fprintf(stderr, "dbusd: socket: %s\n", strerror(errno));

        return -1;
    }

    struct sockaddr_un address;

    memset(&address, 0, sizeof address);

    address.sun_family = AF_UNIX;

    if (strlen(path) + 1 > sizeof address.sun_path) {
        close(fd);

        return -1;
    }

    strcpy(address.sun_path, path);
    (void) unlink(path);

    if (bind(fd, (struct sockaddr*) &address, sizeof address) < 0 || listen(fd, 16) < 0) {
        fprintf(stderr, "dbusd: cannot listen on %s: %s\n", path, strerror(errno));
        close(fd);

        return -1;
    }

    broker->listen_fd = fd;

    snprintf(broker->address, sizeof broker->address, "%s", path);

    return 0;
}

void dbusd_broker_stop(struct dbusd_broker* broker) {
    if (broker != NULL)
        broker->running = 0;
}

/* ---- services -------------------------------------------------------- */

static int spawn_service(struct dbusd_broker*        broker,
                         const struct dbusd_service* service) {
    const pid_t child = fork();
    if (child < 0)
        return -1;

    if (child != 0)
        return 0;

    // The service must not inherit the bus's sockets.
    close(broker->listen_fd);

    for (int index = 0; index < DBUSD_BROKER_CONNECTIONS; ++index) {
        if (broker->connections[index].used)
            close(broker->connections[index].fd);
    }

    char address[DBUSD_PATH_MAX + 32];

    snprintf(address, sizeof address, "unix:path=%s", broker->address);
    setenv("DBUS_SYSTEM_BUS_ADDRESS", address, 1);
    setenv("DBUS_SESSION_BUS_ADDRESS", address, 1);

    execl("/bin/sh", "sh", "-c", service->exec, (char*) NULL);

    _exit(127);
}

static const struct dbusd_service* service_named(struct dbusd_broker* broker,
                                                 const char*          name) {
    for (size_t index = 0; index < broker->config->service_count; ++index) {
        if (strcmp(broker->config->services[index].name, name) == 0)
            return &broker->config->services[index];
    }

    return NULL;
}

static uint64_t now_ms() {
    struct timespec now = {0, 0};

    clock_gettime(CLOCK_MONOTONIC, &now);

    return (uint64_t) now.tv_sec * 1000u + (uint64_t) now.tv_nsec / 1000000u;
}

static int activation_pending(struct dbusd_broker* broker, const char* name) {
    for (size_t index = 0; index < DBUSD_PENDING_MAX; ++index) {
        if (broker->pending[index].used &&
            strcmp(broker->pending[index].service, name) == 0)
            return 1;
    }

    return 0;
}

static int queue_activation(struct dbusd_broker*      broker,
                            struct dbusd_connection*  connection,
                            const struct dbus_header* header, const uint8_t* data,
                            const char* service, int* fds, size_t fd_count) {
    struct dbusd_pending* slot = NULL;

    for (size_t index = 0; index < DBUSD_PENDING_MAX; ++index) {
        if (!broker->pending[index].used) {
            slot = &broker->pending[index];

            break;
        }
    }

    if (slot == NULL)
        return -1;

    const size_t capacity = (size_t) header->body_offset + header->body_length + 256;

    uint8_t* message = malloc(capacity);

    if (message == NULL)
        return -1;

    size_t written = 0;

    if (build_delivery(broker, connection, header, data, message, capacity, &written) !=
        0) {
        free(message);

        return -1;
    }

    slot->used          = 1;
    slot->caller_id     = connection->id;
    slot->caller_serial = header->serial;
    slot->message       = message;
    slot->size          = written;
    slot->deadline_ms   = now_ms() + DBUSD_ACTIVATION_TIMEOUT_MS;
    slot->fd_count      = fd_count;

    for (size_t index = 0; index < fd_count; ++index) {
        slot->fds[index] = fds[index];
    }

    snprintf(slot->service, sizeof slot->service, "%s", service);

    ++broker->pending_count;

    return 0;
}

static void flush_activation(struct dbusd_broker* broker, const char* name,
                             struct dbusd_connection* owner) {
    for (size_t index = 0; index < DBUSD_PENDING_MAX; ++index) {
        struct dbusd_pending* pending = &broker->pending[index];

        if (!pending->used || strcmp(pending->service, name) != 0)
            continue;

        const size_t start = owner->output_used;

        append_raw(owner, pending->message, pending->size);

        if (pending->fd_count != 0 && owner->fd_support &&
            owner->batch_count < DBUSD_MAX_FD_BATCHES) {
            struct dbusd_fd_batch* batch = &owner->batches[owner->batch_count++];

            batch->offset = start;
            batch->count  = pending->fd_count;

            for (size_t fd = 0; fd < pending->fd_count; ++fd) {
                batch->fds[fd] = pending->fds[fd];
            }
        }
        else {
            close_fds(pending->fds, pending->fd_count);
        }

        free(pending->message);

        *pending = (struct dbusd_pending){0};

        --broker->pending_count;
    }
}

static void expire_activations(struct dbusd_broker* broker) {
    const uint64_t now = now_ms();

    for (size_t index = 0; index < DBUSD_PENDING_MAX; ++index) {
        struct dbusd_pending* pending = &broker->pending[index];

        if (!pending->used || pending->deadline_ms > now)
            continue;

        struct dbusd_connection* caller = connection_by_id(broker, pending->caller_id);
        if (caller != NULL)
            reply_error_serial(broker, caller, pending->caller_serial,
                               "org.freedesktop.DBus.Error.Spawn.ChildExited",
                               "the service did not claim its name");

        free(pending->message);

        *pending = (struct dbusd_pending){0};

        --broker->pending_count;
    }
}

/* ---- policy ---------------------------------------------------------- */

static int pattern_matches(const char* pattern, const char* name) {
    if (name == NULL)
        return 0;

    const size_t length = strlen(pattern);

    if (length > 0 && pattern[length - 1] == '*')
        return strncmp(pattern, name, length - 1) == 0;

    return strcmp(pattern, name) == 0;
}

static int names_match(const struct dbusd_policy* policy, const char* name) {
    if (policy->name_count == 0)
        return 1;

    for (size_t index = 0; index < policy->name_count; ++index) {
        if (pattern_matches(policy->names[index], name))
            return 1;
    }

    return 0;
}

/// Every matching rule can grant; nothing grants by default once a policy
/// exists.  An empty policy list keeps the bus open (the development default).
static int policy_allows(struct dbusd_broker* broker, struct dbusd_connection* connection,
                         enum dbusd_permission permission, const char* name) {
    if (broker->config->policy_count == 0)
        return 1;

    const uint32_t uid = connection->auth.peer_uid;

    if (!connection->auth.peer_uid_valid)
        return 0;

    for (size_t index = 0; index < broker->config->policy_count; ++index) {
        const struct dbusd_policy* policy = &broker->config->policies[index];

        if (!broker->policy_wildcard[index] && broker->policy_uid[index] != uid)
            continue;

        if (!names_match(policy, name))
            continue;

        if (policy->allow_all)
            return 1;

        for (size_t allowed = 0; allowed < policy->allow_count; ++allowed) {
            if (policy->allow[allowed] == permission)
                return 1;
        }
    }

    return 0;
}

/* ---- dispatching ----------------------------------------------------- */

static void reply_error(struct dbusd_broker* broker, struct dbusd_connection* connection,
                        const struct dbus_header* call, const char* name,
                        const char* text) {
    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (text != NULL && dbus_writer_string(&writer, text) != 0)
        return;

    const struct dbus_fields fields = {
        .error_name   = name,
        .destination  = dbusd_names_unique(&broker->names, connection->id),
        .sender       = DBUSD_BUS_NAME,
        .signature    = text != NULL ? "s" : NULL,
        .reply_serial = call->serial,
    };

    (void) append_message(connection, DBUS_ERROR, 0, ++broker->next_serial, &fields,
                          broker->scratch, (uint32_t) writer.offset);
}

static void reply_error_serial(struct dbusd_broker*     broker,
                               struct dbusd_connection* connection, uint32_t reply_serial,
                               const char* name, const char* text) {
    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (text != NULL && dbus_writer_string(&writer, text) != 0)
        return;

    const struct dbus_fields fields = {
        .error_name   = name,
        .destination  = dbusd_names_unique(&broker->names, connection->id),
        .sender       = DBUSD_BUS_NAME,
        .signature    = text != NULL ? "s" : NULL,
        .reply_serial = reply_serial,
    };

    (void) append_message(connection, DBUS_ERROR, 0, ++broker->next_serial, &fields,
                          broker->scratch, (uint32_t) writer.offset);
}

static void reply_empty(struct dbusd_broker* broker, struct dbusd_connection* connection,
                        const struct dbus_header* call) {
    const struct dbus_fields fields = {
        .destination  = dbusd_names_unique(&broker->names, connection->id),
        .sender       = DBUSD_BUS_NAME,
        .reply_serial = call->serial,
    };

    (void) append_message(connection, DBUS_METHOD_RETURN, 0, ++broker->next_serial,
                          &fields, NULL, 0);
}

static void reply_u32(struct dbusd_broker* broker, struct dbusd_connection* connection,
                      const struct dbus_header* call, uint32_t value) {
    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (dbus_writer_u32(&writer, value) != 0)
        return;

    const struct dbus_fields fields = {
        .destination  = dbusd_names_unique(&broker->names, connection->id),
        .sender       = DBUSD_BUS_NAME,
        .signature    = "u",
        .reply_serial = call->serial,
    };

    (void) append_message(connection, DBUS_METHOD_RETURN, 0, ++broker->next_serial,
                          &fields, broker->scratch, (uint32_t) writer.offset);
}

static void reply_string(struct dbusd_broker* broker, struct dbusd_connection* connection,
                         const struct dbus_header* call, const char* signature,
                         const char* value) {
    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (dbus_writer_string(&writer, value) != 0)
        return;

    const struct dbus_fields fields = {
        .destination  = dbusd_names_unique(&broker->names, connection->id),
        .sender       = DBUSD_BUS_NAME,
        .signature    = signature,
        .reply_serial = call->serial,
    };

    (void) append_message(connection, DBUS_METHOD_RETURN, 0, ++broker->next_serial,
                          &fields, broker->scratch, (uint32_t) writer.offset);
}

static void reply_boolean(struct dbusd_broker*      broker,
                          struct dbusd_connection*  connection,
                          const struct dbus_header* call, int value) {
    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (dbus_writer_u32(&writer, value != 0 ? 1u : 0u) != 0)
        return;

    const struct dbus_fields fields = {
        .destination  = dbusd_names_unique(&broker->names, connection->id),
        .sender       = DBUSD_BUS_NAME,
        .signature    = "b",
        .reply_serial = call->serial,
    };

    (void) append_message(connection, DBUS_METHOD_RETURN, 0, ++broker->next_serial,
                          &fields, broker->scratch, (uint32_t) writer.offset);
}

static void send_name_signal(struct dbusd_broker*     broker,
                             struct dbusd_connection* connection, const char* member,
                             const char* name) {
    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (dbus_writer_string(&writer, name) != 0)
        return;

    const struct dbus_fields fields = {
        .path        = DBUSD_BUS_PATH,
        .interface   = DBUSD_BUS_NAME,
        .member      = member,
        .destination = dbusd_names_unique(&broker->names, connection->id),
        .sender      = DBUSD_BUS_NAME,
        .signature   = "s",
    };

    (void) append_message(connection, DBUS_SIGNAL, 0, ++broker->next_serial, &fields,
                          broker->scratch, (uint32_t) writer.offset);
}

static void owner_changed(struct dbusd_broker* broker, const char* name,
                          const char* old_unique, int new_owner) {
    const char* new_unique = dbusd_names_unique(&broker->names, new_owner);

    emit_name_owner_changed(broker, name, old_unique != NULL ? old_unique : "",
                            new_unique != NULL ? new_unique : "");

    struct dbusd_connection* connection = connection_by_id(broker, new_owner);
    if (connection == NULL)
        return;

    send_name_signal(broker, connection, "NameAcquired", name);

    if (name[0] != ':')
        flush_activation(broker, name, connection);
}

static void broadcast_signal(struct dbusd_broker*      broker,
                             const struct dbus_fields* fields, const void* body,
                             uint32_t body_length) {
    const struct dbusd_signal signal = {
        .sender    = fields->sender,
        .path      = fields->path,
        .interface = fields->interface,
        .member    = fields->member,
    };

    for (int index = 0; index < DBUSD_BROKER_CONNECTIONS; ++index) {
        struct dbusd_connection* connection = &broker->connections[index];

        if (!connection->used || !connection->helloed)
            continue;

        if (!policy_allows(broker, connection, DBUSD_ALLOW_RECEIVE, NULL))
            continue;

        if (!dbusd_matches_signal(&connection->matches, &signal))
            continue;

        (void) append_message(connection, DBUS_SIGNAL, 0, ++broker->next_serial, fields,
                              body, body_length);
    }
}

static void emit_name_owner_changed(struct dbusd_broker* broker, const char* name,
                                    const char* old_owner, const char* new_owner) {
    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (dbus_writer_string(&writer, name) != 0 ||
        dbus_writer_string(&writer, old_owner) != 0 ||
        dbus_writer_string(&writer, new_owner) != 0)
        return;

    const struct dbus_fields fields = {
        .path      = DBUSD_BUS_PATH,
        .interface = DBUSD_BUS_NAME,
        .member    = "NameOwnerChanged",
        .sender    = DBUSD_BUS_NAME,
        .signature = "sss",
    };

    broadcast_signal(broker, &fields, broker->scratch, (uint32_t) writer.offset);
}

static int body_reader(struct dbus_reader* reader, const struct dbus_header* header,
                       const uint8_t* data) {
    dbus_reader_init(reader, data, header->body_offset + header->body_length,
                     header->body_offset, header->endianness == 'B');

    return 0;
}

static void handle_request_name(struct dbusd_broker*      broker,
                                struct dbusd_connection*  connection,
                                const struct dbus_header* header, const uint8_t* data) {
    struct dbus_reader reader;
    const char*        name  = NULL;
    uint32_t           flags = 0;

    body_reader(&reader, header, data);

    if (dbus_reader_string(&reader, &name) != 0 ||
        dbus_reader_u32(&reader, &flags) != 0) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.InvalidArgs",
                    "expected a name and flags");

        return;
    }

    if (!dbusd_name_valid(name)) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.InvalidArgs",
                    "invalid bus name");

        return;
    }

    if (!policy_allows(broker, connection, DBUSD_ALLOW_OWN, name)) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.AccessDenied",
                    "owning this name is not allowed");

        return;
    }

    const int owner_before = dbusd_names_owner(&broker->names, name);

    uint32_t result = 0;

    if (dbusd_names_request(&broker->names, connection->id, name, flags, &result) != 0) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.Failed",
                    "cannot register the name");

        return;
    }

    const int owner_after = dbusd_names_owner(&broker->names, name);

    if (result == DBUSD_REQUEST_PRIMARY_OWNER) {
        const char* old_unique = dbusd_names_unique(&broker->names, owner_before);

        owner_changed(broker, name, old_unique, owner_after);
    }

    reply_u32(broker, connection, header, result);
}

static void handle_release_name(struct dbusd_broker*      broker,
                                struct dbusd_connection*  connection,
                                const struct dbus_header* header, const uint8_t* data) {
    struct dbus_reader reader;
    const char*        name = NULL;

    body_reader(&reader, header, data);

    if (dbus_reader_string(&reader, &name) != 0) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.InvalidArgs",
                    "expected a name");

        return;
    }

    uint32_t result = 0;

    if (dbusd_names_release(&broker->names, connection->id, name, &result) != 0) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.Failed",
                    "cannot release the name");

        return;
    }

    if (result == DBUSD_RELEASE_RELEASED) {
        const char* unique = dbusd_names_unique(&broker->names, connection->id);

        send_name_signal(broker, connection, "NameLost", name);
        owner_changed(broker, name, unique, dbusd_names_owner(&broker->names, name));
    }

    reply_u32(broker, connection, header, result);
}

static void handle_add_match(struct dbusd_broker*      broker,
                             struct dbusd_connection*  connection,
                             const struct dbus_header* header, const uint8_t* data,
                             int adding) {
    struct dbus_reader reader;
    const char*        rule = NULL;

    body_reader(&reader, header, data);

    if (dbus_reader_string(&reader, &rule) != 0) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.InvalidArgs",
                    "expected a match rule");

        return;
    }

    char error[128] = {0};

    if (adding) {
        if (dbusd_matches_add(&connection->matches, rule, error, sizeof error) != 0) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.MatchRuleInvalid", error);

            return;
        }
    }
    else if (dbusd_matches_remove(&connection->matches, rule) != 0) {
        reply_error(broker, connection, header,
                    "org.freedesktop.DBus.Error.MatchRuleNotFound",
                    "the rule is not registered");

        return;
    }

    reply_empty(broker, connection, header);
}

static void handle_list_names(struct dbusd_broker*      broker,
                              struct dbusd_connection*  connection,
                              const struct dbus_header* header) {
    // The broker is single threaded, so the name table can live here instead
    // of on the (small) kernel stack.
    static char list[DBUSD_MAX_CONNECTIONS + DBUSD_MAX_WELL_KNOWN + 1][DBUSD_NAME_MAX];

    size_t count = dbusd_names_list(&broker->names, list, sizeof list / sizeof list[0]);

    snprintf(list[count], DBUSD_NAME_MAX, "%s", DBUSD_BUS_NAME);
    ++count;

    struct dbus_writer writer;

    dbus_writer_init(&writer, broker->scratch, sizeof broker->scratch, 0, 0);

    if (dbus_writer_u32(&writer, 0) != 0)
        return;

    const size_t start = writer.offset;

    for (size_t index = 0; index < count; ++index) {
        if (dbus_writer_string(&writer, list[index]) != 0)
            return;
    }

    store_u32(broker->scratch, (uint32_t) (writer.offset - start));

    const struct dbus_fields fields = {
        .destination  = dbusd_names_unique(&broker->names, connection->id),
        .sender       = DBUSD_BUS_NAME,
        .signature    = "as",
        .reply_serial = header->serial,
    };

    (void) append_message(connection, DBUS_METHOD_RETURN, 0, ++broker->next_serial,
                          &fields, broker->scratch, (uint32_t) writer.offset);
}

static void handle_bus_call(struct dbusd_broker*      broker,
                            struct dbusd_connection*  connection,
                            const struct dbus_header* header, const uint8_t* data) {
    const char* member    = header->member != NULL ? header->member : "";
    const char* interface = header->interface != NULL ? header->interface : "";

    if (strcmp(member, "Hello") == 0) {
        if (connection->helloed) {
            reply_error(broker, connection, header, "org.freedesktop.DBus.Error.Failed",
                        "Hello was already handled");

            return;
        }

        connection->helloed = 1;

        const char* unique = dbusd_names_unique(&broker->names, connection->id);

        reply_string(broker, connection, header, "s", unique != NULL ? unique : "");
        send_name_signal(broker, connection, "NameAcquired",
                         unique != NULL ? unique : "");
        emit_name_owner_changed(broker, unique != NULL ? unique : "", "",
                                unique != NULL ? unique : "");

        return;
    }

    if (strcmp(interface, "org.freedesktop.DBus.Peer") == 0) {
        if (strcmp(member, "Ping") == 0)
            reply_empty(broker, connection, header);
        else if (strcmp(member, "GetMachineId") == 0)
            reply_string(broker, connection, header, "s", broker->guid);
        else
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.UnknownMethod", "unknown method");

        return;
    }

    if (!connection->helloed) {
        reply_error(broker, connection, header, "org.freedesktop.DBus.Error.AccessDenied",
                    "Hello must be the first message");

        return;
    }

    if (strcmp(member, "RequestName") == 0) {
        handle_request_name(broker, connection, header, data);
    }
    else if (strcmp(member, "ReleaseName") == 0) {
        handle_release_name(broker, connection, header, data);
    }
    else if (strcmp(member, "AddMatch") == 0) {
        handle_add_match(broker, connection, header, data, 1);
    }
    else if (strcmp(member, "RemoveMatch") == 0) {
        handle_add_match(broker, connection, header, data, 0);
    }
    else if (strcmp(member, "GetNameOwner") == 0) {
        struct dbus_reader reader;
        const char*        name = NULL;

        body_reader(&reader, header, data);

        if (dbus_reader_string(&reader, &name) != 0) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.InvalidArgs", "expected a name");

            return;
        }

        const char* unique =
            dbusd_names_unique(&broker->names, dbusd_names_owner(&broker->names, name));
        if (unique == NULL)
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.NameHasNoOwner",
                        "the name has no owner");
        else
            reply_string(broker, connection, header, "s", unique);
    }
    else if (strcmp(member, "NameHasOwner") == 0) {
        struct dbus_reader reader;
        const char*        name = NULL;

        body_reader(&reader, header, data);

        if (dbus_reader_string(&reader, &name) != 0) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.InvalidArgs", "expected a name");

            return;
        }

        reply_boolean(broker, connection, header,
                      dbusd_names_owner(&broker->names, name) != 0);
    }
    else if (strcmp(member, "ListNames") == 0) {
        handle_list_names(broker, connection, header);
    }
    else if (strcmp(member, "GetId") == 0) {
        reply_string(broker, connection, header, "s", broker->guid);
    }
    else if (strcmp(member, "Introspect") == 0) {
        reply_string(broker, connection, header, "s", bus_introspection);
    }
    else if (strcmp(member, "GetConnectionUnixUser") == 0 ||
             strcmp(member, "GetConnectionUnixProcessID") == 0) {
        struct dbus_reader reader;
        const char*        name = NULL;

        body_reader(&reader, header, data);

        if (dbus_reader_string(&reader, &name) != 0) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.InvalidArgs", "expected a name");

            return;
        }

        struct dbusd_connection* target =
            connection_by_id(broker, dbusd_names_owner(&broker->names, name));
        if (target == NULL) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.NameHasNoOwner",
                        "the name has no owner");

            return;
        }

        reply_u32(broker, connection, header,
                  strcmp(member, "GetConnectionUnixUser") == 0 ? target->auth.peer_uid
                                                               : target->peer_pid);
    }
    else if (strcmp(member, "StartServiceByName") == 0) {
        struct dbus_reader reader;
        const char*        name  = NULL;
        uint32_t           flags = 0;

        body_reader(&reader, header, data);

        if (dbus_reader_string(&reader, &name) != 0 ||
            dbus_reader_u32(&reader, &flags) != 0) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.InvalidArgs",
                        "expected a name and flags");

            return;
        }

        if (dbusd_names_owner(&broker->names, name) != 0) {
            reply_u32(broker, connection, header, 2); // already running

            return;
        }

        const struct dbusd_service* service = service_named(broker, name);
        if (service == NULL) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.ServiceUnknown",
                        "the name has no owner and no configured service");

            return;
        }

        if (spawn_service(broker, service) != 0) {
            reply_error(broker, connection, header,
                        "org.freedesktop.DBus.Error.Spawn.Failed",
                        "cannot start the service");

            return;
        }

        reply_u32(broker, connection, header, 1); // started
    }
    else {
        reply_error(broker, connection, header,
                    "org.freedesktop.DBus.Error.UnknownMethod", "unknown method");
    }
}

static void deliver(struct dbusd_broker* broker, struct dbusd_connection* target,
                    struct dbusd_connection* source, const struct dbus_header* header,
                    const uint8_t* data, int* fds, size_t fd_count);

static void dispatch(struct dbusd_broker* broker, struct dbusd_connection* connection,
                     const struct dbus_header* header, const uint8_t* data, size_t size,
                     int* fds, size_t fd_count) {
    (void) size;

    const char* destination = header->destination;

    if (header->type == DBUS_METHOD_CALL) {
        const int to_bus = destination != NULL
                               ? strcmp(destination, DBUSD_BUS_NAME) == 0
                               : header->interface != NULL &&
                                     strcmp(header->interface, DBUSD_BUS_NAME) == 0;

        if (to_bus || (destination == NULL && header->path != NULL &&
                       strcmp(header->path, DBUSD_BUS_PATH) == 0)) {
            close_fds(fds, fd_count);
            handle_bus_call(broker, connection, header, data);

            return;
        }

        if (!policy_allows(broker, connection, DBUSD_ALLOW_SEND, destination)) {
            close_fds(fds, fd_count);

            if ((header->flags & DBUS_NO_REPLY_EXPECTED) == 0)
                reply_error(broker, connection, header,
                            "org.freedesktop.DBus.Error.AccessDenied",
                            "sending to this destination is not allowed");

            return;
        }

        const int owner = dbusd_names_owner(&broker->names, destination);

        struct dbusd_connection* target = connection_by_id(broker, owner);

        if (target == NULL) {
            const struct dbusd_service* service =
                destination != NULL ? service_named(broker, destination) : NULL;

            if (service != NULL && (header->flags & DBUS_NO_AUTO_START) == 0) {
                const int pending_before = activation_pending(broker, destination);

                if (queue_activation(broker, connection, header, data, destination, fds,
                                     fd_count) == 0) {
                    if (!pending_before)
                        (void) spawn_service(broker, service);

                    return;
                }
            }

            close_fds(fds, fd_count);

            if ((header->flags & DBUS_NO_REPLY_EXPECTED) == 0)
                reply_error(broker, connection, header,
                            "org.freedesktop.DBus.Error.ServiceUnknown",
                            "the destination has no owner");

            return;
        }

        if (!policy_allows(broker, target, DBUSD_ALLOW_RECEIVE, destination)) {
            close_fds(fds, fd_count);

            if ((header->flags & DBUS_NO_REPLY_EXPECTED) == 0)
                reply_error(broker, connection, header,
                            "org.freedesktop.DBus.Error.AccessDenied",
                            "the destination refuses this message");

            return;
        }

        deliver(broker, target, connection, header, data, fds, fd_count);

        return;
    }

    if (header->type == DBUS_METHOD_RETURN || header->type == DBUS_ERROR) {
        if (destination == NULL ||
            !policy_allows(broker, connection, DBUSD_ALLOW_SEND, destination)) {
            close_fds(fds, fd_count);

            return;
        }

        const int owner = dbusd_names_owner(&broker->names, destination);

        struct dbusd_connection* target = connection_by_id(broker, owner);

        if (target != NULL &&
            policy_allows(broker, target, DBUSD_ALLOW_RECEIVE, destination))
            deliver(broker, target, connection, header, data, fds, fd_count);
        else
            close_fds(fds, fd_count);

        return;
    }

    if (header->type == DBUS_SIGNAL) {
        if (!policy_allows(broker, connection, DBUSD_ALLOW_SEND, destination)) {
            close_fds(fds, fd_count);

            return;
        }

        if (destination != NULL) {
            const int owner = dbusd_names_owner(&broker->names, destination);

            struct dbusd_connection* target = connection_by_id(broker, owner);

            if (target != NULL &&
                policy_allows(broker, target, DBUSD_ALLOW_RECEIVE, destination))
                deliver(broker, target, connection, header, data, fds, fd_count);
            else
                close_fds(fds, fd_count);

            return;
        }

        const struct dbusd_signal signal = {
            .sender    = dbusd_names_unique(&broker->names, connection->id),
            .path      = header->path,
            .interface = header->interface,
            .member    = header->member,
        };

        for (int index = 0; index < DBUSD_BROKER_CONNECTIONS; ++index) {
            struct dbusd_connection* target = &broker->connections[index];

            if (!target->used || target == connection || !target->helloed)
                continue;

            if (!policy_allows(broker, target, DBUSD_ALLOW_RECEIVE, NULL))
                continue;

            if (!dbusd_matches_signal(&target->matches, &signal))
                continue;

            int    copies[DBUSD_MAX_FDS];
            size_t copies_count = 0;

            for (size_t fd = 0; fd < fd_count; ++fd) {
                copies[fd] = dup(fds[fd]);

                if (copies[fd] >= 0)
                    ++copies_count;
            }

            deliver(broker, target, connection, header, data, copies, copies_count);
        }

        close_fds(fds, fd_count);
    }
}

static int build_delivery(struct dbusd_broker* broker, struct dbusd_connection* source,
                          const struct dbus_header* header, const uint8_t* data,
                          uint8_t* out, size_t capacity, size_t* written) {
    const struct dbus_fields fields = {
        .path         = header->path,
        .interface    = header->interface,
        .member       = header->member,
        .error_name   = header->error_name,
        .destination  = header->destination,
        .sender       = dbusd_names_unique(&broker->names, source->id),
        .signature    = header->signature,
        .reply_serial = header->reply_serial,
        .unix_fds     = header->unix_fds,
    };

    return dbus_message_build(out, capacity, written, header->type, header->flags,
                              header->serial, &fields, data + header->body_offset,
                              header->body_length);
}

static void deliver(struct dbusd_broker* broker, struct dbusd_connection* target,
                    struct dbusd_connection* source, const struct dbus_header* header,
                    const uint8_t* data, int* fds, size_t fd_count) {
    if (fd_count != 0 && !target->fd_support) {
        close_fds(fds, fd_count);

        return;
    }

    const size_t start   = target->output_used;
    size_t       written = 0;

    if (build_delivery(broker, source, header, data, target->output + start,
                       sizeof target->output - start, &written) != 0) {
        close_fds(fds, fd_count);

        return;
    }

    if (fd_count != 0) {
        if (target->batch_count == DBUSD_MAX_FD_BATCHES) {
            close_fds(fds, fd_count);

            return;
        }

        struct dbusd_fd_batch* batch = &target->batches[target->batch_count++];

        batch->offset = start;
        batch->count  = fd_count;

        for (size_t index = 0; index < fd_count; ++index) {
            batch->fds[index] = fds[index];
        }
    }

    target->output_used += written;
}

/* ---- connection I/O -------------------------------------------------- */

static void process_input(struct dbusd_broker*     broker,
                          struct dbusd_connection* connection) {
    if (!connection->authenticated) {
        size_t consumed = 0;

        if (dbus_auth_feed(&connection->auth, connection->input, connection->input_used,
                           &consumed) != 0) {
            close_connection(broker, connection);

            return;
        }

        size_t length = 0;

        const uint8_t* output = dbus_auth_output(&connection->auth, &length);

        if (output != NULL && length != 0)
            append_raw(connection, output, length);

        dbus_auth_consume_output(&connection->auth, length);

        memmove(connection->input, connection->input + consumed,
                connection->input_used - consumed);

        connection->input_used -= consumed;

        if (connection->auth.state == DBUS_AUTH_DONE) {
            connection->authenticated = 1;
            connection->fd_support    = connection->auth.unix_fd;
        }
        else if (connection->auth.state == DBUS_AUTH_FAILED) {
            close_connection(broker, connection);

            return;
        }
    }

    while (connection->authenticated && connection->input_used >= DBUS_HEADER_SIZE) {
        const size_t size = declared_size(connection->input, connection->input_used);

        if (size == 0 || size > sizeof connection->input ||
            size > broker->config->max_message) {
            close_connection(broker, connection);

            return;
        }

        if (connection->input_used < size)
            break;

        struct dbus_header header;

        if (dbus_header_parse(connection->input, size, &header) != 0) {
            close_connection(broker, connection);

            return;
        }

        int    fds[DBUSD_MAX_FDS];
        size_t fd_count = header.unix_fds;

        if (fd_count != 0) {
            if (!connection->fd_support || fd_count > connection->incoming_fd_count ||
                fd_count > DBUSD_MAX_FDS) {
                close_connection(broker, connection);

                return;
            }

            memcpy(fds, connection->incoming_fds, fd_count * sizeof(int));
            memmove(connection->incoming_fds, connection->incoming_fds + fd_count,
                    (connection->incoming_fd_count - fd_count) * sizeof(int));

            connection->incoming_fd_count -= fd_count;
        }

        dispatch(broker, connection, &header, connection->input, size,
                 fd_count != 0 ? fds : NULL, fd_count);

        memmove(connection->input, connection->input + size,
                connection->input_used - size);

        connection->input_used -= size;
    }
}

static ssize_t receive(struct dbusd_connection* connection, uint8_t* buffer,
                       size_t capacity) {
    struct iovec vector = {.iov_base = buffer, .iov_len = capacity};

    union {
        struct cmsghdr header;
        uint8_t        data[CMSG_SPACE(sizeof(int) * DBUSD_MAX_FDS)];
    } control;

    memset(&control, 0, sizeof control);
    memset(&control, 0, 0);

    struct msghdr message;

    memset(&message, 0, sizeof message);

    message.msg_iov        = &vector;
    message.msg_iovlen     = 1;
    message.msg_control    = control.data;
    message.msg_controllen = sizeof control.data;

    const ssize_t count = recvmsg(connection->fd, &message, 0);

    if (count < 0)
        return count;

    for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&message); cmsg != NULL;
         cmsg                 = CMSG_NXTHDR(&message, cmsg)) {
        if (cmsg->cmsg_level != SOL_SOCKET || cmsg->cmsg_type != SCM_RIGHTS ||
            cmsg->cmsg_len < CMSG_LEN(0))
            continue;

        const size_t received = (cmsg->cmsg_len - CMSG_LEN(0)) / sizeof(int);

        const int* fds = (const int*) CMSG_DATA(cmsg);

        for (size_t index = 0; index < received; ++index) {
            if (!connection->fd_support ||
                connection->incoming_fd_count == DBUSD_MAX_FDS) {
                close(fds[index]);

                continue;
            }

            connection->incoming_fds[connection->incoming_fd_count++] = fds[index];
        }
    }

    return count;
}

static void handle_readable(struct dbusd_broker*     broker,
                            struct dbusd_connection* connection) {
    const ssize_t count = receive(connection, connection->input + connection->input_used,
                                  sizeof connection->input - connection->input_used);
    if (count < 0) {
        if (errno == EINTR || errno == EAGAIN)
            return;

        close_connection(broker, connection);

        return;
    }

    if (count == 0) {
        close_connection(broker, connection);

        return;
    }

    connection->input_used += (size_t) count;

    process_input(broker, connection);
}

static void handle_writable(struct dbusd_broker*     broker,
                            struct dbusd_connection* connection) {
    while (connection->output_sent < connection->output_used) {
        struct dbusd_fd_batch* batch = NULL;

        size_t limit = connection->output_used - connection->output_sent;

        for (size_t index = 0; index < connection->batch_count; ++index) {
            const size_t offset = connection->batches[index].offset;

            if (offset == connection->output_sent)
                batch = &connection->batches[index];
            else if (offset > connection->output_sent &&
                     offset - connection->output_sent < limit)
                limit = offset - connection->output_sent;
        }

        ssize_t count = 0;

        if (batch != NULL) {
            struct iovec vector = {
                .iov_base = connection->output + connection->output_sent,
                .iov_len  = limit,
            };

            union {
                struct cmsghdr header;
                uint8_t        data[CMSG_SPACE(sizeof(int) * DBUSD_MAX_FDS)];
            } control;

            memset(&control, 0, sizeof control);

            struct msghdr message;

            memset(&message, 0, sizeof message);

            message.msg_iov        = &vector;
            message.msg_iovlen     = 1;
            message.msg_control    = control.data;
            message.msg_controllen = CMSG_SPACE(batch->count * sizeof(int));

            struct cmsghdr* cmsg = CMSG_FIRSTHDR(&message);

            cmsg->cmsg_level = SOL_SOCKET;
            cmsg->cmsg_type  = SCM_RIGHTS;
            cmsg->cmsg_len   = CMSG_LEN(batch->count * sizeof(int));

            memcpy(CMSG_DATA(cmsg), batch->fds, batch->count * sizeof(int));

            count = sendmsg(connection->fd, &message, 0);
            if (count > 0) {
                close_fds(batch->fds, batch->count);

                for (size_t index = 0; index < connection->batch_count - 1; ++index) {
                    connection->batches[index] = connection->batches[index + 1];
                }

                --connection->batch_count;
            }
        }
        else {
            count = write(connection->fd, connection->output + connection->output_sent,
                          limit);
        }

        if (count < 0) {
            if (errno == EINTR)
                continue;

            if (errno == EAGAIN)
                return;

            close_connection(broker, connection);

            return;
        }

        if (count == 0)
            break;

        connection->output_sent += (size_t) count;
    }

    if (connection->output_sent == connection->output_used) {
        connection->output_sent = 0;
        connection->output_used = 0;
    }
}

static void accept_connection(struct dbusd_broker* broker) {
    const int fd = accept(broker->listen_fd, NULL, NULL);
    if (fd < 0)
        return;

    struct dbusd_connection* connection = NULL;

    for (int index = 0; index < DBUSD_BROKER_CONNECTIONS; ++index) {
        if (!broker->connections[index].used) {
            connection = &broker->connections[index];

            break;
        }
    }

    if (connection == NULL) {
        close(fd);

        return;
    }

    memset(connection, 0, sizeof *connection);

    connection->used = 1;
    connection->fd   = fd;

    char unused[DBUSD_UNIQUE_MAX] = {0};

    connection->id = dbusd_names_add(&broker->names, unused, sizeof unused);

    struct ucred credentials;
    socklen_t    length = sizeof credentials;

    const int valid =
        getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &length) == 0 &&
        length >= sizeof credentials;

    connection->peer_pid = valid ? (uint32_t) credentials.pid : 0;

    dbus_auth_init(&connection->auth, broker->guid, valid ? credentials.uid : 0, valid);
}

int dbusd_broker_run(struct dbusd_broker* broker) {
    if (broker == NULL || broker->listen_fd < 0)
        return -1;

    broker->running = 1;

    while (broker->running) {
        struct pollfd            fds[1 + DBUSD_BROKER_CONNECTIONS];
        struct dbusd_connection* map[DBUSD_BROKER_CONNECTIONS];

        int count = 0;

        fds[count].fd      = broker->listen_fd;
        fds[count].events  = POLLIN;
        fds[count].revents = 0;

        ++count;

        for (int index = 0; index < DBUSD_BROKER_CONNECTIONS; ++index) {
            struct dbusd_connection* connection = &broker->connections[index];

            if (!connection->used)
                continue;

            fds[count].fd      = connection->fd;
            fds[count].events  = POLLIN;
            fds[count].revents = 0;

            if (connection->output_sent < connection->output_used)
                fds[count].events |= POLLOUT;

            map[count - 1] = connection;

            ++count;
        }

        const int timeout = broker->pending_count != 0 ? 250 : -1;
        const int ready   = poll(fds, (nfds_t) count, timeout);
        if (ready < 0) {
            if (errno == EINTR)
                continue;

            return -1;
        }

        int child_status = 0;

        while (waitpid(-1, &child_status, WNOHANG) > 0) {
        }

        expire_activations(broker);

        if ((fds[0].revents & POLLIN) != 0)
            accept_connection(broker);

        for (int index = 1; index < count; ++index) {
            struct dbusd_connection* connection = map[index - 1];

            if (!connection->used)
                continue;

            const short events = fds[index].revents;

            if ((events & POLLIN) != 0)
                handle_readable(broker, connection);

            if (connection->used && (events & POLLOUT) != 0)
                handle_writable(broker, connection);

            if (connection->used && (events & (POLLERR | POLLHUP | POLLNVAL)) != 0)
                close_connection(broker, connection);
        }
    }

    return 0;
}
