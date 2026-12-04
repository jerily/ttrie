#include <tcl.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include "ttrieInt.h"

#if TCL_MAJOR_VERSION < 9
typedef int Tcl_Size;
#define Tcl_CreateObjCommand2 Tcl_CreateObjCommand
#endif

static int error(Tcl_Interp *interp, const char *message) {
    Tcl_SetObjResult(interp, Tcl_NewStringObj(message, -1));
    return TCL_ERROR;
}

static const char *get_key(Tcl_Interp *interp, Tcl_Obj *object) {
    Tcl_Size length;
    const char *key = Tcl_GetStringFromObj(object, &length);
    if (length < 1 || length > TTRIE_MAX_LENGTH || memchr(key, '\0', (size_t)length)) {
        error(interp, "key must contain 1 to 255 non-NUL UTF-8 bytes");
        return NULL;
    }
    // Tcl 8.6 represents U+0000 using modified UTF-8.
    for (Tcl_Size i = 0; i + 1 < length; ++i) {
        if ((unsigned char)key[i] == 0xc0 && (unsigned char)key[i + 1] == 0x80) {
            error(interp, "key must contain 1 to 255 non-NUL UTF-8 bytes");
            return NULL;
        }
    }
    return key;
}

static void delete_trie(void *data) { ttrie_destroy(data); }

static int append_match(const char *key, int distance, void *context) {
    Tcl_Obj *fields[] = {Tcl_NewStringObj("name", -1), Tcl_NewStringObj(key, -1),
                         Tcl_NewStringObj("distance", -1), Tcl_NewIntObj(distance)};
    return Tcl_ListObjAppendElement(NULL, context, Tcl_NewListObj(4, fields));
}

#if TCL_MAJOR_VERSION >= 9
static int encode_scalar(uint32_t ch, char *out) {
    if (!ch || ch > 0x10ffff || (ch >= 0xd800 && ch <= 0xdfff)) { return 0; }
    return Tcl_UniCharToUtf((int)ch, out);
}

static int decode_scalar(const char *bytes, size_t remaining, uint32_t *out) {
    if (!Tcl_UtfCharComplete(bytes, (Tcl_Size)remaining)) { return 0; }
    Tcl_UniChar ch;
    int n = Tcl_UtfToUniChar(bytes, &ch);
    char canonical[TCL_UTF_MAX];
    /* Tcl also decodes malformed input using fallback characters. Only accept
     * the canonical UTF-8 spelling of a non-NUL scalar. */
    if (encode_scalar((uint32_t)ch, canonical) != n || memcmp(bytes, canonical, (size_t)n)) { return 0; }
    *out = (uint32_t)ch;
    return n;
}

static const ttrie_codec unicode_codec = {decode_scalar, encode_scalar};

static int parse_unit(Tcl_Interp *interp, Tcl_Obj *value, const ttrie_codec **codec) {
    static const char *const units[] = {"byte", "codepoint", NULL};
    int selected;
    if (Tcl_GetIndexFromObj(interp, value, units, "unit", TCL_EXACT, &selected) != TCL_OK) { return TCL_ERROR; }
    *codec = selected ? &unicode_codec : NULL;
    return TCL_OK;
}
#endif

static int trie_command(void *data, Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]) {
    static const char *operations[] = {"insert", "contains", "count", "remove", "rename",
                                       "search", "destroy", "serialize", NULL};
    enum {INSERT, CONTAINS, COUNT, REMOVE, RENAME, SEARCH, DESTROY, SERIALIZE};
    int operation;
    if (objc < 2) {
        Tcl_WrongNumArgs(interp, 1, objv, "insert|contains|count|remove|rename|search|destroy|serialize ?args?");
        return TCL_ERROR;
    }
    if (Tcl_GetIndexFromObj(interp, objv[1], operations, "operation", TCL_EXACT, &operation) != TCL_OK) {
        return TCL_ERROR;
    }
    if (operation == SERIALIZE) {
        if (objc != 2) { Tcl_WrongNumArgs(interp, 2, objv, NULL); return TCL_ERROR; }
        size_t length;
        unsigned char *bytes = ttrie_serialize(data, &length);
        if (!bytes) { return error(interp, "cannot serialize index"); }
        if (length > INT_MAX) { free(bytes); return error(interp, "snapshot exceeds Tcl size limit"); }
        Tcl_SetObjResult(interp, Tcl_NewByteArrayObj(bytes, (Tcl_Size)length));
        free(bytes);
        return TCL_OK;
    }
    if (operation == DESTROY) {
        if (objc != 2) { Tcl_WrongNumArgs(interp, 2, objv, NULL); return TCL_ERROR; }
        return Tcl_DeleteCommand(interp, Tcl_GetString(objv[0]));
    }
    if (operation == RENAME) {
        if (objc != 4) { Tcl_WrongNumArgs(interp, 2, objv, "from to"); return TCL_ERROR; }
        const char *from = get_key(interp, objv[2]);
        if (!from) { return TCL_ERROR; }
        const char *to = get_key(interp, objv[3]);
        if (!to) { return TCL_ERROR; }
        return ttrie_rename(data, from, to) == 0 ? TCL_OK : error(interp, "cannot rename trie key");
    }
    const char *search_args = "query ?max_distance?";
#if TCL_MAJOR_VERSION >= 9
    search_args = "query ?max_distance? ?-unit byte|codepoint?";
    if (operation == SEARCH && (objc == 5 || objc == 6)) {
        const ttrie_codec *requested;
        if (strcmp(Tcl_GetString(objv[objc - 2]), "-unit")) { return error(interp, "expected -unit"); }
        if (parse_unit(interp, objv[objc - 1], &requested) != TCL_OK) { return TCL_ERROR; }
        if ((requested != NULL) != ttrie_is_codepoint(data)) { return error(interp, "search unit must match the trie unit"); }
        objc -= 2;
    }
#endif
    if (objc != 3 && !(operation == SEARCH && objc == 4)) {
        Tcl_WrongNumArgs(interp, 2, objv, operation == SEARCH ? search_args : "key");
        return TCL_ERROR;
    }
    const char *key = get_key(interp, objv[2]);
    if (!key) { return TCL_ERROR; }
    if (operation == INSERT) {
        return ttrie_insert(data, key) == 0 ? TCL_OK : error(interp, "cannot insert trie key");
    }
    if (operation == CONTAINS) {
        Tcl_SetObjResult(interp, Tcl_NewBooleanObj(ttrie_contains(data, key)));
        return TCL_OK;
    }
    if (operation == COUNT) {
        Tcl_SetObjResult(interp, Tcl_NewWideIntObj(ttrie_count(data, key)));
        return TCL_OK;
    }
    if (operation == REMOVE) {
        return ttrie_remove(data, key) == 0 ? TCL_OK : error(interp, "key is absent from trie");
    }
    int distance = TTRIE_MAX_DISTANCE;
    if (objc == 4 && Tcl_GetIntFromObj(interp, objv[3], &distance) != TCL_OK) { return TCL_ERROR; }
    if (distance < 0 || distance > TTRIE_MAX_DISTANCE) {
        return error(interp, "max_distance must be 0, 1 or 2");
    }
    Tcl_Obj *matches = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(matches);
    int status = ttrie_search(data, key, distance, append_match, matches);
    if (!status) { Tcl_SetObjResult(interp, matches); }
    Tcl_DecrRefCount(matches);
    if (ttrie_is_codepoint(data) && status == -1) { return error(interp, "query is not valid UTF-8"); }
    return status ? error(interp, "trie search failed") : TCL_OK;
}

static int create_command(void *data, Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]) {
    (void)data;
    int counted = 0;
    const ttrie_codec *codec = NULL;
    Tcl_Size first = 1;
    while (first < objc) {
        const char *option = Tcl_GetString(objv[first]);
        if (!strcmp(option, "--")) { ++first; break; }
        if (!strcmp(option, "-counted")) { counted = 1; ++first; continue; }
#if TCL_MAJOR_VERSION >= 9
        if (!strcmp(option, "-unit")) {
            if (++first == objc) { return error(interp, "missing value for -unit"); }
            if (parse_unit(interp, objv[first++], &codec) != TCL_OK) { return TCL_ERROR; }
            continue;
        }
#endif
        break;
    }
    if (objc - first != 1 && objc - first != 2) {
#if TCL_MAJOR_VERSION >= 9
        Tcl_WrongNumArgs(interp, 1, objv, "?-counted? ?-unit byte|codepoint? ?--? command_name ?keys?");
#else
        Tcl_WrongNumArgs(interp, 1, objv, "?-counted? ?--? command_name ?keys?");
#endif
        return TCL_ERROR;
    }
    const char *name = get_key(interp, objv[first]);
    if (!name) { return TCL_ERROR; }
    Tcl_CmdInfo info;
    if (Tcl_GetCommandInfo(interp, name, &info)) {
        return error(interp, "command already exists");
    }
    Tcl_Size count = 0;
    Tcl_Obj **keys = NULL;
    if (objc - first == 2 && Tcl_ListObjGetElements(interp, objv[first + 1], &count, &keys) != TCL_OK) { return TCL_ERROR; }
    ttrie *trie = ttrie_new(counted, codec);
    if (!trie) { return error(interp, "cannot allocate trie"); }
    for (Tcl_Size i = 0; i < count; ++i) {
        const char *key = get_key(interp, keys[i]);
        if (!key || ttrie_insert(trie, key) != 0) {
            ttrie_destroy(trie);
            return key ? error(interp, "cannot insert trie key") : TCL_ERROR;
        }
    }
    // Install only after every key has been validated and inserted.
    Tcl_Command command = Tcl_CreateObjCommand2(interp, name, trie_command, trie, delete_trie);
    if (!command) { ttrie_destroy(trie); return TCL_ERROR; }
    Tcl_Obj *full_name = Tcl_NewObj();
    Tcl_GetCommandFullName(interp, command, full_name);
    Tcl_SetObjResult(interp, full_name);
    return TCL_OK;
}

static int load_command(void *data, Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[]) {
    (void)data;
    if (objc != 3) { Tcl_WrongNumArgs(interp, 1, objv, "command_name bytes"); return TCL_ERROR; }
    const char *name = get_key(interp, objv[1]);
    if (!name) { return TCL_ERROR; }
    Tcl_CmdInfo info;
    if (Tcl_GetCommandInfo(interp, name, &info)) { return error(interp, "command already exists"); }
    Tcl_Size length;
    const unsigned char *bytes = Tcl_GetByteArrayFromObj(objv[2], &length);
#if TCL_MAJOR_VERSION >= 9
    ttrie *index = ttrie_load_index(bytes, (size_t)length, &unicode_codec);
#else
    ttrie *index = ttrie_load(bytes, (size_t)length);
#endif
    if (!index) { return error(interp, "invalid index snapshot or allocation failure"); }
    Tcl_Command command = Tcl_CreateObjCommand2(interp, name, trie_command, index, delete_trie);
    if (!command) { ttrie_destroy(index); return TCL_ERROR; }
    Tcl_Obj *full_name = Tcl_NewObj();
    Tcl_GetCommandFullName(interp, command, full_name);
    Tcl_SetObjResult(interp, full_name);
    return TCL_OK;
}

DLLEXPORT int Ttrie_Init(Tcl_Interp *interp) {
#if TCL_MAJOR_VERSION >= 9
    if (!Tcl_InitStubs(interp, "9.0", 0)) { return TCL_ERROR; }
#else
    if (!Tcl_InitStubs(interp, "8.6", 0)) { return TCL_ERROR; }
#endif
    if (!Tcl_FindNamespace(interp, "::ttrie", NULL, 0) &&
        !Tcl_CreateNamespace(interp, "::ttrie", NULL, NULL)) { return TCL_ERROR; }
    Tcl_CreateObjCommand2(interp, "::ttrie::create", create_command, NULL, NULL);
    Tcl_CreateObjCommand2(interp, "::ttrie::load", load_command, NULL, NULL);
    return Tcl_PkgProvide(interp, "ttrie", TTRIE_VERSION);
}
