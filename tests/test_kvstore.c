#include "kvstore.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void test_crud_and_persistence(const char *path) {
    remove(path);

    kv_store_t *db = NULL;
    assert(kv_open(path, &db) == KV_OK);
    assert(kv_put(db, "lang", "c11") == KV_OK);
    assert(kv_put(db, "engine", "wal") == KV_OK);
    assert(kv_put(db, "lang", "c17") == KV_OK);

    char *val = NULL;
    assert(kv_get(db, "lang", &val) == KV_OK);
    assert(strcmp(val, "c17") == 0);
    free(val);

    assert(kv_delete(db, "engine") == KV_OK);
    assert(kv_get(db, "engine", &val) == KV_ERR_NOT_FOUND);
    kv_close(db);

    /* Reopen from disk and verify state recovered from WAL */
    assert(kv_open(path, &db) == KV_OK);
    assert(kv_get(db, "lang", &val) == KV_OK);
    assert(strcmp(val, "c17") == 0);
    free(val);
    assert(kv_get(db, "engine", &val) == KV_ERR_NOT_FOUND);

    kv_stats_t st;
    assert(kv_stats(db, &st) == KV_OK);
    assert(st.live_keys == 1);
    assert(st.total_records == 4);
    kv_close(db);
    remove(path);
}

static void test_compaction_and_rehash(const char *path) {
    remove(path);

    kv_store_t *db = NULL;
    assert(kv_open(path, &db) == KV_OK);

    char key[32];
    char val[32];
    for (int i = 0; i < 300; i++) {
        snprintf(key, sizeof(key), "k_%03d", i);
        snprintf(val, sizeof(val), "v_%03d", i);
        assert(kv_put(db, key, val) == KV_OK);
    }
    for (int i = 0; i < 200; i++) {
        snprintf(key, sizeof(key), "k_%03d", i);
        assert(kv_delete(db, key) == KV_OK);
    }

    kv_stats_t before;
    assert(kv_stats(db, &before) == KV_OK);
    assert(before.live_keys == 100);
    assert(before.total_records == 500);

    assert(kv_compact(db) == KV_OK);

    kv_stats_t after;
    assert(kv_stats(db, &after) == KV_OK);
    assert(after.live_keys == 100);
    assert(after.total_records == 100);
    assert(after.wal_bytes < before.wal_bytes);
    kv_close(db);

    assert(kv_open(path, &db) == KV_OK);
    char *got = NULL;
    assert(kv_get(db, "k_250", &got) == KV_OK);
    assert(strcmp(got, "v_250") == 0);
    free(got);
    assert(kv_get(db, "k_010", &got) == KV_ERR_NOT_FOUND);
    kv_close(db);
    remove(path);
}

static void test_corrupt_tail_recovery(const char *path) {
    remove(path);

    kv_store_t *db = NULL;
    assert(kv_open(path, &db) == KV_OK);
    assert(kv_put(db, "stable", "ok") == KV_OK);
    kv_close(db);

    /* Simulate partial/corrupt write appended at tail */
    FILE *fp = fopen(path, "ab");
    assert(fp != NULL);
    const char garbage[] = {0x12, 0x34, 0x56, 0x78, 0x01, 0x00, 0x05};
    fwrite(garbage, 1, sizeof(garbage), fp);
    fclose(fp);

    assert(kv_open(path, &db) == KV_OK);
    char *val = NULL;
    assert(kv_get(db, "stable", &val) == KV_OK);
    assert(strcmp(val, "ok") == 0);
    free(val);

    /* Ensure subsequent writes after tail truncation still append cleanly */
    assert(kv_put(db, "after_crash", "recovered") == KV_OK);
    kv_close(db);

    assert(kv_open(path, &db) == KV_OK);
    assert(kv_get(db, "after_crash", &val) == KV_OK);
    assert(strcmp(val, "recovered") == 0);
    free(val);
    kv_close(db);
    remove(path);
}

static void test_keys_listing_and_prefix_scan(const char *path) {
    remove(path);

    kv_store_t *db = NULL;
    assert(kv_open(path, &db) == KV_OK);

    char **keys = NULL;
    size_t count = 99;
    assert(kv_keys(db, NULL, &keys, &count) == KV_OK);
    assert(count == 0 && keys == NULL);

    assert(kv_put(db, "user:2", "bob") == KV_OK);
    assert(kv_put(db, "cfg:mode", "prod") == KV_OK);
    assert(kv_put(db, "user:1", "alice") == KV_OK);
    assert(kv_put(db, "user:3", "carol") == KV_OK);
    assert(kv_delete(db, "user:2") == KV_OK);

    assert(kv_keys(db, NULL, &keys, &count) == KV_OK);
    assert(count == 3);
    assert(strcmp(keys[0], "cfg:mode") == 0);
    assert(strcmp(keys[1], "user:1") == 0);
    assert(strcmp(keys[2], "user:3") == 0);
    kv_free_keys(keys, count);

    assert(kv_keys(db, "user:", &keys, &count) == KV_OK);
    assert(count == 2);
    assert(strcmp(keys[0], "user:1") == 0);
    assert(strcmp(keys[1], "user:3") == 0);
    kv_free_keys(keys, count);

    assert(kv_keys(db, "missing:", &keys, &count) == KV_OK);
    assert(count == 0 && keys == NULL);
    kv_free_keys(NULL, 0);

    kv_close(db);
    remove(path);
}

static void test_invalid_args_and_crc32_bit_flip(const char *path) {
    remove(path);

    kv_store_t *db = NULL;
    assert(kv_open(NULL, &db) == KV_ERR_INVALID_ARG);
    assert(kv_open(path, &db) == KV_OK);

    assert(kv_put(db, "", "val") == KV_ERR_INVALID_ARG);
    assert(kv_delete(db, "nonexistent") == KV_ERR_NOT_FOUND);
    assert(kv_put(db, "empty_val", "") == KV_OK);
    assert(kv_put(db, "first", "alpha") == KV_OK);
    assert(kv_put(db, "second", "beta") == KV_OK);

    char *val = NULL;
    assert(kv_get(db, "empty_val", &val) == KV_OK);
    assert(strcmp(val, "") == 0);
    free(val);
    kv_close(db);

    /* Flip the last byte of the WAL to corrupt the final record's payload CRC */
    FILE *fp = fopen(path, "r+b");
    assert(fp != NULL);
    assert(fseek(fp, -1, SEEK_END) == 0);
    int ch = fgetc(fp);
    assert(ch != EOF);
    assert(fseek(fp, -1, SEEK_END) == 0);
    fputc(ch ^ 0xFF, fp);
    fclose(fp);

    assert(kv_open(path, &db) == KV_OK);
    assert(kv_get(db, "first", &val) == KV_OK);
    assert(strcmp(val, "alpha") == 0);
    free(val);
    assert(kv_get(db, "second", &val) == KV_ERR_NOT_FOUND);

    kv_close(db);
    remove(path);
}

int main(void) {
    test_crud_and_persistence("build/kvstore_test_crud.wal");
    test_compaction_and_rehash("build/kvstore_test_compact.wal");
    test_corrupt_tail_recovery("build/kvstore_test_corrupt.wal");
    test_keys_listing_and_prefix_scan("build/kvstore_test_keys.wal");
    test_invalid_args_and_crc32_bit_flip("build/kvstore_test_crc.wal");
    printf("All kvstore-c tests passed!\n");
    return 0;
}
