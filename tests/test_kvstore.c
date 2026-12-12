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

int main(void) {
    test_crud_and_persistence("build/kvstore_test_crud.wal");
    test_compaction_and_rehash("build/kvstore_test_compact.wal");
    test_corrupt_tail_recovery("build/kvstore_test_corrupt.wal");
    printf("All kvstore-c tests passed!\n");
    return 0;
}
