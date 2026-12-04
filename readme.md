# ttrie

String trie with exact lookup and fuzzy search for C and Tcl.

## Rules

- Return all matches within Levenshtein distance 0–2, sorted by distance then byte order.
- Preserve case and punctuation. Distance counts insertions, deletions and substitutions in bytes by default. Transpositions cost two edits.
- Accept nonempty keys and queries up to 255 bytes. The default trie deduplicates keys. A counted trie tracks each insertion.
- Keep application policy and registry access in callers. The C library has no Tcl dependency.

## Tcl

```tcl
package require ttrie 0.2.0
set trie [::ttrie::create names {tcl tclx tk}]
$trie search tcl
# {name tcl distance 0} {name tclx distance 1} {name tk distance 2}
$trie search tcl 0       ;# exact only
$trie insert tjson
$trie contains tjson    ;# 1
$trie destroy
```

`create command_name ?keys?` returns the fully qualified command name and rejects
existing commands. `search query ?max_distance?` defaults to 2 and returns a list
of dictionaries. An empty list means no matches. Commands own their trie and
release it on deletion or interpreter teardown. Tcl keys cannot contain NUL.

On Tcl 9, append `-unit byte` or `-unit codepoint` to select the edit unit.
Each Unicode code point counts as one unit, including a combining mark or an
individual emoji. Matching performs no normalization. Both units search the
same trie, including existing v1 and v2 exports. Code-point search skips keys
whose bytes are invalid UTF-8. Tcl 8.6 can export supplementary characters as
surrogate pairs. To find those keys by code point, reinsert the original text
using Tcl 9.

```tcl
package require ttrie 0.3.0
set trie [::ttrie::create names {café}]
$trie search cafe 1 -unit codepoint   ;# {name café distance 1}
$trie destroy
```

```tcl
package require ttrie 0.2.1
set trie [::ttrie::create_counted titles {Atlas Atlas {Atlas Maps}}]
$trie rename Atlas Orion
$trie count Atlas       ;# 1
$trie remove Atlas
$trie contains Atlas    ;# 0
$trie count {Atlas Maps} ;# 1
$trie destroy
```

`count key` returns the number of occurrences, up to 4294967295. Search returns
each matching key once. `remove key` and `rename from to` act on one occurrence
and report an error if the source is missing. In the default trie, renaming to
an existing key merges the two keys.

## Build

Requires a C11 compiler, CMake 3.18+, and Tcl 8.6 or 9.x development files for the
optional extension. Build against the Tcl major version used at runtime.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix /your/prefix
```

Shared builds define `USE_TCL_STUBS`, link only the Tcl stub archive, and call
`Tcl_InitStubs` for Tcl 8.6 or 9.0 according to the headers' major version. They
do not require or link the full Tcl runtime library. Static wrappers use the
embedding application's Tcl runtime, as in tjson.

Use `-DTCL_INCLUDE_PATH=...`, `-DTCL_STUB_LIBRARY=...` and `-DTCL_TCLSH=...` to
select a Tcl installation, or use `TCL_INCLUDE_DIR`/`TCL_LIBRARY_DIR` as search
hints. `TCL_LIBRARY` is needed only for static embedding tests.
`-DTTRIE_BUILD_TCL=OFF` builds only
the static C library; `-DBUILD_SHARED_LIBS=OFF` also makes the Tcl wrapper static
for embedding. Register `Ttrie_Init` with `Tcl_StaticLibrary` (Tcl 9) or
`Tcl_StaticPackage` (Tcl 8.6), under `Ttrie`, before loading a static package.
Link both `libttrie.a` and `libttrie_core.a` when embedding the wrapper.

## C API

```cmake
find_package(ttrie 0.3 CONFIG REQUIRED)
target_link_libraries(your_target PRIVATE ttrie::core)
```

Include `ttrie.h`. Create/destroy a trie with `ttrie_create`/`ttrie_destroy`, add
keys with `ttrie_insert`, and look up keys with `ttrie_contains`. `ttrie_search`
calls a visitor for each matching name and distance; a nonzero visitor return
stops the search and is propagated. Keys passed to visitors are borrowed only
for that call. Insert/search return `-1` for invalid input; insert also returns
`-1` on allocation failure. Creation returns NULL on allocation failure.

`ttrie_search_units` accepts a caller-supplied decoder for variable-width
units. It rejects malformed queries and skips malformed keys. Pass NULL for the
decoder to use byte distance.

Use `ttrie_create_counted` to count insertions and `ttrie_count` to read a count.
`ttrie_remove` and `ttrie_rename` return 0 on success and -1 on failure. Inserting
or renaming into a counted key at `UINT32_MAX` fails. A rename to the same key
succeeds if the key exists.

Children remain in byte order. Fuzzy lookup carries a dynamic-programming row
along each trie branch and prunes prefixes outside the distance bound. Up to two
pruned traversals produce ordered results without allocating a match array.
Concurrent readers may share an immutable C trie; mutations and destruction
require caller synchronization. Tcl commands belong to their interpreter.

## Security

### Surface
C string inputs and Tcl commands; no filesystem, network or script evaluation.

### Protections
Key length and distance limits bound recursion and per-frame memory. Callers
must not mutate or destroy a trie from its search visitor. Tcl initialization
validates all initial keys before installing the command.

### Pending
Callers set index-size and request-rate limits for their own workloads.

## Index snapshots

`$trie serialize` returns a binary Tcl byte array.
`::ttrie::load command_name bytes` restores a new command directly from the
snapshot, rejecting existing commands and malformed or unknown-format data.
Read and write snapshots with binary channels (`open path wb` / `open path rb`).
The caller owns file IO; loading never evaluates Tcl or rebuilds the index.

**Existing v1 exports load directly without migration.** Default tries still write
v1, including after loading an old export. Counted tries write v2, which requires
ttrie 0.2.1 or later. To recover historical duplicate counts, build a counted
trie once from the original entries.

The header contains the six bytes `54 54 52 49 45 00`, a version byte, a reserved
zero byte and a big-endian 32-bit node count. Records follow in preorder, with
siblings sorted by unsigned byte. Empty tries have zero records.

| Version | Bytes per node | Record |
| --- | --- | --- |
| 1 | 3 | Depth (1–255), key byte, terminal flag (0 or 1) |
| 2 | 6 | Depth (1–255), key byte, big-endian 32-bit occurrence count |

Both formats are deterministic and portable. Tcl snapshots are limited to
`INT_MAX` bytes. In C, use `ttrie_serialize` and `ttrie_load`, and release
serialized buffers with `free()`.
