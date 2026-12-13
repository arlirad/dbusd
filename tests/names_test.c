#include "../src/names.h"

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

static void test_connections(void) {
    struct dbusd_names names;

    dbusd_names_init(&names);

    char first[DBUSD_UNIQUE_MAX];
    char second[DBUSD_UNIQUE_MAX];

    const int a = dbusd_names_add(&names, first, sizeof first);
    const int b = dbusd_names_add(&names, second, sizeof second);

    CHECK(a != 0 && b != 0 && a != b);
    CHECK(strcmp(first, ":1.0") == 0);
    CHECK(strcmp(second, ":1.1") == 0);
    CHECK(dbusd_names_owner(&names, first) == a);
    CHECK(dbusd_names_unique(&names, b) != NULL);

    dbusd_names_remove(&names, a);
    CHECK(dbusd_names_owner(&names, first) == 0);
    CHECK(dbusd_names_unique(&names, a) == NULL);
}

static void test_ownership(void) {
    struct dbusd_names names;

    dbusd_names_init(&names);

    char unused[DBUSD_UNIQUE_MAX];

    const int a = dbusd_names_add(&names, unused, sizeof unused);
    const int b = dbusd_names_add(&names, unused, sizeof unused);

    uint32_t result = 0;

    CHECK(dbusd_names_request(&names, a, "org.astia.Test", DBUSD_NAME_ALLOW_REPLACEMENT,
                              &result) == 0);
    CHECK(result == DBUSD_REQUEST_PRIMARY_OWNER);
    CHECK(dbusd_names_owner(&names, "org.astia.Test") == a);

    CHECK(dbusd_names_request(&names, a, "org.astia.Test", DBUSD_NAME_ALLOW_REPLACEMENT,
                              &result) == 0);
    CHECK(result == DBUSD_REQUEST_ALREADY_OWNER);

    CHECK(dbusd_names_request(&names, b, "org.astia.Test", DBUSD_NAME_DO_NOT_QUEUE,
                              &result) == 0);
    CHECK(result == DBUSD_REQUEST_EXISTS);

    CHECK(dbusd_names_request(&names, b, "org.astia.Test", DBUSD_NAME_REPLACE_EXISTING,
                              &result) == 0);
    CHECK(result == DBUSD_REQUEST_PRIMARY_OWNER);
    CHECK(dbusd_names_owner(&names, "org.astia.Test") == b);

    CHECK(dbusd_names_release(&names, a, "org.astia.Test", &result) == 0);
    CHECK(result == DBUSD_RELEASE_NOT_OWNER);

    CHECK(dbusd_names_release(&names, b, "org.astia.Test", &result) == 0);
    CHECK(result == DBUSD_RELEASE_RELEASED);
    CHECK(dbusd_names_owner(&names, "org.astia.Test") == 0);

    CHECK(dbusd_names_release(&names, b, "org.astia.Test", &result) == 0);
    CHECK(result == DBUSD_RELEASE_NON_EXISTENT);

    // Removing the owner releases every well-known name it held.
    CHECK(dbusd_names_request(&names, b, "org.astia.Other", 0, &result) == 0);
    CHECK(result == DBUSD_REQUEST_PRIMARY_OWNER);

    dbusd_names_remove(&names, b);
    CHECK(dbusd_names_owner(&names, "org.astia.Other") == 0);
}

static void test_list(void) {
    struct dbusd_names names;

    dbusd_names_init(&names);

    char unused[DBUSD_UNIQUE_MAX];

    const int a = dbusd_names_add(&names, unused, sizeof unused);

    uint32_t result = 0;

    CHECK(dbusd_names_request(&names, a, "org.astia.One", 0, &result) == 0);

    char list[8][DBUSD_NAME_MAX];

    CHECK(dbusd_names_list(&names, list, 8) == 2);
    CHECK(strcmp(list[0], ":1.0") == 0);
    CHECK(strcmp(list[1], "org.astia.One") == 0);
}

static void test_validation(void) {
    CHECK(dbusd_name_valid("org.astia.Test"));
    CHECK(dbusd_name_valid("org.astia.Test-1_x"));
    CHECK(!dbusd_name_valid("single"));
    CHECK(!dbusd_name_valid("1org.astia"));
    CHECK(!dbusd_name_valid("org..astia"));
    CHECK(!dbusd_name_valid("org.astia."));
    CHECK(!dbusd_name_valid(":1.0"));
    CHECK(!dbusd_name_valid("org.as!tia"));

    CHECK(dbusd_unique_valid(":1.0"));
    CHECK(dbusd_unique_valid(":1.42"));
    CHECK(!dbusd_unique_valid(":1"));
    CHECK(!dbusd_unique_valid("org.astia"));
    CHECK(!dbusd_unique_valid(":a.b"));
}

int main(void) {
    test_connections();
    test_ownership();
    test_list();
    test_validation();

    if (failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", failures);

        return 1;
    }

    printf("dbusd names tests ok\n");

    return 0;
}
