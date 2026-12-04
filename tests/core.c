#include "ttrie.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

typedef struct { char keys[32][256]; int distances[32]; int count; } results;
static int collect(const char *key, int distance, void *data) {
    results *result = data;
    assert(result->count < 32);
    strcpy(result->keys[result->count], key);
    result->distances[result->count++] = distance;
    return 0;
}
static int stop(const char *key, int distance, void *data) {
    (void)key; (void)distance; (void)data;
    return 42;
}

/* A tilde introduces a two-byte unit; only "~a" is valid in this alphabet. */
static int32_t decode_test_unit(const char *bytes, size_t length, void *context) {
    (void)context;
    if (bytes[0] != '~') { return (unsigned char)bytes[0]; }
    if (length == 1) { return TTRIE_UNIT_INCOMPLETE; }
    return bytes[1] == 'a' ? 256 : TTRIE_UNIT_INVALID;
}

static void test_search_units(void) {
    ttrie *trie = ttrie_create();
    assert(trie && ttrie_insert(trie, "~") == 0 && ttrie_insert(trie, "~b") == 0);
    assert(ttrie_insert(trie, "~a") == 0);
    results found = {0};
    assert(ttrie_search_units(trie, "x", 1, decode_test_unit, NULL, collect, &found) == 0);
    assert(found.count == 1 && !strcmp(found.keys[0], "~a") && found.distances[0] == 1);
    assert(ttrie_search_units(trie, "x", 1, decode_test_unit, NULL, stop, NULL) == 42);
    assert(ttrie_search_units(trie, "~a", 0, decode_test_unit, NULL, stop, NULL) == 42);
    assert(ttrie_search_units(trie, "~", 0, decode_test_unit, NULL, stop, NULL) == -1);
    assert(ttrie_search_units(trie, "~b", 0, decode_test_unit, NULL, stop, NULL) == -1);
    ttrie_destroy(trie);
}

static void test_counted_keys(void) {
    ttrie *trie = ttrie_create_counted();
    assert(trie);
    assert(ttrie_insert(trie, "aa") == 0);
    assert(ttrie_insert(trie, "aa") == 0);
    assert(ttrie_rename(trie, "aa", "a") == 0);
    assert(ttrie_count(trie, "aa") == 1 && ttrie_count(trie, "a") == 1);
    assert(ttrie_rename(trie, "a", "aa") == 0);
    assert(!ttrie_contains(trie, "a") && ttrie_count(trie, "aa") == 2);
    assert(ttrie_remove(trie, "aa") == 0 && ttrie_count(trie, "aa") == 1);
    assert(ttrie_remove(trie, "aa") == 0 && !ttrie_contains(trie, "aa"));
    assert(ttrie_remove(trie, "aa") == -1);
    assert(ttrie_rename(trie, "aa", "aa") == -1);
    ttrie_destroy(trie);
}

static void test_count_limit(void) {
    const unsigned char bytes[] = {'T','T','R','I','E',0,2,0, 0,0,0,2,
                                   1,'a',255,255,255,255, 1,'b',0,0,0,1};
    ttrie *trie = ttrie_load(bytes, sizeof(bytes));
    assert(trie && ttrie_count(trie, "a") == UINT32_MAX);
    assert(ttrie_insert(trie, "a") == -1);
    assert(ttrie_rename(trie, "a", "a") == 0);
    assert(ttrie_rename(trie, "b", "a") == -1);
    assert(ttrie_count(trie, "a") == UINT32_MAX && ttrie_count(trie, "b") == 1);
    assert(ttrie_remove(trie, "a") == 0);
    assert(ttrie_count(trie, "a") == UINT32_MAX - 1);
    ttrie_destroy(trie);
}

int main(void) {
    test_search_units();
    test_counted_keys();
    test_count_limit();
    ttrie *trie = ttrie_create();
    assert(trie);
    const char *keys[] = {"xyzxyz", "tk", "tclx", "tcl", "tcl", "tcl-tk", "abc", "a+c", "a-c", "a_c", "a.c"};
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) { assert(ttrie_insert(trie, keys[i]) == 0); }
    assert(ttrie_contains(trie, "tcl"));
    assert(!ttrie_contains(trie, "tc"));
    assert(!ttrie_contains(trie, "TCL"));
    size_t snapshot_length;
    unsigned char *snapshot = ttrie_serialize(trie, &snapshot_length);
    assert(snapshot && snapshot_length > 8);
    for (size_t i = 0; i < snapshot_length; ++i) {
        assert(!ttrie_load(snapshot, i));
    }
    ttrie *restored = ttrie_load(snapshot, snapshot_length);
    assert(restored);
    size_t restored_length;
    unsigned char *second = ttrie_serialize(restored, &restored_length);
    assert(second && snapshot_length == restored_length && !memcmp(snapshot, second, snapshot_length));
    free(second);
    for (size_t i = 0; i < snapshot_length; ++i) {
        unsigned char original = snapshot[i];
        snapshot[i] ^= 255;
        ttrie *mutated = ttrie_load(snapshot, snapshot_length);
        if (mutated) {
            assert(ttrie_search(mutated, "web", 2, stop, NULL) != -1);
            ttrie_destroy(mutated);
        }
        snapshot[i] = original;
    }
    free(snapshot);
    ttrie_destroy(trie);
    trie = restored;
    results found = {0};
    assert(ttrie_search(trie, "tcl", 2, collect, &found) == 0);
    assert(found.count == 3);
    assert(!strcmp(found.keys[0], "tcl") && found.distances[0] == 0);
    assert(!strcmp(found.keys[1], "tclx") && found.distances[1] == 1);
    assert(!strcmp(found.keys[2], "tk") && found.distances[2] == 2);
    found.count = 0;
    assert(ttrie_search(trie, "abc", 1, collect, &found) == 0);
    assert(found.count == 5);
    assert(!strcmp(found.keys[1], "a+c") && !strcmp(found.keys[2], "a-c"));
    assert(!strcmp(found.keys[3], "a.c") && !strcmp(found.keys[4], "a_c"));
    assert(ttrie_search(trie, "tcl", 2, stop, NULL) == 42);
    assert(ttrie_search(trie, "tclz", 2, stop, NULL) == 42);
    assert(ttrie_search(trie, "", 2, collect, &found) == -1);
    assert(ttrie_search(trie, "tcl", 3, collect, &found) == -1);
    assert(ttrie_search(NULL, "tcl", 2, collect, &found) == -1);
    assert(ttrie_insert(trie, "") == -1);
    assert(ttrie_insert(trie, NULL) == -1);
    char boundary[257];
    memset(boundary, 'a', 256); boundary[256] = 0;
    assert(ttrie_insert(trie, boundary) == -1);
    boundary[255] = 0;
    assert(ttrie_insert(trie, boundary) == 0);
    boundary[254] = 'b';
    found.count = 0;
    assert(ttrie_search(trie, boundary, 2, collect, &found) == 0);
    assert(found.count == 1 && found.distances[0] == 1);
    ttrie_destroy(trie);
    ttrie_destroy(NULL);
    size_t invalid_length = 1;
    assert(!ttrie_serialize(NULL, &invalid_length) && invalid_length == 0);
    assert(!ttrie_load(NULL, 0));
    puts("Core search, ordering, limits and cancellation passed");
    return 0;
}
