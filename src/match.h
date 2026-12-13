#pragma once

#include <stddef.h>

#define DBUSD_MATCH_MAX 32
#define DBUSD_MATCH_TEXT_MAX 256

/* One signal as the broker sees it.  The sender is the unique name of the
 * connection that sent it, or org.freedesktop.DBus for bus messages. */
struct dbusd_signal {
    const char* sender;
    const char* path;
    const char* interface;
    const char* member;
    const char* destination;
};

struct dbusd_matches {
    char   rules[DBUSD_MATCH_MAX][DBUSD_MATCH_TEXT_MAX];
    size_t count;
};

/* AddMatch / RemoveMatch.  A rule is validated by matching its keys; rules
 * with keys the broker cannot evaluate (arg0, path_namespace, ...) are
 * accepted but never match, so a signal is under-delivered rather than
 * delivered wrongly.  Returns 0 on success and -1 with a reason. */
int  dbusd_matches_add(struct dbusd_matches* matches, const char* rule, char* error,
                       size_t error_size);
int  dbusd_matches_remove(struct dbusd_matches* matches, const char* rule);
void dbusd_matches_clear(struct dbusd_matches* matches);

/* True when at least one stored rule matches the signal. */
int dbusd_matches_signal(const struct dbusd_matches* matches,
                         const struct dbusd_signal*  signal);
