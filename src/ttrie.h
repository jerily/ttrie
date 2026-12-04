#ifndef TTRIE_H
#define TTRIE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TTRIE_MAX_LENGTH 255
#define TTRIE_MAX_DISTANCE 2

typedef struct ttrie ttrie;
/* The key is borrowed only for the callback. Do not mutate the trie here. */
typedef int (*ttrie_visitor)(const char *key, int distance, void *context);

ttrie *ttrie_create(void);
/* Each successful insertion in a counted trie adds one occurrence. */
ttrie *ttrie_create_counted(void);
void ttrie_destroy(ttrie *trie);
/* Versioned, portable node snapshot. Caller frees the serialized buffer with
 * free(). Load restores nodes directly. NULL means invalid input or allocation
 * failure; length is set to zero when serialization fails. */
unsigned char *ttrie_serialize(const ttrie *trie, size_t *length);
ttrie *ttrie_load(const void *bytes, size_t length);
/* Nonempty, NUL-terminated byte strings of at most TTRIE_MAX_LENGTH bytes. */
int ttrie_insert(ttrie *trie, const char *key);
int ttrie_contains(const ttrie *trie, const char *key);
/* Returns zero for missing or invalid keys. Set tries return 0 or 1. */
uint32_t ttrie_count(const ttrie *trie, const char *key);
/* Remove or move one occurrence. Both return 0 on success and -1 on failure.
 * A missing source is an error. In a set, renaming to an existing key merges it. */
int ttrie_remove(ttrie *trie, const char *key);
int ttrie_rename(ttrie *trie, const char *from, const char *to);
/* All matches, ordered by distance then unsigned-byte lexical order.
 * Returns 0 on success, -1 for invalid input, or the visitor's nonzero result.
 * Distances are Levenshtein (insert/delete/substitute), from 0 through 2. */
int ttrie_search(const ttrie *trie, const char *query, int max_distance,
                 ttrie_visitor visitor, void *context);

enum { TTRIE_UNIT_INVALID = -2, TTRIE_UNIT_INCOMPLETE = -1 };
/* Decode a nonempty prefix of one unit. Return its nonnegative value, or one
 * of the statuses above. The prefix is length-delimited. Each unit must have
 * a unique byte spelling so exact lookup can use the original key. */
typedef int32_t (*ttrie_decode_unit)(const char *bytes, size_t length, void *context);
/* Same limits, ordering and visitor contract as ttrie_search. A NULL decoder
 * selects bytes. Malformed queries return -1 and malformed keys are skipped. */
int ttrie_search_units(const ttrie *trie, const char *query, int max_distance,
                       ttrie_decode_unit decode, void *decode_context,
                       ttrie_visitor visitor, void *context);

#ifdef __cplusplus
}
#endif
#endif
