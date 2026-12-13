#include "../src/match.h"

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

int main(void) {
    struct dbusd_matches matches;

    dbusd_matches_clear(&matches);

    char error[128] = {0};

    CHECK(dbusd_matches_add(&matches,
                            "type='signal',interface='org.astia.Test',member='Changed'",
                            error, sizeof error) == 0);
    CHECK(dbusd_matches_add(&matches, "sender='org.freedesktop.DBus'", error,
                            sizeof error) == 0);
    CHECK(dbusd_matches_add(&matches, "path='/org/astia/One'", error, sizeof error) == 0);
    CHECK(dbusd_matches_add(&matches, "arg0='never'", error, sizeof error) == 0);

    const struct dbusd_signal changed = {
        .sender    = ":1.3",
        .path      = "/org/astia/Test",
        .interface = "org.astia.Test",
        .member    = "Changed",
    };

    CHECK(dbusd_matches_signal(&matches, &changed) == 1);

    struct dbusd_signal other = changed;

    other.member = "Different";

    CHECK(dbusd_matches_signal(&matches, &other) == 0);

    CHECK(dbusd_matches_remove(
              &matches, "type='signal',interface='org.astia.Test',member='Changed'") ==
          0);
    CHECK(dbusd_matches_signal(&matches, &changed) == 0);

    CHECK(dbusd_matches_add(&matches, "path='/org/astia/Test'", error, sizeof error) ==
          0);
    CHECK(dbusd_matches_signal(&matches, &changed) == 1);

    // A rule with arg0 cannot be evaluated, so it never matches.
    struct dbusd_matches arguments;

    dbusd_matches_clear(&arguments);
    CHECK(dbusd_matches_add(&arguments, "arg0='x'", error, sizeof error) == 0);
    CHECK(dbusd_matches_signal(&arguments, &changed) == 0);

    // Type must agree; non-signal rules never match signals.
    struct dbusd_matches typed;

    dbusd_matches_clear(&typed);
    CHECK(dbusd_matches_add(&typed, "type='method_call'", error, sizeof error) == 0);
    CHECK(dbusd_matches_signal(&typed, &changed) == 0);

    CHECK(dbusd_matches_add(&matches, "", error, sizeof error) == -1);

    if (failures != 0) {
        fprintf(stderr, "%d check(s) failed\n", failures);

        return 1;
    }

    printf("dbusd match tests ok\n");

    return 0;
}
