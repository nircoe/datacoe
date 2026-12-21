# datacoe Architecture

## Overview

datacoe saves and loads one struct of your own to a file as JSON. It can encrypt the file, writes it so a crash
never destroys the old save, and can find the right folder for it. It ships no data type. You define the struct.

## Component Architecture

The library is a header-only `save`/`load` API on top of a small compiled I/O layer, all in `namespace datacoe`:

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

The save location helpers (`datacoe/utils/paths.hpp`) sit beside this stack. `save_load.hpp` does not include
them, so a game that picks its own folder does not pay for them.

## Core Components

### saveable
- **File**: `include/datacoe/saveable.hpp`
- **Purpose**: The concept a struct has to satisfy to be saved

`saveable<T>` needs `std::semiregular<T>` (default constructible and copyable) plus nlohmann `to_json` and
`from_json` that ADL can find. Add `NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(...)` right after the struct,
at namespace scope and in the same namespace as the struct:

```cpp
namespace game
{
    struct save_data
    {
        std::string nickname;
        int highscore = 0;
        std::vector<int> unlocked_levels;
    };
    NLOHMANN_DEFINE_TYPE_NON_INTRUSIVE_WITH_DEFAULT(save_data, nickname, highscore, unlocked_levels)
}
```

The `WITH_DEFAULT` form keeps the field's default when a key is missing, so an old save still loads after you add
a field.

Rules for your own data:
- Members must own their data. No `std::string_view`, pointers or other views, because `load` builds the value
  from a temporary json.
- A struct derived from a saveable struct needs its own macro call. Otherwise the base's functions are found and
  the derived members are silently not saved.
- Number conversion is as lenient as nlohmann's. A hand-edited `12.9` loads as `12`, `true` as `1`, and
  out-of-range numbers are undefined behavior. For strict loading, write your own `from_json`.
- To store several types, compose them into one struct (each nested struct needs its own macro call and a default
  constructor) or use one file per concern.

### save and load
- **File**: `include/datacoe/save_load.hpp`
- **Purpose**: The public API

```cpp
template <typename T>
[[nodiscard]] std::expected<void, error> save(const std::filesystem::path &path, const T &data,
                                              bool encrypt = false);

template <typename T>
[[nodiscard]] std::expected<T, error> load(const std::filesystem::path &path);
```

- `save` serializes with `dump()`, then parses the text and converts it back before writing. NaN and Inf floats
  dump as `null` and binary values as an object, so such a save would write fine and never load. The check turns
  that into `serialization_failure` and keeps the last good save.
- `load` reads the file, checks for the `DATACOE_ENCRYPTED` prefix and decrypts when it is there. There is no flag
  to pass.
- A missing file on `load` is `file_not_found`. That is the "new game" signal, not a failure.
- `save` creates missing parent directories. They stay if the write fails after that.
- A type that is not `saveable` gives one `static_assert` message instead of a template error wall. The body sits
  in an `if constexpr` so the compiler does not go on to instantiate nlohmann for it.

### Errors
- **Files**: `include/datacoe/utils/error.hpp`, `src/datacoe/utils/error.cpp`
- **Purpose**: One error type for the whole library

`error_code` is an enum, and `error` holds `{ code, message }`:

| Code | Raised by |
|---|---|
| `file_not_found` | `load` on a missing file |
| `file_read_failure`, `file_write_failure` | the I/O layer |
| `parse_failure` | `load`, the text is not valid JSON |
| `deserialization_failure` | `load`, the JSON does not convert to `T` |
| `serialization_failure` | `save`, `T` does not convert to JSON and back |
| `encryption_failure`, `decryption_failure` | AES, or the OFF stubs |
| `invalid_argument` | an empty path, a bad game name, a path outside the executable folder |
| `path_resolution_failure`, `unsupported_platform` | the save location helpers |

Every error is built through `internal::make_error`, which logs it once. `file_not_found` logs at debug level
because a first launch has no save. The rest log at error level. Messages start with the public function name,
such as `datacoe::save()`.

### I/O and AES layer
- **Files**: `include/datacoe/utils/io.hpp`, `src/datacoe/utils/io.cpp`
- **Purpose**: File read, crash-safe write, AES. Internal, in `datacoe::internal`, not public API

Write steps:
1. Check the path has a file name and create missing parent directories.
2. Write `<path>.<token>.datacoe.tmp` next to the target.
3. Rename the temp file over the target.

The old save is only replaced by the rename, so a crash or a write error never destroys it. The standard library
has no fsync, so a power cut can still leave a partial file after the rename. A failed save removes its temp file.

The save is replaced, not written in place. A symlink pointing at the save file itself is not supported (it becomes
a regular file and the permissions reset to the default). A symlinked directory works.

Encryption is AES-128 in CBC mode through CryptoPP. The file is `DATACOE_ENCRYPTED` followed by the Base64 of the
random IV and the ciphertext. The key is hardcoded in `io.cpp`, so this keeps casual editing out, it is not
secure. With `DATACOE_ENABLE_ENCRYPTION` OFF, CryptoPP is not built and `encrypt` and `decrypt` are stubs that
return `encryption_failure` and `decryption_failure`. Plain saves work the same either way.

### Save location helpers
- **Files**: `include/datacoe/utils/paths.hpp`, `src/datacoe/utils/paths.cpp`
- **Purpose**: Find the folder to save in

All three return `std::expected<std::filesystem::path, error>` and only build a path, they create nothing on disk
(`save` creates the folder).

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

- Lookup order: the environment variable first (empty or relative counts as unset), then the OS lookup (the
  passwd entry on macOS and Linux, the known folder on Windows), then `path_resolution_failure`. It never falls
  back to the executable folder on its own.
- The game name is the folder name. Allowed: ASCII letters, digits, space, `.` `_` `-` and `'`, up to 64
  characters. No leading or trailing `.` or space. Windows reserved names (CON, NUL, COM1 and similar) are
  rejected on every platform. A bad name returns `invalid_argument`.
- `resolve_path` rejects an empty, absolute or `..` escaping path with `invalid_argument`.
- Other platforms return `unsupported_platform`.

Portable mode (saves next to the executable, for a USB stick or a zip) is the game's choice, datacoe has no switch
for it. A common way is a marker file:

```cpp
std::expected<std::filesystem::path, datacoe::error> save_directory()
{
    auto exe_dir = datacoe::executable_directory();
    if (!exe_dir)
        return std::unexpected(exe_dir.error());

    std::error_code ec;
    if (std::filesystem::exists(*exe_dir / "portable.txt", ec))
        return exe_dir;

    return datacoe::user_data_directory("My Game");
}
```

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

Concurrent `save` and `load` on one path are safe. Every `load` returns one complete save, and the last save wins.

- Each save writes its own temp file, `<path>.<token>.datacoe.tmp`. The token is a per-process random number plus
  a counter, so two saves never share a temp file.
- Nothing cleans up a temp file left by a crash. It is safe to delete. The temp name adds about 20 characters to
  the path length, which matters for `MAX_PATH` on Windows.

Windows details:
- Loads open the file with `CreateFileW` and `FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE`, so a save
  can rename over a file that is being loaded.
- The rename, and the open and stat in `load`, retry only on access denied and sharing violation, up to 50 tries.
  The wait grows 2, 4, 8, 16 ms and then stays at 20 ms, so the worst case is about 1 second. A directory in the
  way is not retried. This is best effort against antivirus scans and other saves.
- Known limit: a read-only target stalls a save for about 1 second, because it returns the same error code as
  contention.
- CI runs on MSVC and MinGW. MinGW cannot create symlinks, so the `SaveThroughSymlinkedDirectory` test skips there.

## Dependencies

All dependencies are fetched with `FetchContent` at configure time, from files in `cmake/`:

| Dependency | File | Pin | When |
|---|---|---|---|
| nlohmann/json | `cmake/json.cmake` | `v3.11.3` | always |
| CryptoPP (cryptopp-cmake) | `cmake/cryptopp.cmake` | `CRYPTOPP_8_9_0` | `DATACOE_ENABLE_ENCRYPTION=ON` |
| logcoe | `cmake/logcoe.cmake` | `v0.1.1` | `DATACOE_USE_LOGCOE=ON` |
| testcoe (and Google Test) | `cmake/testcoe.cmake` | `v0.3.0` | `DATACOE_BUILD_TESTS=ON` |

To move a pin, edit its `GIT_TAG` in the matching `cmake/*.cmake` file.

Each `datacoe_fetch_*()` function skips its fetch when the target already exists (`nlohmann_json::nlohmann_json`,
`cryptopp`, `logcoe`, `testcoe`). If your project provides one of them, fetch yours before datacoe and datacoe
uses it.

Options:
- `DATACOE_ENABLE_ENCRYPTION` (default `OFF`): see the I/O and AES layer above.
- `DATACOE_USE_LOGCOE` (default `OFF`): OFF gives no-op `logcoe` stubs from `datacoe_config.hpp`, so log calls need
  no `#if`. Your game calls `logcoe::initialize()`, datacoe never does, and nothing is logged until it does.
  Linked as an interface dependency of the headers.

`datacoe_config.hpp` is generated into the build directory from `cmake/datacoe_config.hpp.in`. It carries the
`DATACOE_ENABLE_ENCRYPTION` and `DATACOE_USE_LOGCOE` macros (`0` or `1`) and the logcoe stubs.

If your game uses logcoe itself, turn the option ON. With it OFF, datacoe's stubs clash with `<logcoe.hpp>` and the
build fails. The `DEBUG` and `ERROR` enumerators in logcoe `v0.1.1` (and in the stubs) also break the build after
`<windows.h>` or with `-DDEBUG`.

## Key Design Decisions

- **A concept instead of fork-and-modify**: The library has no data type. You define a `saveable` struct, so
  there is no per-game branch to maintain.
- **`std::expected` instead of exceptions at the API**: Callers check a return value, and `file_not_found` is a
  normal result for a first launch. Exceptions from nlohmann and the standard library are caught inside and
  turned into an `error`.
- **No fallback to the executable folder**: Saving next to the executable fails on read-only install folders and
  gets wiped by updates. If the user folder cannot be found, the helpers return an error and the game decides.
- **Rename for crash safety, no fsync**: The standard library has none, and the rename keeps the old save intact
  through a crash. A power cut is not covered.
- **Header-only templates over a small compiled layer**: `save` and `load` are templates over your type. The
  platform and CryptoPP code stays in `io.cpp` and `paths.cpp`, so your game does not include `windows.h` or
  CryptoPP headers.
- **A fail point seam for tests**: `fail_point.hpp` lets tests force failures that the OS and CryptoPP never
  produce, such as a failed write or a missing home folder. It is compiled in only when
  `DATACOE_ENABLE_FAIL_POINTS` is 1, which `DATACOE_BUILD_TESTS` sets. In every other build each check is a
  constant false, so the library you ship carries no test hooks.
