#include "ttrieInt.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct node {
    uint32_t label;
    uint32_t count;  /* Occurrences of the complete key ending here. */
    struct node *child;
    struct node *next;
} node;

struct ttrie {
    node root;
    bool counted;
    const ttrie_codec *codec;
};

static size_t key_length(const char *key) {
    if (!key) { return 0; }
    for (size_t i = 0; i <= TTRIE_MAX_LENGTH; ++i) {
        if (!key[i]) { return i; }
    }
    return 0;
}

ttrie *ttrie_new(int counted, const ttrie_codec *codec) {
    ttrie *trie = calloc(1, sizeof(*trie));
    if (trie) { trie->counted = counted; trie->codec = codec; }
    return trie;
}

ttrie *ttrie_create(void) { return ttrie_new(0, NULL); }
ttrie *ttrie_create_counted(void) { return ttrie_new(1, NULL); }
int ttrie_is_codepoint(const ttrie *trie) { return trie->codec != NULL; }

/* Zero terminates the path in either unit. Decode before changing the trie. */
static size_t key_path(const ttrie *trie, const char *key, uint32_t *path) {
    size_t bytes = key_length(key), count = 0;
    for (size_t i = 0; i < bytes;) {
        if (trie->codec) {
            int n = trie->codec->decode(key + i, bytes - i, &path[count]);
            if (n <= 0) { return 0; }
            i += (size_t)n;
        } else {
            path[count] = (unsigned char)key[i++];
        }
        ++count;
    }
    path[count] = 0;
    return count;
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

/* Return the link containing this label, or the place to insert it. */
static node **child_slot(node **link, uint32_t label) {
    while (*link && (*link)->label < label) { link = &(*link)->next; }
    return link;
}

/* Build off-tree so allocation failure cannot leave a partial insertion. */
static node *new_suffix(const uint32_t *key) {
    node *entry = calloc(1, sizeof(*entry));
    if (!entry) { return NULL; }
    entry->label = *key;
    if (key[1]) {
        entry->child = new_suffix(key + 1);
        if (!entry->child) { free(entry); return NULL; }
    } else {
        entry->count = 1;
    }
    return entry;
}

int ttrie_insert(ttrie *trie, const char *key) {
    uint32_t path[TTRIE_MAX_LENGTH + 1];
    if (!trie || !key_path(trie, key, path)) { return -1; }
    node *parent = &trie->root;
    for (const uint32_t *p = path; *p; ++p) {
        node **slot = child_slot(&parent->child, *p);
        if (!*slot || (*slot)->label != *p) {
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

static uint32_t path_count(const ttrie *trie, const uint32_t *path) {
    const node *parent = &trie->root;
    for (const uint32_t *p = path; *p; ++p) {
        const node *child = parent->child;
        while (child && child->label < *p) { child = child->next; }
        if (!child || child->label != *p) { return 0; }
        parent = child;
    }
    return parent->count;
}

uint32_t ttrie_count(const ttrie *trie, const char *key) {
    uint32_t path[TTRIE_MAX_LENGTH + 1];
    return trie && key_path(trie, key, path) ? path_count(trie, path) : 0;
}

int ttrie_contains(const ttrie *trie, const char *key) {
    return ttrie_count(trie, key) != 0;
}

static int remove_one(node **siblings, const uint32_t *key) {
    node **slot = child_slot(siblings, *key);
    node *entry = *slot;
    if (!entry || entry->label != *key) { return -1; }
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
    uint32_t path[TTRIE_MAX_LENGTH + 1];
    if (!trie || !key_path(trie, key, path)) { return -1; }
    return remove_one(&trie->root.child, path);
}

int ttrie_rename(ttrie *trie, const char *from, const char *to) {
    if (!ttrie_contains(trie, from) || !key_length(to)) { return -1; }
    if (strcmp(from, to) == 0) { return 0; }

    /* Only insertion can fail now. Removal of the known source allocates nothing. */
    if (ttrie_insert(trie, to)) { return -1; }
    return ttrie_remove(trie, from);
}

static const unsigned char snapshot_magic[] = {'T', 'T', 'R', 'I', 'E', 0};
enum {
    SNAPSHOT_SET_VERSION = 1,
    SNAPSHOT_V2 = 2,
    SNAPSHOT_SET_RECORD_BYTES = 3,      /* depth, byte, terminal flag */
    SNAPSHOT_COUNTED_RECORD_BYTES = 6,  /* depth, byte, big-endian count */
    SNAPSHOT_CODEPOINT_SET = 1, SNAPSHOT_CODEPOINT_COUNTED = 2,
    SNAPSHOT_SCALAR_SET_BYTES = 6, SNAPSHOT_SCALAR_COUNTED_BYTES = 9,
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

static size_t record_width(bool counted, bool codepoint) {
    if (codepoint) { return counted ? SNAPSHOT_SCALAR_COUNTED_BYTES : SNAPSHOT_SCALAR_SET_BYTES; }
    return counted ? SNAPSHOT_COUNTED_RECORD_BYTES : SNAPSHOT_SET_RECORD_BYTES;
}

static unsigned char *write_nodes(const node *entry, unsigned depth,
                                  const ttrie *trie, unsigned char *out) {
    for (; entry; entry = entry->next) {
        *out++ = (unsigned char)depth;
        if (trie->codec) { write_u32(out, entry->label); out += 4; }
        else { *out++ = (unsigned char)entry->label; }
        if (trie->counted) {
            write_u32(out, entry->count);
            out += 4;
        } else {
            *out++ = (unsigned char)entry->count;
        }
        out = write_nodes(entry->child, depth + 1, trie, out);
    }
    return out;
}

unsigned char *ttrie_serialize(const ttrie *trie, size_t *length) {
    if (!length) { return NULL; }
    *length = 0;
    if (!trie) { return NULL; }
    size_t width = record_width(trie->counted, trie->codec != NULL);
    size_t size = SNAPSHOT_HEADER_BYTES;
    if (!measure(trie->root.child, width, &size)) { return NULL; }
    size_t nodes = (size - SNAPSHOT_HEADER_BYTES) / width;
    if (nodes > UINT32_MAX) { return NULL; }
    unsigned char *bytes = malloc(size);
    if (!bytes) { return NULL; }
    memcpy(bytes, snapshot_magic, sizeof(snapshot_magic));
    bytes[SNAPSHOT_VERSION_OFFSET] = (trie->counted || trie->codec) ? SNAPSHOT_V2 : SNAPSHOT_SET_VERSION;
    bytes[SNAPSHOT_RESERVED_OFFSET] = !trie->codec ? 0 :
        (trie->counted ? SNAPSHOT_CODEPOINT_COUNTED : SNAPSHOT_CODEPOINT_SET);
    write_u32(bytes + SNAPSHOT_NODE_COUNT_OFFSET, (uint32_t)nodes);
    write_nodes(trie->root.child, 1, trie, bytes + SNAPSHOT_HEADER_BYTES);
    *length = size;
    return bytes;
}

ttrie *ttrie_load_index(const void *data, size_t length, const ttrie_codec *codec) {
    const unsigned char *bytes = data;
    if (!bytes || length < SNAPSHOT_HEADER_BYTES ||
        memcmp(bytes, snapshot_magic, sizeof(snapshot_magic))) { return NULL; }

    /* A zero format byte preserves the original v1 set and v2 counted layouts. */
    unsigned version = bytes[SNAPSHOT_VERSION_OFFSET], format = bytes[SNAPSHOT_RESERVED_OFFSET];
    if (version != SNAPSHOT_SET_VERSION && version != SNAPSHOT_V2) { return NULL; }
    if (format && (version != SNAPSHOT_V2 || !codec || format > SNAPSHOT_CODEPOINT_COUNTED)) { return NULL; }
    bool counted = version == SNAPSHOT_V2 && format != SNAPSHOT_CODEPOINT_SET;
    size_t width = record_width(counted, format != 0);
    size_t payload = length - SNAPSHOT_HEADER_BYTES;
    if (payload % width || payload / width != read_u32(bytes + SNAPSHOT_NODE_COUNT_OFFSET)) {
        return NULL;
    }

    ttrie *trie = ttrie_new(counted, format ? codec : NULL);
    if (!trie) { return NULL; }
    /* In preorder, descending one level starts a child list. Returning to a
     * visited depth appends a sibling after the last node at that depth. */
    node *path[TTRIE_MAX_LENGTH + 1] = {&trie->root};
    size_t path_bytes[TTRIE_MAX_LENGTH + 1] = {0};
    unsigned previous_depth = 0;
    for (size_t offset = SNAPSHOT_HEADER_BYTES; offset < length; offset += width) {
        const unsigned char *record = bytes + offset;
        unsigned depth = record[0];
        uint32_t label = format ? read_u32(record + 1) : record[1];
        const unsigned char *terminal = record + (format ? 5 : 2);
        uint32_t count = counted ? read_u32(terminal) : *terminal;
        if (!depth || depth > previous_depth + 1 || !label || (!counted && count > 1)) { goto fail; }
        if (format) {
            char encoded[4];
            int n = codec->encode(label, encoded);
            if (!n || (path_bytes[depth] = path_bytes[depth - 1] + (size_t)n) > TTRIE_MAX_LENGTH) { goto fail; }
        }
        node *sibling = depth <= previous_depth ? path[depth] : NULL;
        if (sibling && sibling->label >= label) { goto fail; }
        node *entry = calloc(1, sizeof(*entry));
        if (!entry) { goto fail; }
        entry->label = label;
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

ttrie *ttrie_load(const void *data, size_t length) {
    return ttrie_load_index(data, length, NULL);
}

typedef struct {
    const ttrie_codec *codec;
    uint32_t query[TTRIE_MAX_LENGTH + 1];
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

static int visit_matches(const node *current, const uint16_t *previous, size_t offset,
                         size_t unit_start, search_state *state) {
    int32_t unit;
    size_t end = offset;
    if (state->codec) {
        end += (size_t)state->codec->encode(current->label, state->key + offset);
        unit = (int32_t)current->label;
    } else {
        state->key[end++] = (char)current->label;
        unit = read_unit(state, state->key + unit_start, end - unit_start);
    }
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
            state->key[end] = '\0';
            int status = state->visitor(state->key, state->distance, state->context);
            if (status) { return status; }
        }
        previous = row;
        unit_start = end;
    }
    for (const node *child = current->child; child; child = child->next) {
        int status = visit_matches(child, previous, end, unit_start, state);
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
        .codec = trie->codec, .decode = decode, .decode_context = decode_context, .visitor = visitor, .context = context
    };
    if (!decode) {
        state.length = key_path(trie, query, state.query);
        if (!state.length) { return -1; }
    } else {
        if (trie->codec) { return -1; }
        size_t unit_start = 0;
        for (size_t end = 1; end <= length; ++end) {
            int32_t unit = read_unit(&state, query + unit_start, end - unit_start);
            if (unit == TTRIE_UNIT_INVALID) { return -1; }
            if (unit == TTRIE_UNIT_INCOMPLETE) { continue; }
            state.query[state.length++] = (uint32_t)unit;
            unit_start = end;
        }
        if (unit_start != length) { return -1; }
    }

    if (decode ? ttrie_contains(trie, query) : path_count(trie, state.query)) {
        int status = visitor(query, 0, context);
        if (status) { return status; }
    }
    uint16_t initial[TTRIE_MAX_LENGTH + 1];
    for (size_t i = 0; i <= state.length; ++i) { initial[i] = (uint16_t)i; }
    for (state.distance = 1; state.distance <= max_distance; ++state.distance) {
        for (const node *child = trie->root.child; child; child = child->next) {
            int status = visit_matches(child, initial, 0, 0, &state);
            if (status) { return status; }
        }
    }
    return 0;
}

int ttrie_search(const ttrie *trie, const char *query, int max_distance,
                 ttrie_visitor visitor, void *context) {
    return ttrie_search_units(trie, query, max_distance, NULL, NULL, visitor, context);
}
