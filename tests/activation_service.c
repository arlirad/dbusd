/* Small D-Bus service used by the broker test: it claims a name, waits for
 * one method call and records that the call arrived.  Host-only. */

#include <dbus/dbus.h>

#include <stdio.h>
#include <stdlib.h>

int main(int argc, char** argv) {
    if (argc != 3)
        return 2;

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
        dbus_bus_request_name(connection, argv[1], DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
    if (result != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER)
        return 5;

    for (int round = 0; round < 30; ++round) {
        if (!dbus_connection_read_write(connection, 100))
            break;

        DBusMessage* message = NULL;

        while ((message = dbus_connection_pop_message(connection)) != NULL) {
            if (dbus_message_get_type(message) == DBUS_MESSAGE_TYPE_METHOD_CALL) {
                FILE* marker = fopen(argv[2], "w");
                if (marker != NULL) {
                    fputs("delivered\n", marker);
                    fclose(marker);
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
