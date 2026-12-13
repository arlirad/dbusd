/* Descriptor-passing helper for the broker test (host only).
 *
 *   fd_helper service NAME MARKER   claims NAME, waits for one method call
 *                                   carrying a unix fd, records what it reads
 *                                   and replies
 *   fd_helper client ADDRESS        sends one call with a pipe read end
 */

#include <dbus/dbus.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int run_service(const char* name, const char* marker) {
    const char* address = getenv("DBUS_SYSTEM_BUS_ADDRESS");
    if (address == NULL)
        return 2;

    DBusError error;

    dbus_error_init(&error);

    DBusConnection* connection = dbus_connection_open_private(address, &error);
    if (connection == NULL)
        return 3;

    if (!dbus_bus_register(connection, &error) || dbus_error_is_set(&error))
        return 4;

    const int result =
        dbus_bus_request_name(connection, name, DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
    if (result != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
        fprintf(stderr, "fd service: request_name=%d error=%s\n", result,
                error.message != NULL ? error.message : "none");

        return 5;
    }

    for (int round = 0; round < 50; ++round) {
        if (!dbus_connection_read_write(connection, 100))
            break;

        DBusMessage* message = NULL;

        while ((message = dbus_connection_pop_message(connection)) != NULL) {
            int fd = -1;

            if (dbus_message_get_type(message) == DBUS_MESSAGE_TYPE_METHOD_CALL &&
                dbus_message_get_args(message, &error, DBUS_TYPE_UNIX_FD, &fd,
                                      DBUS_TYPE_INVALID)) {
                char    buffer[32] = {0};
                ssize_t count      = read(fd, buffer, sizeof buffer - 1);

                if (count < 0)
                    count = 0;

                // The bus must report the credentials it captured for us.
                int uid_ok = 0;

                const char* sender = dbus_message_get_sender(message);

                if (sender != NULL) {
                    DBusMessage* query = dbus_message_new_method_call(
                        "org.freedesktop.DBus", "/org/freedesktop/DBus",
                        "org.freedesktop.DBus", "GetConnectionUnixUser");

                    if (query != NULL &&
                        dbus_message_append_args(query, DBUS_TYPE_STRING, &sender,
                                                 DBUS_TYPE_INVALID)) {
                        DBusMessage* answer = dbus_connection_send_with_reply_and_block(
                            connection, query, 2000, &error);
                        dbus_uint32_t reported = 0;

                        if (answer != NULL &&
                            dbus_message_get_args(answer, &error, DBUS_TYPE_UINT32,
                                                  &reported, DBUS_TYPE_INVALID) &&
                            reported == (dbus_uint32_t) getuid())
                            uid_ok = 1;

                        if (answer != NULL)
                            dbus_message_unref(answer);
                    }

                    if (query != NULL)
                        dbus_message_unref(query);
                }

                FILE* file = fopen(marker, "w");
                if (file != NULL) {
                    fprintf(file, "%.*s %s\n", (int) count, buffer,
                            uid_ok ? "uid-ok" : "uid-bad");
                    fclose(file);
                }

                close(fd);

                DBusMessage* reply = dbus_message_new_method_return(message);
                if (reply != NULL) {
                    dbus_connection_send(connection, reply, NULL);
                    dbus_connection_flush(connection);
                    dbus_message_unref(reply);
                }

                dbus_message_unref(message);
                dbus_connection_close(connection);

                return 0;
            }

            dbus_message_unref(message);
        }
    }

    dbus_connection_close(connection);

    return 6;
}

static int run_client(const char* address) {
    DBusError error;

    dbus_error_init(&error);

    DBusConnection* connection = dbus_connection_open_private(address, &error);
    if (connection == NULL)
        return 3;

    if (!dbus_bus_register(connection, &error) || dbus_error_is_set(&error))
        return 4;

    int pipe_fds[2];

    if (pipe(pipe_fds) != 0)
        return 5;

    if (write(pipe_fds[1], "hello", 5) != 5)
        return 6;

    close(pipe_fds[1]);

    DBusMessage* call = dbus_message_new_method_call("org.astia.Fd", "/org/astia/Fd",
                                                     "org.astia.Fd", "Take");

    if (call == NULL || !dbus_message_append_args(call, DBUS_TYPE_UNIX_FD, &pipe_fds[0],
                                                  DBUS_TYPE_INVALID))
        return 7;

    close(pipe_fds[0]);

    DBusMessage* reply =
        dbus_connection_send_with_reply_and_block(connection, call, 5000, &error);
    if (reply == NULL) {
        fprintf(stderr, "fd client: %s\n", error.message);
        dbus_message_unref(call);

        return 8;
    }

    dbus_message_unref(reply);
    dbus_message_unref(call);
    dbus_connection_close(connection);

    return 0;
}

int main(int argc, char** argv) {
    if (argc == 4 && strcmp(argv[1], "service") == 0)
        return run_service(argv[2], argv[3]);

    if (argc == 3 && strcmp(argv[1], "client") == 0)
        return run_client(argv[2]);

    return 2;
}
