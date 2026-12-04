#ifndef TTRIE_INT_H
#define TTRIE_INT_H
#include "ttrie.h"

/* Stateless UTF-8 codec supplied by the Tcl 9 binding. */
typedef struct {
    int (*decode)(const char *bytes, size_t remaining, uint32_t *scalar);
    int (*encode)(uint32_t scalar, char *bytes);
} ttrie_codec;

ttrie *ttrie_new(int counted, const ttrie_codec *codec);
ttrie *ttrie_load_index(const void *bytes, size_t length, const ttrie_codec *codec);
int ttrie_is_codepoint(const ttrie *trie);
#endif
