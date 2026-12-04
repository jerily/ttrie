#include "ttrie.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct node {
    unsigned char byte;
    uint32_t count;  /* Occurrences of the complete key ending here. */
    struct node *child;
    struct node *next;
} node;

struct ttrie {
    node root;
    bool counted;
};

static size_t key_length(const char *key) {
    if (!key) { return 0; }
    for (size_t i = 0; i <= TTRIE_MAX_LENGTH; ++i) {
        if (!key[i]) { return i; }
    }
    return 0;
}

ttrie *ttrie_create(void) {
    return calloc(1, sizeof(ttrie));
}

ttrie *ttrie_create_counted(void) {
    ttrie *trie = ttrie_create();
    if (trie) { trie->counted = true; }
    return trie;
}

static void destroy_nodes(node *current) {
    while (current) {
        node *next = current->next;
        destroy_nodes(current->child);
        free(current);
        current = next;
    }
}

void ttrie_destroy(ttrie *trie) {
    if (trie) {
        destroy_nodes(trie->root.child);
        free(trie);
    }
}

/* Return the link containing this byte, or the place to insert it. */
static node **child_slot(node **link, unsigned char byte) {
    while (*link && (*link)->byte < byte) { link = &(*link)->next; }
    return link;
}

/* Build off-tree so allocation failure cannot leave a partial insertion. */
static node *new_suffix(const unsigned char *key) {
    node *entry = calloc(1, sizeof(*entry));
    if (!entry) { return NULL; }
    entry->byte = *key;
    if (key[1]) {
        entry->child = new_suffix(key + 1);
        if (!entry->child) { free(entry); return NULL; }
    } else {
        entry->count = 1;
    }
    return entry;
}

int ttrie_insert(ttrie *trie, const char *key) {
    if (!trie || !key_length(key)) { return -1; }
    node *parent = &trie->root;
    for (const unsigned char *p = (const unsigned char *)key; *p; ++p) {
        node **slot = child_slot(&parent->child, *p);
        if (!*slot || (*slot)->byte != *p) {
            node *branch = new_suffix(p);
            if (!branch) { return -1; }
            branch->next = *slot;
            *slot = branch;
            return 0;
        }
        parent = *slot;
    }
    if (trie->counted) {
        if (parent->count == UINT32_MAX) { return -1; }
        ++parent->count;
    } else {
        parent->count = 1;
    }
    return 0;
}

uint32_t ttrie_count(const ttrie *trie, const char *key) {
    if (!trie || !key_length(key)) { return 0; }
    const node *parent = &trie->root;
    for (const unsigned char *p = (const unsigned char *)key; *p; ++p) {
        const node *child = parent->child;
        while (child && child->byte < *p) { child = child->next; }
        if (!child || child->byte != *p) { return 0; }
        parent = child;
    }
    return parent->count;
}

int ttrie_contains(const ttrie *trie, const char *key) {
    return ttrie_count(trie, key) != 0;
}

static int remove_one(node **siblings, const unsigned char *key) {
    node **slot = child_slot(siblings, *key);
    node *entry = *slot;
    if (!entry || entry->byte != *key) { return -1; }
    if (key[1]) {
        if (remove_one(&entry->child, key + 1)) { return -1; }
    } else {
        if (!entry->count) { return -1; }
        --entry->count;
    }
    if (!entry->count && !entry->child) {
        *slot = entry->next;
        free(entry);
    }
    return 0;
}

int ttrie_remove(ttrie *trie, const char *key) {
    if (!trie || !key_length(key)) { return -1; }
    return remove_one(&trie->root.child, (const unsigned char *)key);
}

int ttrie_rename(ttrie *trie, const char *from, const char *to) {
    if (!ttrie_contains(trie, from) || !key_length(to)) { return -1; }
    if (strcmp(from, to) == 0) { return 0; }

    /* Only insertion can fail now. Removal of the known source allocates nothing. */
    if (ttrie_insert(trie, to)) { return -1; }
    return remove_one(&trie->root.child, (const unsigned char *)from);
}

static const unsigned char snapshot_magic[] = {'T', 'T', 'R', 'I', 'E', 0};
enum {
    SNAPSHOT_SET_VERSION = 1,
    SNAPSHOT_COUNTED_VERSION = 2,
    SNAPSHOT_SET_RECORD_BYTES = 3,      /* depth, byte, terminal flag */
    SNAPSHOT_COUNTED_RECORD_BYTES = 6,  /* depth, byte, big-endian count */
    SNAPSHOT_VERSION_OFFSET = sizeof(snapshot_magic),
    SNAPSHOT_RESERVED_OFFSET,
    SNAPSHOT_NODE_COUNT_OFFSET,
    SNAPSHOT_HEADER_BYTES = SNAPSHOT_NODE_COUNT_OFFSET + 4
};

static uint32_t read_u32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static void write_u32(unsigned char *p, uint32_t value) {
    p[0] = (unsigned char)(value >> 24);
    p[1] = (unsigned char)(value >> 16);
    p[2] = (unsigned char)(value >> 8);
    p[3] = (unsigned char)value;
}

static bool measure(const node *entry, size_t width, size_t *size) {
    for (; entry; entry = entry->next) {
        if (*size > SIZE_MAX - width) { return false; }
        *size += width;
        if (!measure(entry->child, width, size)) { return false; }
    }
    return true;
}

static unsigned char *write_nodes(const node *entry, unsigned depth,
                                  bool counted, unsigned char *out) {
    for (; entry; entry = entry->next) {
        *out++ = (unsigned char)depth;
        *out++ = entry->byte;
        if (counted) {
            write_u32(out, entry->count);
            out += 4;
        } else {
            *out++ = (unsigned char)entry->count;
        }
        out = write_nodes(entry->child, depth + 1, counted, out);
    }
    return out;
}

unsigned char *ttrie_serialize(const ttrie *trie, size_t *length) {
    if (!length) { return NULL; }
    *length = 0;
    if (!trie) { return NULL; }
    size_t width = trie->counted ? SNAPSHOT_COUNTED_RECORD_BYTES : SNAPSHOT_SET_RECORD_BYTES;
    size_t size = SNAPSHOT_HEADER_BYTES;
    if (!measure(trie->root.child, width, &size)) { return NULL; }
    size_t nodes = (size - SNAPSHOT_HEADER_BYTES) / width;
    if (nodes > UINT32_MAX) { return NULL; }
    unsigned char *bytes = malloc(size);
    if (!bytes) { return NULL; }
    memcpy(bytes, snapshot_magic, sizeof(snapshot_magic));
    bytes[SNAPSHOT_VERSION_OFFSET] = trie->counted ? SNAPSHOT_COUNTED_VERSION : SNAPSHOT_SET_VERSION;
    bytes[SNAPSHOT_RESERVED_OFFSET] = 0;
    write_u32(bytes + SNAPSHOT_NODE_COUNT_OFFSET, (uint32_t)nodes);
    write_nodes(trie->root.child, 1, trie->counted, bytes + SNAPSHOT_HEADER_BYTES);
    *length = size;
    return bytes;
}

ttrie *ttrie_load(const void *data, size_t length) {
    const unsigned char *bytes = data;
    if (!bytes || length < SNAPSHOT_HEADER_BYTES ||
        memcmp(bytes, snapshot_magic, sizeof(snapshot_magic)) ||
        bytes[SNAPSHOT_RESERVED_OFFSET] != 0) { return NULL; }

    /* The version determines both the record layout and how future inserts behave. */
    unsigned version = bytes[SNAPSHOT_VERSION_OFFSET];
    if (version != SNAPSHOT_SET_VERSION && version != SNAPSHOT_COUNTED_VERSION) { return NULL; }
    bool counted = version == SNAPSHOT_COUNTED_VERSION;
    size_t width = counted ? SNAPSHOT_COUNTED_RECORD_BYTES : SNAPSHOT_SET_RECORD_BYTES;
    size_t payload = length - SNAPSHOT_HEADER_BYTES;
    if (payload % width || payload / width != read_u32(bytes + SNAPSHOT_NODE_COUNT_OFFSET)) {
        return NULL;
    }

    ttrie *trie = counted ? ttrie_create_counted() : ttrie_create();
    if (!trie) { return NULL; }
    /* In preorder, descending one level starts a child list. Returning to a
     * visited depth appends a sibling after the last node at that depth. */
    node *path[TTRIE_MAX_LENGTH + 1] = {&trie->root};
    unsigned previous_depth = 0;
    for (size_t offset = SNAPSHOT_HEADER_BYTES; offset < length; offset += width) {
        const unsigned char *record = bytes + offset;
        unsigned depth = record[0];
        unsigned char byte = record[1];
        uint32_t count = counted ? read_u32(record + 2) : record[2];
        if (!depth || depth > previous_depth + 1 || !byte || (!counted && count > 1)) { goto fail; }
        node *sibling = depth <= previous_depth ? path[depth] : NULL;
        if (sibling && sibling->byte >= byte) { goto fail; }
        node *entry = calloc(1, sizeof(*entry));
        if (!entry) { goto fail; }
        entry->byte = byte;
        entry->count = count;
        if (sibling) { sibling->next = entry; }
        else { path[depth - 1]->child = entry; }
        path[depth] = entry;
        previous_depth = depth;
    }
    return trie;
fail:
    ttrie_destroy(trie);
    return NULL;
}

typedef struct {
    uint32_t query[TTRIE_MAX_LENGTH];
    ttrie_decode_unit decode;
    void *decode_context;
    size_t length;
    int distance;
    ttrie_visitor visitor;
    void *context;
    char key[TTRIE_MAX_LENGTH + 1];
} search_state;

static uint16_t minimum(uint16_t a, uint16_t b) { return a < b ? a : b; }

/* The byte search completes a unit at every edge. A text decoder may need
 * several successive edges before it can return a code point. */
static int32_t read_unit(const search_state *state, const char *bytes, size_t length) {
    if (!state->decode) { return (unsigned char)bytes[0]; }
    return state->decode(bytes, length, state->decode_context);
}

static int visit_matches(const node *current, const uint16_t *previous, size_t depth,
                         size_t unit_start, search_state *state) {
    state->key[depth - 1] = (char)current->byte;
    int32_t unit = read_unit(state, state->key + unit_start, depth - unit_start);
    if (unit == TTRIE_UNIT_INVALID) { return 0; }

    /* A partial character extends the byte path but still uses the parent's
     * distance row. Only a complete character can match a key or prune a path. */
    uint16_t row[TTRIE_MAX_LENGTH + 1];
    if (unit != TTRIE_UNIT_INCOMPLETE) {
        row[0] = previous[0] + 1;
        uint16_t best = row[0];
        for (size_t i = 1; i <= state->length; ++i) {
            row[i] = minimum(minimum(row[i - 1] + 1, previous[i] + 1),
                             previous[i - 1] + ((uint32_t)unit != state->query[i - 1]));
            best = minimum(best, row[i]);
        }
        if (best > state->distance) { return 0; }
        if (current->count && row[state->length] == state->distance) {
            state->key[depth] = '\0';
            int status = state->visitor(state->key, state->distance, state->context);
            if (status) { return status; }
        }
        previous = row;
        unit_start = depth;
    }
    for (const node *child = current->child; child; child = child->next) {
        int status = visit_matches(child, previous, depth + 1, unit_start, state);
        if (status) { return status; }
    }
    return 0;
}

int ttrie_search_units(const ttrie *trie, const char *query, int max_distance,
                       ttrie_decode_unit decode, void *decode_context,
                       ttrie_visitor visitor, void *context) {
    size_t length = key_length(query);
    if (!trie || !length || !visitor || max_distance < 0 || max_distance > TTRIE_MAX_DISTANCE) {
        return -1;
    }
    search_state state = {
        .decode = decode, .decode_context = decode_context, .visitor = visitor, .context = context
    };
    size_t unit_start = 0;
    for (size_t end = 1; end <= length; ++end) {
        int32_t unit = read_unit(&state, query + unit_start, end - unit_start);
        if (unit == TTRIE_UNIT_INVALID) { return -1; }
        if (unit == TTRIE_UNIT_INCOMPLETE) { continue; }
        state.query[state.length++] = (uint32_t)unit;
        unit_start = end;
    }
    if (unit_start != length) { return -1; }

    if (ttrie_contains(trie, query)) {
        int status = visitor(query, 0, context);
        if (status) { return status; }
    }
    uint16_t initial[TTRIE_MAX_LENGTH + 1];
    for (size_t i = 0; i <= state.length; ++i) { initial[i] = (uint16_t)i; }
    for (state.distance = 1; state.distance <= max_distance; ++state.distance) {
        for (const node *child = trie->root.child; child; child = child->next) {
            int status = visit_matches(child, initial, 1, 0, &state);
            if (status) { return status; }
        }
    }
    return 0;
}

int ttrie_search(const ttrie *trie, const char *query, int max_distance,
                 ttrie_visitor visitor, void *context) {
    return ttrie_search_units(trie, query, max_distance, NULL, NULL, visitor, context);
}
