#define _POSIX_C_SOURCE 200809L

#include "kvstore.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define KV_OP_PUT 1u
#define KV_OP_DEL 2u
#define KV_INIT_BUCKETS 256u
#define KV_HEADER_BYTES 13u /* 4 (crc) + 1 (op) + 4 (klen) + 4 (vlen) */
#define KV_MAX_RECORD_FIELD (16u * 1024u * 1024u)

typedef struct kv_entry {
    char *key;
    char *value;
    struct kv_entry *next;
} kv_entry_t;

struct kv_store {
    char *path;
    FILE *fp;
    kv_entry_t **buckets;
    size_t bucket_count;
    size_t live_keys;
    size_t total_records;
    uint64_t wal_bytes;
};

static uint64_t fnv1a_hash(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    while (*s) {
        h ^= (uint8_t)(*s++);
        h *= 1099511628211ULL;
    }
    return h;
}

static char *dup_str(const char *src, size_t len) {
    char *copy = malloc(len + 1);
    if (!copy) return NULL;
    memcpy(copy, src, len);
    copy[len] = '\0';
    return copy;
}

static void write_u32_le(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t read_u32_le(const uint8_t *src) {
    return ((uint32_t)src[0]) |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static void free_buckets(kv_entry_t **buckets, size_t bucket_count) {
    if (!buckets) return;
    for (size_t i = 0; i < bucket_count; i++) {
        kv_entry_t *cur = buckets[i];
        while (cur) {
            kv_entry_t *next = cur->next;
            free(cur->key);
            free(cur->value);
            free(cur);
            cur = next;
        }
    }
    free(buckets);
}

static kv_status_t resize_index_if_needed(kv_store_t *store) {
    if (store->live_keys * 2 <= store->bucket_count) {
        return KV_OK;
    }
    size_t new_count = store->bucket_count * 2;
    kv_entry_t **new_buckets = calloc(new_count, sizeof(kv_entry_t *));
    if (!new_buckets) return KV_ERR_NOMEM;

    for (size_t i = 0; i < store->bucket_count; i++) {
        kv_entry_t *cur = store->buckets[i];
        while (cur) {
            kv_entry_t *next = cur->next;
            size_t idx = (size_t)(fnv1a_hash(cur->key) % new_count);
            cur->next = new_buckets[idx];
            new_buckets[idx] = cur;
            cur = next;
        }
    }
    free(store->buckets);
    store->buckets = new_buckets;
    store->bucket_count = new_count;
    return KV_OK;
}

static kv_status_t index_put(kv_store_t *store, const char *key, size_t klen,
                             const char *val, size_t vlen) {
    kv_status_t rc = resize_index_if_needed(store);
    if (rc != KV_OK) return rc;

    size_t idx = (size_t)(fnv1a_hash(key) % store->bucket_count);
    kv_entry_t *cur = store->buckets[idx];
    while (cur) {
        if (strcmp(cur->key, key) == 0) {
            char *new_val = dup_str(val, vlen);
            if (!new_val) return KV_ERR_NOMEM;
            free(cur->value);
            cur->value = new_val;
            return KV_OK;
        }
        cur = cur->next;
    }

    kv_entry_t *node = malloc(sizeof(kv_entry_t));
    if (!node) return KV_ERR_NOMEM;
    node->key = dup_str(key, klen);
    node->value = dup_str(val, vlen);
    if (!node->key || !node->value) {
        free(node->key);
        free(node->value);
        free(node);
        return KV_ERR_NOMEM;
    }
    node->next = store->buckets[idx];
    store->buckets[idx] = node;
    store->live_keys++;
    return KV_OK;
}

static kv_entry_t *index_find(const kv_store_t *store, const char *key) {
    size_t idx = (size_t)(fnv1a_hash(key) % store->bucket_count);
    kv_entry_t *cur = store->buckets[idx];
    while (cur) {
        if (strcmp(cur->key, key) == 0) {
            return cur;
        }
        cur = cur->next;
    }
    return NULL;
}

static int cmp_str_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

static int index_delete(kv_store_t *store, const char *key) {
    size_t idx = (size_t)(fnv1a_hash(key) % store->bucket_count);
    kv_entry_t *prev = NULL;
    kv_entry_t *cur = store->buckets[idx];
    while (cur) {
        if (strcmp(cur->key, key) == 0) {
            if (prev) {
                prev->next = cur->next;
            } else {
                store->buckets[idx] = cur->next;
            }
            free(cur->key);
            free(cur->value);
            free(cur);
            store->live_keys--;
            return 1;
        }
        prev = cur;
        cur = cur->next;
    }
    return 0;
}

static kv_status_t write_record(FILE *fp, uint8_t op, const char *key,
                                uint32_t klen, const char *val, uint32_t vlen,
                                uint64_t *bytes_written) {
    size_t payload_len = 9u + (size_t)klen + (size_t)vlen;
    uint8_t *buf = malloc(4u + payload_len);
    if (!buf) return KV_ERR_NOMEM;

    buf[4] = op;
    write_u32_le(buf + 5, klen);
    write_u32_le(buf + 9, vlen);
    if (klen > 0) memcpy(buf + 13, key, klen);
    if (vlen > 0) memcpy(buf + 13 + klen, val, vlen);

    uint32_t crc = kv_crc32(buf + 4, payload_len);
    write_u32_le(buf, crc);

    size_t total = 4u + payload_len;
    size_t written = fwrite(buf, 1, total, fp);
    free(buf);
    if (written != total || fflush(fp) != 0) {
        return KV_ERR_IO;
    }
    if (bytes_written) {
        *bytes_written = (uint64_t)total;
    }
    return KV_OK;
}

static kv_status_t replay_wal(kv_store_t *store) {
    if (fseek(store->fp, 0, SEEK_SET) != 0) return KV_ERR_IO;

    uint64_t valid_offset = 0;
    for (;;) {
        uint8_t header[KV_HEADER_BYTES];
        size_t n = fread(header, 1, KV_HEADER_BYTES, store->fp);
        if (n == 0) {
            break;
        }
        if (n < KV_HEADER_BYTES) {
            /* Partial trailing header from an interrupted write: truncate. */
            break;
        }

        uint32_t expected_crc = read_u32_le(header);
        uint8_t op = header[4];
        uint32_t klen = read_u32_le(header + 5);
        uint32_t vlen = read_u32_le(header + 9);

        if ((op != KV_OP_PUT && op != KV_OP_DEL) ||
            klen == 0 || klen > KV_MAX_RECORD_FIELD ||
            vlen > KV_MAX_RECORD_FIELD) {
            break;
        }

        size_t kv_len = (size_t)klen + (size_t)vlen;
        size_t payload_len = 9u + kv_len;
        uint8_t *payload = malloc(payload_len);
        if (!payload) return KV_ERR_NOMEM;

        memcpy(payload, header + 4, 9u);
        size_t got = fread(payload + 9, 1, kv_len, store->fp);
        if (got != kv_len) {
            free(payload);
            break;
        }

        uint32_t actual_crc = kv_crc32(payload, payload_len);
        if (actual_crc != expected_crc) {
            free(payload);
            break;
        }

        char *key = dup_str((const char *)(payload + 9), klen);
        if (!key) {
            free(payload);
            return KV_ERR_NOMEM;
        }

        kv_status_t rc = KV_OK;
        if (op == KV_OP_PUT) {
            rc = index_put(store, key, klen, (const char *)(payload + 9 + klen), vlen);
        } else {
            index_delete(store, key);
        }

        free(key);
        free(payload);
        if (rc != KV_OK) return rc;

        valid_offset += (uint64_t)KV_HEADER_BYTES + (uint64_t)kv_len;
        store->total_records++;
    }

    if (ftruncate(fileno(store->fp), (off_t)valid_offset) != 0) {
        return KV_ERR_IO;
    }
    if (fseek(store->fp, 0, SEEK_END) != 0) {
        return KV_ERR_IO;
    }
    store->wal_bytes = valid_offset;
    return KV_OK;
}

kv_status_t kv_open(const char *path, kv_store_t **out_store) {
    if (!path || !out_store) return KV_ERR_INVALID_ARG;
    *out_store = NULL;

    kv_store_t *store = calloc(1, sizeof(kv_store_t));
    if (!store) return KV_ERR_NOMEM;

    store->path = dup_str(path, strlen(path));
    store->bucket_count = KV_INIT_BUCKETS;
    store->buckets = calloc(store->bucket_count, sizeof(kv_entry_t *));
    if (!store->path || !store->buckets) {
        kv_close(store);
        return KV_ERR_NOMEM;
    }

    store->fp = fopen(path, "a+b");
    if (!store->fp) {
        kv_close(store);
        return KV_ERR_IO;
    }

    kv_status_t rc = replay_wal(store);
    if (rc != KV_OK) {
        kv_close(store);
        return rc;
    }

    *out_store = store;
    return KV_OK;
}

void kv_close(kv_store_t *store) {
    if (!store) return;
    if (store->fp) fclose(store->fp);
    free_buckets(store->buckets, store->bucket_count);
    free(store->path);
    free(store);
}

kv_status_t kv_put(kv_store_t *store, const char *key, const char *value) {
    if (!store || !key || !value) return KV_ERR_INVALID_ARG;
    size_t klen = strlen(key);
    size_t vlen = strlen(value);
    if (klen == 0 || klen > KV_MAX_RECORD_FIELD || vlen > KV_MAX_RECORD_FIELD) {
        return KV_ERR_INVALID_ARG;
    }

    if (fseek(store->fp, 0, SEEK_END) != 0) return KV_ERR_IO;
    uint64_t written = 0;
    kv_status_t rc = write_record(store->fp, KV_OP_PUT, key, (uint32_t)klen,
                                  value, (uint32_t)vlen, &written);
    if (rc != KV_OK) return rc;

    rc = index_put(store, key, klen, value, vlen);
    if (rc != KV_OK) return rc;

    store->total_records++;
    store->wal_bytes += written;
    return KV_OK;
}

kv_status_t kv_get(kv_store_t *store, const char *key, char **out_value) {
    if (!store || !key || !out_value) return KV_ERR_INVALID_ARG;
    *out_value = NULL;

    kv_entry_t *entry = index_find(store, key);
    if (!entry) return KV_ERR_NOT_FOUND;

    char *copy = dup_str(entry->value, strlen(entry->value));
    if (!copy) return KV_ERR_NOMEM;
    *out_value = copy;
    return KV_OK;
}

kv_status_t kv_delete(kv_store_t *store, const char *key) {
    if (!store || !key) return KV_ERR_INVALID_ARG;
    size_t klen = strlen(key);
    if (klen == 0 || klen > KV_MAX_RECORD_FIELD) return KV_ERR_INVALID_ARG;

    if (!index_find(store, key)) {
        return KV_ERR_NOT_FOUND;
    }

    if (fseek(store->fp, 0, SEEK_END) != 0) return KV_ERR_IO;
    uint64_t written = 0;
    kv_status_t rc = write_record(store->fp, KV_OP_DEL, key, (uint32_t)klen,
                                  "", 0, &written);
    if (rc != KV_OK) return rc;

    index_delete(store, key);
    store->total_records++;
    store->wal_bytes += written;
    return KV_OK;
}

kv_status_t kv_keys(const kv_store_t *store, const char *prefix,
                    char ***out_keys, size_t *out_count) {
    if (!store || !out_keys || !out_count) return KV_ERR_INVALID_ARG;
    *out_keys = NULL;
    *out_count = 0;

    if (store->live_keys == 0) {
        return KV_OK;
    }

    size_t prefix_len = prefix ? strlen(prefix) : 0;
    size_t matched = 0;
    for (size_t i = 0; i < store->bucket_count; i++) {
        kv_entry_t *cur = store->buckets[i];
        while (cur) {
            if (prefix_len == 0 || strncmp(cur->key, prefix, prefix_len) == 0) {
                matched++;
            }
            cur = cur->next;
        }
    }

    if (matched == 0) {
        return KV_OK;
    }

    char **keys = calloc(matched, sizeof(char *));
    if (!keys) return KV_ERR_NOMEM;

    size_t pos = 0;
    for (size_t i = 0; i < store->bucket_count; i++) {
        kv_entry_t *cur = store->buckets[i];
        while (cur) {
            if (prefix_len == 0 || strncmp(cur->key, prefix, prefix_len) == 0) {
                keys[pos] = dup_str(cur->key, strlen(cur->key));
                if (!keys[pos]) {
                    kv_free_keys(keys, pos);
                    return KV_ERR_NOMEM;
                }
                pos++;
            }
            cur = cur->next;
        }
    }

    qsort(keys, matched, sizeof(char *), cmp_str_ptr);
    *out_keys = keys;
    *out_count = matched;
    return KV_OK;
}

void kv_free_keys(char **keys, size_t count) {
    if (!keys) return;
    for (size_t i = 0; i < count; i++) {
        free(keys[i]);
    }
    free(keys);
}

kv_status_t kv_compact(kv_store_t *store) {
    if (!store) return KV_ERR_INVALID_ARG;

    size_t path_len = strlen(store->path);
    char *tmp_path = malloc(path_len + 16);
    if (!tmp_path) return KV_ERR_NOMEM;
    snprintf(tmp_path, path_len + 16, "%s.compact", store->path);

    FILE *tmp_fp = fopen(tmp_path, "w+b");
    if (!tmp_fp) {
        free(tmp_path);
        return KV_ERR_IO;
    }

    uint64_t new_bytes = 0;
    size_t new_records = 0;
    kv_status_t rc = KV_OK;

    for (size_t i = 0; i < store->bucket_count && rc == KV_OK; i++) {
        kv_entry_t *cur = store->buckets[i];
        while (cur) {
            uint64_t written = 0;
            rc = write_record(tmp_fp, KV_OP_PUT, cur->key,
                              (uint32_t)strlen(cur->key), cur->value,
                              (uint32_t)strlen(cur->value), &written);
            if (rc != KV_OK) break;
            new_bytes += written;
            new_records++;
            cur = cur->next;
        }
    }

    if (rc == KV_OK && fsync(fileno(tmp_fp)) != 0) {
        rc = KV_ERR_IO;
    }
    fclose(tmp_fp);

    if (rc != KV_OK) {
        remove(tmp_path);
        free(tmp_path);
        return rc;
    }

    fclose(store->fp);
    store->fp = NULL;

    if (rename(tmp_path, store->path) != 0) {
        remove(tmp_path);
        free(tmp_path);
        store->fp = fopen(store->path, "a+b");
        return KV_ERR_IO;
    }
    free(tmp_path);

    store->fp = fopen(store->path, "a+b");
    if (!store->fp) return KV_ERR_IO;

    store->total_records = new_records;
    store->wal_bytes = new_bytes;
    return KV_OK;
}

kv_status_t kv_stats(const kv_store_t *store, kv_stats_t *out_stats) {
    if (!store || !out_stats) return KV_ERR_INVALID_ARG;
    out_stats->live_keys = store->live_keys;
    out_stats->total_records = store->total_records;
    out_stats->wal_bytes = store->wal_bytes;
    return KV_OK;
}
