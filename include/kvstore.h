#ifndef KVSTORE_H
#define KVSTORE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KV_OK = 0,
    KV_ERR_NOT_FOUND = -1,
    KV_ERR_IO = -2,
    KV_ERR_INVALID_ARG = -3,
    KV_ERR_NOMEM = -4,
    KV_ERR_CORRUPT = -5
} kv_status_t;

typedef struct {
    size_t live_keys;
    size_t total_records;
    uint64_t wal_bytes;
} kv_stats_t;

typedef struct kv_store kv_store_t;

kv_status_t kv_open(const char *path, kv_store_t **out_store);
void kv_close(kv_store_t *store);

kv_status_t kv_put(kv_store_t *store, const char *key, const char *value);
kv_status_t kv_get(kv_store_t *store, const char *key, char **out_value);
kv_status_t kv_delete(kv_store_t *store, const char *key);
kv_status_t kv_keys(const kv_store_t *store, const char *prefix,
                    char ***out_keys, size_t *out_count);
void kv_free_keys(char **keys, size_t count);
kv_status_t kv_compact(kv_store_t *store);
kv_status_t kv_stats(const kv_store_t *store, kv_stats_t *out_stats);

uint32_t kv_crc32(const void *data, size_t len);

#ifdef __cplusplus
}
#endif

#endif
