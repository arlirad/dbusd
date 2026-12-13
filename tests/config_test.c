#include "../src/config.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, \
                    #condition);                                             \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

static void test_defaults(void) {
    struct dbusd_config config;

    dbusd_config_defaults(&config);

    CHECK(strcmp(config.listen, "/run/dbus/system_bus_socket") == 0);
    CHECK(config.max_message == DBUSD_DEFAULT_MAX_MESSAGE);
    CHECK(config.max_connections == DBUSD_DEFAULT_MAX_CONNECTIONS);
    CHECK(config.policy_count == 0);
    CHECK(config.service_count == 0);

    // A parsed document keeps the defaults it does not mention.
    const char* text = "listen: /run/astia/bus\n";

    char error[256] = {0};

    CHECK(dbusd_config_parse(text, strlen(text), &config, error, sizeof error) == 0);
    CHECK(strcmp(config.listen, "/run/astia/bus") == 0);
    CHECK(config.max_message == DBUSD_DEFAULT_MAX_MESSAGE);
}

static void test_full_document(void) {
    const char* text = "listen: /run/dbus/system_bus_socket\n"
                       "limits:\n"
                       "  max_message: 67108864\n"
                       "  max_connections: 32\n"
                       "policy:\n"
                       "  - user: root\n"
                       "    allow: all\n"
                       "  - user: deploy\n"
                       "    allow:\n"
                       "      - send\n"
                       "      - receive\n"
                       "      - own\n"
                       "    names:\n"
                       "      - org.astia.*\n"
                       "services:\n"
                       "  - name: org.astia.networkd\n"
                       "    exec: /sbin/networkd\n";

    struct dbusd_config config;

    char error[256] = {0};

    CHECK(dbusd_config_parse(text, strlen(text), &config, error, sizeof error) == 0);

    CHECK(strcmp(config.listen, "/run/dbus/system_bus_socket") == 0);
    CHECK(config.max_message == 67108864);
    CHECK(config.max_connections == 32);

    CHECK(config.policy_count == 2);
    CHECK(strcmp(config.policies[0].user, "root") == 0);
    CHECK(config.policies[0].allow_all == 1);
    CHECK(strcmp(config.policies[1].user, "deploy") == 0);
    CHECK(config.policies[1].allow_count == 3);
    CHECK(config.policies[1].allow[0] == DBUSD_ALLOW_SEND);
    CHECK(config.policies[1].allow[1] == DBUSD_ALLOW_RECEIVE);
    CHECK(config.policies[1].allow[2] == DBUSD_ALLOW_OWN);
    CHECK(config.policies[1].name_count == 1);
    CHECK(strcmp(config.policies[1].names[0], "org.astia.*") == 0);

    CHECK(config.service_count == 1);
    CHECK(strcmp(config.services[0].name, "org.astia.networkd") == 0);
    CHECK(strcmp(config.services[0].exec, "/sbin/networkd") == 0);
}

static void expect_error(const char* text, const char* needle) {
    struct dbusd_config config;

    char error[256] = {0};

    CHECK(dbusd_config_parse(text, strlen(text), &config, error, sizeof error) == -1);
    CHECK(strstr(error, needle) != NULL);
}

static void test_rejections(void) {
    expect_error("bogus: 1\n", "unknown key");
    expect_error("limits:\n  max_message: nope\n", "must be a number");
    expect_error("limits:\n  max_connections: 99999999999999\n", "out of range");
    expect_error("limits:\n  wat: 1\n", "unknown limits key");
    expect_error("policy:\n  - allow: all\n", "no 'user'");
    expect_error("policy:\n  - user: root\n    allow:\n      - explode\n",
                 "unknown permission");
    expect_error("services:\n  - name: org.astia.x\n", "needs 'name' and 'exec'");
    expect_error("policy:\n  - user: root\n    allow: [send]\n", "flow collections");
}

int main(void) {
    test_defaults();
    test_full_document();
    test_rejections();

    if (failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", failures);

        return 1;
    }

    printf("dbusd config tests ok\n");

    return 0;
}
