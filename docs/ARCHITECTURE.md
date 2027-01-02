# datacoe Architecture

## Overview

datacoe saves and loads a struct of your own as a JSON file, with optional encryption.

## Component Architecture

A header-only `save`/`load` API on top of a small compiled work queue and I/O layer, all in `namespace datacoe`:

<div align="center">
<table>
<tr>
<td align="left">

```
┌─────────────────────────────────────┐
│        Your saveable struct         │
│       (defined in your game)        │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│      save / load / delete_save      │
│       save_async / load_async       │
│       (datacoe/save_load.hpp)       │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│       Work queue, one thread        │
│        (src/datacoe/utils/)         │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│    Internal I/O and crypto layer    │
│        (src/datacoe/utils/)         │
└─────────────────────────────────────┘
```

</td>
</tr>
</table>
</div>

## Core Components

### saveable (include/datacoe/saveable.hpp)

`saveable<T>` is the concept a struct has to satisfy to be saved.\
It needs `std::semiregular<T>` (default constructible and copyable) plus [nlohmann]
`to_json` and `from_json` that ADL can find.\
Add `DATACOE_SAVEABLE(Type, members...)` right after the struct, in the same namespace.\
It is [nlohmann]'s `NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT` under a datacoe name.\
That macro and a hand-written `to_json`/`from_json` work too.

Rules for your own data:
- `to_json`, `from_json` and the default constructor run on the save thread with the async calls.\
  They must use only their own value, engine work on loaded data happens after `get()`.
- Members must own their data.\
  No `std::string_view`, pointers or other views, because `load` builds the value from a temporary json.
- A struct derived from a saveable struct needs its own macro call.\
  Otherwise the base's functions are found and the derived members are silently not saved.
- Number conversion is as lenient as [nlohmann]'s.\
  A hand-edited `12.9` loads as `12`, `true` as `1`, and out-of-range numbers are not rejected.\
  For strict loading, write your own `from_json`.
- Check a loaded number or enum before using it as an index, the file can hold any value.
- `std::optional` members don't work with the macro yet, the struct does not compile.
- To store several types, compose them into one struct (each nested struct needs its own macro call and a default
  constructor) or use one file per concern.

### save and load (include/datacoe/save_load.hpp)

- `save` converts its own JSON text back to `T` before writing.\
  NaN and Inf floats dump as `null` and binary values as an object, so such a save would write fine and never load.\
  The check turns that into `serialization_failure` and keeps the last good save.
- The JSON can be nested up to 100 levels of arrays and objects.\
  A struct that holds itself (in a `std::vector`) takes 2 levels each time.\
  Deeper data is `serialization_failure` on `save`, a deeper file is `parse_failure` on `load`.
- `load` has no size limit, check the size of a save from a stranger before you load it.
- datacoe uses the path as given.\
  Check a save name the player typed, `../` in it leaves your save folder.
- Both take an optional key as the last argument, see
  [Encryption](#encryption-includedatacoeutilscryptohpp).
- A missing file on `load` is `file_not_found`, the "new game" signal.
- `save` creates missing parent directories.\
  They stay if the write fails after that.
- Exceptions from [nlohmann] and from reading or writing the file are caught and returned as an `error`.\
  Running out of memory is not always caught, for example while encrypting or decrypting.

### delete_save (include/datacoe/save_load.hpp)

- `delete_save(path)` deletes one save, encrypted or not.
- It waits for the queue first, or a queued save would bring the file back.
- A missing file is `file_not_found`.\
  A path that is not a regular file is `file_write_failure`.

### Async calls (include/datacoe/save_load.hpp)

| Function | Returns |
|---|---|
| `save_async(path, data[, key])` | `std::future<std::expected<void, error>>` |
| `load_async<T>(path[, key])` | `std::future<std::expected<T, error>>` |
| `wait_for_pending()` | Returns when every async call made before it is done |

- `save_async` copies the path, the data and the key at the call.\
  All JSON, encryption and disk work runs on the save thread.
- Both async calls make the path absolute at the call, so changing the working folder later doesn't move the file.
- They give the same error codes as `save` and `load`, through the future.\
  An exception that is not turned into an `error`, such as running out of memory, comes out of `get()`.

### Errors (include/datacoe/utils/error.hpp)

The whole library uses one error type.\
`error_code` is an enum, and `error` holds `{ code, message }`:

| Code | Raised by |
|---|---|
| `file_not_found` | `load` and `delete_save`, no file at the path |
| `file_read_failure`, `file_write_failure` | the I/O layer, including blocked browser storage on the web |
| `parse_failure` | `load`, the text is not valid JSON or is nested deeper than 100 levels |
| `deserialization_failure` | `load`, the JSON does not convert to `T` |
| `serialization_failure` | `save`, `T` does not convert to JSON and back, or is nested deeper than 100 levels |
| `encryption_mismatch` | `load`, a key for a file that is not encrypted, or no key for an encrypted one |
| `encryption_failure` | `save` with a key, the OS gave no random bytes or `DATACOE_ENCRYPTION` is OFF |
| `decryption_failure` | `load` with a key, see [Encryption](#encryption-includedatacoeutilscryptohpp) |
| `invalid_argument` | an empty path, no file name, a path outside the executable folder, an all-zero key, a bad game name, on the web `save` or `delete_save` outside `/datacoe/` |
| `path_resolution_failure`, `unsupported_platform` | the save location helpers |

`file_not_found` logs at debug level because a first launch has no save.\
Every other error logs at error level.

### Logging (include/datacoe/utils/log.hpp)

With `DATACOE_LOGGING=ON`, datacoe logs through its own [logcoe] logger, tagged `datacoe`, to the console.\
`save_load.hpp` includes this header.

- `set_log_level` takes `debug`, `info`, `warning`, `error` or `none`, the default is `warning`.
- With logging OFF, `set_log_level` does nothing.
- datacoe links [logcoe] privately, so a game that uses [logcoe] links it itself.
- With `DATACOE_LOGGING=ON`, a [logcoe] you fetch before datacoe must be `v0.2.0`.

### File I/O (include/datacoe/utils/io.hpp)

This layer lives in `datacoe::internal` and is not public API.

`save` writes a temp file next to the target, flushes it to disk and renames it over the target.\
Only the rename replaces the old save, so a crash, a power cut or a write error never destroys it.\
A power cut leaves the old save or the new one, never a partial file.\
On the web it can lose more than one save, see [Web storage](#web-storage-srcdatacoeutilsweb_storagejs).\
A failed save removes its temp file.

The file is flushed with `fsync` on Linux, `F_FULLFSYNC` on macOS and `FlushFileBuffers` on Windows.\
If `F_FULLFSYNC` fails, macOS uses `fsync` and logs a warning.\
After the rename, Linux and macOS flush the folder too.\
If that fails, `save` still succeeds and only logs a warning.\
Windows renames with `MOVEFILE_WRITE_THROUGH`.\
Folders made by a save are not flushed, so a power cut can lose the first save in a new folder.

A symlink pointing at the save file itself is not supported, it becomes a regular file with default permissions.\
A symlinked directory works.

### Web storage (src/datacoe/utils/web_storage.js)

On the web, files live in memory and datacoe copies its saves to IndexedDB.\
The link adds this file with `--js-library`.

- `save` and `delete_save` return `invalid_argument` for a path outside `/datacoe/`, `load` works on any path.
- Stored saves are written back to memory before `main` runs.
- Only a stored key that is a normalized path under `/datacoe/` is restored.\
  Any other key is logged to the browser console and stays stored.
- The whole site shares the storage, so any code on it can read and change the saves.
- `save` and `delete_save` start the browser write and return, without waiting for it to finish.
- Each change is its own IndexedDB transaction, with `relaxed` durability and a `commit()` right after the change.\
  It usually finishes within a few ms, and leaving the page before that can lose it.
- `relaxed` doesn't wait for the disk, so a power cut or a system crash can lose the newest saves.\
  A stored save is never partial.
- A save writes the temp file and renames it as on other platforms, with no disk flush.
- Only `save` and `delete_save` change what is stored.\
  A change made with other file calls is gone after a reload.
- Each tab has its own copy in memory, the last write to IndexedDB wins.
- If storage is blocked, or the browser doesn't answer within 10 seconds, nothing is stored on that page.\
  A storage call that throws later does the same.
- A stored save that can't be written to memory is blocked on its own and stays stored.
- The database name (`datacoe`), the store name (`saves`) and the keys (absolute paths) must not change, or players lose
  their saves.

The link fails with a datacoe message when C++ exceptions are off or with `-sWASMFS`.\
The exceptions check reads the link settings, so it misses a build where only the compile flags lack the flag.

### Encryption (include/datacoe/utils/crypto.hpp)

`save` with a key writes an encrypted file, and `load` needs the same key to read it.\
The cipher is XChaCha20-Poly1305 from [Monocypher].\
Without the key, the content of the save can't be read, and a changed file fails to load.

What it does not stop:
- A player can take the key out of the game, then read and write saves with it.
- A player can edit the game's memory while it runs.
- An older save can be put back, it is still valid.
- A save can be copied over another one made with the same key, such as another slot, save type or player.\
  A key per save type stops swaps between types.\
  For slots and players, store an id in the struct and check it after `load`.
- The file size shows the size of the JSON.

The key:
- `tools/keygen.py` prints a random 32-byte key as C++ code.\
  Run it once and keep the key, a new key makes existing saves unreadable.
- Don't commit the key to a public repo.
- An all-zero key returns `invalid_argument`.\
  A partly filled key such as `{1, 2}` is not detected, and it is easy to guess.

When `load` with a key fails:
- `decryption_failure` means a wrong key, a changed or damaged file, an unknown format version, or that
  `DATACOE_ENCRYPTION` is OFF.\
  `load` can't tell a wrong key from a changed file.
- `encryption_mismatch` means the file does not start like an encrypted save.\
  It is a plain save, or its first bytes are damaged.
- Don't overwrite the file before you know the cause, the save may be fine and the key wrong.

If you turn encryption on in a released game, its plain saves fail with `encryption_mismatch`.\
To keep them, load without a key and save again with it.\
While the game does that, a plain file put in place of an encrypted save loads too.

The file format, version 1:

| Offset | Size | Field |
|---|---|---|
| 0 | 7 | `DATACOE` |
| 7 | 1 | version, `0x01` |
| 8 | 24 | nonce, random for each save |
| 32 | 16 | authentication tag |
| 48 | rest | ciphertext, same size as the JSON |

The tag covers the whole file, including the first 8 bytes.\
Encrypted saves from `v0.1.0` can't be read.

### Save location helpers (include/datacoe/utils/paths.hpp)

All three return `std::expected<std::filesystem::path, error>` and create nothing on disk.

| Function | Returns |
|---|---|
| `user_data_directory(game_name)` | The per-user data folder plus `game_name` |
| `executable_directory()` | The folder of the running executable |
| `resolve_path(relative)` | A path inside the executable folder |

| Platform | User data folder |
|---|---|
| Windows | `%APPDATA%\<game>` |
| macOS | `~/Library/Application Support/<game>` |
| Linux | `$XDG_DATA_HOME/<game>`, or `~/.local/share/<game>` |
| Web | `/datacoe/<game>` |

- Lookup order: the environment variable (empty or relative counts as unset), then the OS lookup, then
  `path_resolution_failure`.\
  It never falls back to the executable folder.
- The game name is the folder name.\
  Allowed: ASCII letters, digits, space, `.` `_` `-` and `'`, up to 64 characters.\
  No leading or trailing `.` or space.\
  Windows reserved names (CON, NUL, COM1 and similar) are rejected on every platform.\
  A bad name returns `invalid_argument`.
- `resolve_path` rejects an empty, absolute or `..` escaping path with `invalid_argument`.
- On the web, `executable_directory` and `resolve_path` return `unsupported_platform`.
- Other platforms return `unsupported_platform`.

Portable mode is saving under `executable_directory()`, datacoe has no switch for it.

## Data Flow

`save`, `load` and `delete_save` wait for the queue, then do the work on the caller.\
`save_async` and `load_async` queue the same work for the save thread.

```
save(path, data[, key])                        load<T>(path[, key])
  data ──► json ──► text                         file ──► contents
           │                                       │
           └─ parse back, convert to T             ├─ key and file don't match (fail: encryption_mismatch)
              (fail: serialization_failure)        ├─ key? ──► decrypt (fail: decryption_failure)
  key? ──► encrypt (fail: encryption_failure)      │
  │                                                json::parse (fail: parse_failure)
  │                                                │
  write <path>.<token>.datacoe.tmp                 json ──► T (fail: deserialization_failure)
  flush it to disk                                 │
  rename over <path>                               T
  flush the folder (not on Windows)
  │
  ok
```

## Thread Safety

Concurrent `save` and `load` on one path are safe, with or without the async calls.\
Every `load` returns one complete save, and the last save wins.

### The save thread

- One thread, started by the first async call.\
  There is no setup or shutdown call.
- The thread and queue belong to the module that links datacoe.\
  An executable and a shared library that both link it have two queues, with no order between them.
- One queue: async saves and loads run one at a time, in the order of the calls, for all files.
- `save` and `load` first wait for the whole queue, queued loads included.\
  So a `load` after `save_async` sees the new data.
- The queue has no limit, saving faster than the disk writes keeps a copy of the data for each waiting save.
- On the web, or if the thread can't start, the work runs on the caller and the future is ready when the call returns.
- Don't call `save`, `load`, `save_async`, `load_async`, `delete_save` or `wait_for_pending` from inside `to_json`,
  `from_json`, the default constructor or a [logcoe] sink during queued work, it can deadlock.
- The save thread has the platform's default stack size, 512 KB on macOS.\
  A struct with a large inline array can overflow it, keep large data in a `std::vector`.
- Set the locale before any `load_async`.\
  A `setlocale` to a comma decimal point during a load can change the loaded floats without an error.
- After an async call, a child made by `fork` without `exec` can hang in `save`, `load`, `delete_save` and `exit`.

### Program exit

Call `wait_for_pending()` before `main` returns if you used `save_async` or `load_async`.

- Queued work also finishes by itself on a normal exit.\
  This is a safety net for plain structs only.\
  With a static table in `to_json` or `from_json` (`NLOHMANN_JSON_SERIALIZE_ENUM` has one), skipping the wait can
  crash at exit.
- Stop any thread that saves before the program exits, or it can keep the program open.
- A crash or a kill loses the queued saves, the last finished save stays whole.
- Unloading a Windows DLL that used `save_async` or `load_async` is not supported, the save thread stays alive.

### Files on disk

- Each save writes its own temp file, `<path>.<token>.datacoe.tmp`.
- Nothing cleans up a temp file left by a crash, it is safe to delete.\
  The temp name adds about 20 characters to the path length, which matters for `MAX_PATH` on Windows.

On Windows:
- A save can rename over a file that is being loaded.
- The rename, the flush's reopen of the temp file, `load` and `delete_save` retry on access denied and sharing
  violation, each up to about 1 second.
- A read-only target returns the same error code, so a save to it also stalls for about 1 second.

## Dependencies

[Monocypher] is vendored in `external/monocypher/`.\
The others are fetched with `FetchContent` at configure time, from files in `cmake/`:

| Dependency | For | Where | Version | When |
|---|---|---|---|---|
| [nlohmann/json] | JSON | `cmake/json.cmake` | `v3.12.0` | always |
| [Monocypher] | encryption | `external/monocypher/` | `4.0.3` | `DATACOE_ENCRYPTION=ON` |
| [logcoe] | logging | `cmake/logcoe.cmake` | `v0.2.0` | `DATACOE_LOGGING=ON` |
| [testcoe] (and [Google Test]) | tests | `cmake/testcoe.cmake` | `v0.4.0` | `DATACOE_BUILD_TESTS=ON` |

A dependency is not fetched again if its target already exists (`nlohmann_json::nlohmann_json`, `logcoe`,
`testcoe`).\
To use your own copy of one of these, fetch it before datacoe.

`datacoe_config.hpp`, generated into the build directory, carries the `DATACOE_ENCRYPTION` and
`DATACOE_LOGGING` macros (`0` or `1`).

[nlohmann]: https://github.com/nlohmann/json
[Monocypher]: https://github.com/LoupVaillant/Monocypher
[nlohmann/json]: https://github.com/nlohmann/json
[logcoe]: https://github.com/nircoe/logcoe
[testcoe]: https://github.com/nircoe/testcoe
[Google Test]: https://github.com/google/googletest
