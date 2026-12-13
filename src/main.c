#include "broker.h"
#include "config.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const char default_config[] = "/etc/dbusd/bus.yaml";

static void help(const char* program) {
    printf("usage: %s [--config FILE] [--listen PATH]\n\n"
           "  --config FILE  bus configuration (default %s)\n"
           "  --listen PATH  override the configured socket path\n",
           program, default_config);
}

static int usage(const char* program) {
    fprintf(stderr, "try '%s --help'\n", program);

    return 2;
}

int main(int argc, char** argv) {
    const char* config_path = default_config;
    const char* listen      = NULL;

    for (int index = 1; index < argc; ++index) {
        if (strcmp(argv[index], "--help") == 0) {
            help(argv[0]);

            return 0;
        }
        else if (strcmp(argv[index], "--config") == 0 && index + 1 < argc) {
            config_path = argv[++index];
        }
        else if (strcmp(argv[index], "--listen") == 0 && index + 1 < argc) {
            listen = argv[++index];
        }
        else {
            return usage(argv[0]);
        }
    }

    static struct dbusd_config config;

    char error[512] = {0};

    if (access(config_path, F_OK) == 0) {
        if (dbusd_config_load(config_path, &config, error, sizeof error) != 0) {
            fprintf(stderr, "dbusd: %s\\n", error);

            return 1;
        }
    }
    else {
        dbusd_config_defaults(&config);
    }

    if (listen != NULL)
        snprintf(config.listen, sizeof config.listen, "%s", listen);

    static struct dbusd_broker broker;

    dbusd_broker_init(&broker, &config);

    if (dbusd_broker_listen(&broker, config.listen) != 0)
        return 1;

    fprintf(stderr, "dbusd: listening on %s (guid %s)\n", config.listen, broker.guid);

    return dbusd_broker_run(&broker) == 0 ? 0 : 1;
}
