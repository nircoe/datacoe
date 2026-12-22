# datacoe Architecture

## Overview

datacoe saves and loads a struct of your own as a JSON file, with optional encryption.

## Component Architecture

A header-only `save`/`load` API on top of a small compiled I/O layer, all in `namespace datacoe`:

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
│             save / load             │
│       (datacoe/save_load.hpp)       │
└──────────────────┬──────────────────┘
                   │
┌──────────────────▼──────────────────┐
│     Internal I/O and AES layer      │
│     (src/datacoe/utils/io.cpp)      │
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
Add `NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(...)` right after the struct, in the same namespace.

Rules for your own data:
- Members must own their data.\
  No `std::string_view`, pointers or other views, because `load` builds the value from a temporary json.
- A struct derived from a saveable struct needs its own macro call.\
  Otherwise the base's functions are found and the derived members are silently not saved.
- Number conversion is as lenient as [nlohmann]'s.\
  A hand-edited `12.9` loads as `12`, `true` as `1`, and out-of-range numbers are undefined behavior.\
  For strict loading, write your own `from_json`.
- To store several types, compose them into one struct (each nested struct needs its own macro call and a default
  constructor) or use one file per concern.

### save and load (include/datacoe/save_load.hpp)

These two templates are the public API.

- `save` converts its own JSON text back to `T` before writing.\
  NaN and Inf floats dump as `null` and binary values as an object, so such a save would write fine and never load.\
  The check turns that into `serialization_failure` and keeps the last good save.
- `load` detects an encrypted file by its `DATACOE_ENCRYPTED` prefix, there is no flag to pass.
- A missing file on `load` is `file_not_found`, the "new game" signal.
- `save` creates missing parent directories.\
  They stay if the write fails after that.
- Exceptions from [nlohmann] and the standard library are
  caught and returned as an `error`.

### Errors (include/datacoe/utils/error.hpp)

The whole library uses one error type.\
`error_code` is an enum, and `error` holds `{ code, message }`:

| Code | Raised by |
|---|---|
| `file_not_found` | `load`, no file at the path |
| `file_read_failure`, `file_write_failure` | the I/O layer |
| `parse_failure` | `load`, the text is not valid JSON |
| `deserialization_failure` | `load`, the JSON does not convert to `T` |
| `serialization_failure` | `save`, `T` does not convert to JSON and back |
| `encryption_failure`, `decryption_failure` | AES, or the OFF stubs |
| `invalid_argument` | an empty path, a bad game name, a path outside the executable folder |
| `path_resolution_failure`, `unsupported_platform` | the save location helpers |

`file_not_found` logs at debug level because a first launch has no save.\
Every other error logs at error level.

### I/O and AES layer (include/datacoe/utils/io.hpp)

This layer reads the file, writes it crash-safe and runs AES.\
It lives in `datacoe::internal` and is not public API.

`save` writes a temp file next to the target and renames it over the target.\
Only the rename replaces the old save, so a crash or a write error never destroys it.\
A failed save removes its temp file.\
The standard library has no fsync, so a power cut can still leave a partial file after the rename.

A symlink pointing at the save file itself is not supported, it becomes a regular file with default permissions.\
A symlinked directory works.

Encryption is AES-128 in CBC mode through [CryptoPP].\
The file is `DATACOE_ENCRYPTED` followed by the Base64 of the random IV and the ciphertext.\
The key is hardcoded in `io.cpp`, so this keeps casual editing out, it is not secure.\
With `DATACOE_ENABLE_ENCRYPTION` OFF, [CryptoPP] is not built, and
`encrypt` and `decrypt` return `encryption_failure` and `decryption_failure`.

### Save location helpers (include/datacoe/utils/paths.hpp)

These find the folder to save in.\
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

- Lookup order: the environment variable (empty or relative counts as unset), then the OS lookup, then
  `path_resolution_failure`.\
  It never falls back to the executable folder.
- The game name is the folder name.\
  Allowed: ASCII letters, digits, space, `.` `_` `-` and `'`, up to 64 characters.\
  No leading or trailing `.` or space.\
  Windows reserved names (CON, NUL, COM1 and similar) are rejected on every platform.\
  A bad name returns `invalid_argument`.
- `resolve_path` rejects an empty, absolute or `..` escaping path with `invalid_argument`.
- Other platforms return `unsupported_platform`.

Portable mode is saving under `executable_directory()`, datacoe has no switch for it.

## Data Flow

```
save(path, data, encrypt)                      load<T>(path)
  data ──► json ──► text                         file ──► text
           │                                       │
           └─ parse back, convert to T             └─ DATACOE_ENCRYPTED prefix? ──► decrypt
              (fail: serialization_failure)        │
  encrypt? ──► AES + Base64 + prefix               json::parse (fail: parse_failure)
  │                                                │
  write <path>.<token>.datacoe.tmp                 json ──► T (fail: deserialization_failure)
  rename over <path>                               │
  │                                                T
  ok
```

## Thread Safety

Concurrent `save` and `load` on one path are safe.\
Every `load` returns one complete save, and the last save wins.

- Each save writes its own temp file, `<path>.<token>.datacoe.tmp`.
- Nothing cleans up a temp file left by a crash, it is safe to delete.\
  The temp name adds about 20 characters to the path length, which matters for `MAX_PATH` on Windows.

On Windows:
- A save can rename over a file that is being loaded.
- The rename and `load` retry on access denied and sharing violation, up to about 1 second.
- A read-only target returns the same error code, so a save to it also stalls for about 1 second.

## Dependencies

All dependencies are fetched with `FetchContent` at configure time, from files in `cmake/`:

| Dependency | File | Version | When |
|---|---|---|---|
| [nlohmann/json] | `cmake/json.cmake` | `v3.11.3` | always |
| [CryptoPP] ([cryptopp-cmake]) | `cmake/cryptopp.cmake` | `CRYPTOPP_8_9_0` | `DATACOE_ENABLE_ENCRYPTION=ON` |
| [logcoe] | `cmake/logcoe.cmake` | `v0.1.1` | `DATACOE_USE_LOGCOE=ON` |
| [testcoe] (and [Google Test]) | `cmake/testcoe.cmake` | `v0.3.0` | `DATACOE_BUILD_TESTS=ON` |

A dependency is not fetched again if its target already exists (`nlohmann_json::nlohmann_json`, `cryptopp`, `logcoe`,
`testcoe`).\
To use your own copy, fetch it before datacoe.

`datacoe_config.hpp`, generated into the build directory, carries the `DATACOE_ENABLE_ENCRYPTION` and
`DATACOE_USE_LOGCOE` macros (`0` or `1`).

If your game uses [logcoe] itself, turn `DATACOE_USE_LOGCOE` ON, or the build fails.\
The `DEBUG` and `ERROR` enumerators in [logcoe] `v0.1.1`
(and in the stubs) also break the build after `<windows.h>` or with `-DDEBUG`.

[nlohmann]: https://github.com/nlohmann/json
[CryptoPP]: https://github.com/weidai11/cryptopp
[nlohmann/json]: https://github.com/nlohmann/json
[cryptopp-cmake]: https://github.com/abdes/cryptopp-cmake
[logcoe]: https://github.com/nircoe/logcoe
[testcoe]: https://github.com/nircoe/testcoe
[Google Test]: https://github.com/google/googletest
