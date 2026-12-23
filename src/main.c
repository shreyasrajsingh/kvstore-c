#include "kvstore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(const char *prog) {
    fprintf(stderr,
            "Usage:\n"
            "  %s <db_file> put <key> <value>\n"
            "  %s <db_file> get <key>\n"
            "  %s <db_file> del <key>\n"
            "  %s <db_file> keys [prefix]\n"
            "  %s <db_file> compact\n"
            "  %s <db_file> stats\n",
            prog, prog, prog, prog, prog, prog);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        print_usage(argv[0]);
        return 2;
    }

    const char *db_path = argv[1];
    const char *cmd = argv[2];

    kv_store_t *store = NULL;
    kv_status_t rc = kv_open(db_path, &store);
    if (rc != KV_OK) {
        fprintf(stderr, "Failed to open store (%d)\n", rc);
        return 1;
    }

    int exit_code = 0;

    if (strcmp(cmd, "put") == 0 && argc == 5) {
        rc = kv_put(store, argv[3], argv[4]);
        if (rc != KV_OK) {
            fprintf(stderr, "put failed (%d)\n", rc);
            exit_code = 1;
        }
    } else if (strcmp(cmd, "get") == 0 && argc == 4) {
        char *val = NULL;
        rc = kv_get(store, argv[3], &val);
        if (rc == KV_OK) {
            printf("%s\n", val);
            free(val);
        } else {
            fprintf(stderr, "not found\n");
            exit_code = 1;
        }
    } else if (strcmp(cmd, "del") == 0 && argc == 4) {
        rc = kv_delete(store, argv[3]);
        if (rc != KV_OK) {
            fprintf(stderr, "delete failed (%d)\n", rc);
            exit_code = 1;
        }
    } else if (strcmp(cmd, "keys") == 0 && (argc == 3 || argc == 4)) {
        const char *prefix = argc == 4 ? argv[3] : NULL;
        char **keys = NULL;
        size_t count = 0;
        rc = kv_keys(store, prefix, &keys, &count);
        if (rc != KV_OK) {
            fprintf(stderr, "keys failed (%d)\n", rc);
            exit_code = 1;
        } else {
            for (size_t i = 0; i < count; i++) {
                printf("%s\n", keys[i]);
            }
            kv_free_keys(keys, count);
        }
    } else if (strcmp(cmd, "compact") == 0 && argc == 3) {
        rc = kv_compact(store);
        if (rc != KV_OK) {
            fprintf(stderr, "compact failed (%d)\n", rc);
            exit_code = 1;
        }
    } else if (strcmp(cmd, "stats") == 0 && argc == 3) {
        kv_stats_t st;
        kv_stats(store, &st);
        printf("live_keys=%zu total_records=%zu wal_bytes=%llu\n",
               st.live_keys, st.total_records, (unsigned long long)st.wal_bytes);
    } else {
        print_usage(argv[0]);
        exit_code = 2;
    }

    kv_close(store);
    return exit_code;
}
