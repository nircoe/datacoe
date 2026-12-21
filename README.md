# datacoe

C++ library that saves and loads one struct of your own to a JSON file, with optional encryption and crash-safe writes.

[![Windows](https://github.com/nircoe/datacoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/datacoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/datacoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-macos.yml)

## What is datacoe?

datacoe is a small save-game library for C++ games. It ships no data type. You define a struct, add one macro, and
`save` and `load` do the rest:

- The struct is written as JSON with [nlohmann/json](https://github.com/nlohmann/json)
- A save writes a temp file and renames it over the old one, so a crash never destroys the last save
- A missing file on load is a normal result, so a first launch is easy to detect
- Helpers find the right save folder on each platform

## Requirements

- Compiler: C++23 with `<expected>` and `<format>`. CI builds with MSVC, MinGW, GCC, Clang (libc++) and Apple Clang
- Build system: CMake 3.22+
- Platforms: Windows, Linux, macOS
- Network access at configure time, dependencies are fetched with FetchContent

## Quick Start

### 1. Add to your project (CMake)

```cmake
include(FetchContent)
FetchContent_Declare(
    datacoe
    GIT_REPOSITORY https://github.com/nircoe/datacoe.git
    GIT_TAG main
)
FetchContent_MakeAvailable(datacoe)

target_link_libraries(your_target PRIVATE datacoe)
```

Encryption and logging are off by default, see [Encryption and Logging](#encryption-and-logging).

### 2. Define a saveable struct

```cpp
#include <datacoe/save_load.hpp>
#include <string>
#include <vector>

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

The macro goes right after the struct, in the same namespace. A key missing from the file keeps the field's default,
so an old save still loads after you add a field.

### 3. Save and load

```cpp
#include <iostream>

int main()
{
    const std::filesystem::path path = "save.json";

    game::save_data data{"nir", 1200, {1, 2, 3}};
    if (auto saved = datacoe::save(path, data); !saved)
    {
        std::cerr << saved.error().message << '\n';
        return 1;
    }

    auto loaded = datacoe::load<game::save_data>(path);
    if (!loaded)
    {
        // No save file yet means a new game
        if (loaded.error().code == datacoe::error_code::file_not_found)
            loaded = game::save_data{};
        else
        {
            std::cerr << loaded.error().message << '\n';
            return 1;
        }
    }

    std::cout << loaded->nickname << ' ' << loaded->highscore << '\n';
    return 0;
}
```

## Encryption and Logging

Both are CMake options, set before `FetchContent_MakeAvailable`:

```cmake
set(DATACOE_ENABLE_ENCRYPTION ON)
set(DATACOE_USE_LOGCOE ON)
```

- `DATACOE_ENABLE_ENCRYPTION` (default `OFF`): builds CryptoPP and turns on `save(path, data, true)`. `load` detects an
  encrypted file by itself. With it OFF, asking for encryption returns `encryption_failure`. The key is fixed in the
  source, so this keeps casual editing out and is not secure.
- `DATACOE_USE_LOGCOE` (default `OFF`): logs through [logcoe](https://github.com/nircoe/logcoe). With it OFF, log
  calls compile to nothing. Your game calls `logcoe::initialize()`, datacoe never does. If your game uses logcoe
  itself, turn it ON, see [Dependencies](docs/ARCHITECTURE.md#dependencies).

## Features

- Save and load any struct that is `saveable`, as JSON
- Crash-safe save, the old file is only replaced by a finished one
- Optional AES encryption, detected from the file on load
- Thread-safe save and load
- Save folder helpers for Windows, macOS and Linux
- Errors through `std::expected`, with an `error_code` and a message
- Windows, Linux and macOS

## API Reference

All functions are in `namespace datacoe`. The full contract is in [Architecture](docs/ARCHITECTURE.md).

```cpp
#include <datacoe/save_load.hpp>

template <typename T>
std::expected<void, error> save(const std::filesystem::path &path, const T &data, bool encrypt = false);

template <typename T>
std::expected<T, error> load(const std::filesystem::path &path);
```

- `T` must be `saveable`: default constructible, copyable, with `to_json` and `from_json` (the macro adds both)
- `save` creates missing parent directories
- `error` holds `{ code, message }`

| Error code | Meaning |
|---|---|
| `file_not_found` | `load` on a missing file, the "new game" signal |
| `file_read_failure`, `file_write_failure` | The file could not be read or written |
| `parse_failure` | The file is not valid JSON |
| `deserialization_failure` | The JSON does not convert to `T` |
| `serialization_failure` | `T` does not convert to JSON and back |
| `encryption_failure`, `decryption_failure` | AES failed, or encryption is off |
| `invalid_argument` | An empty path or a bad game name |
| `path_resolution_failure`, `unsupported_platform` | The save folder could not be found |

### Save location

`datacoe/utils/paths.hpp` finds a folder to save in. It is a separate header, `save_load.hpp` does not include it.
Each function returns `std::expected<std::filesystem::path, datacoe::error>` and creates nothing on disk.

```cpp
#include <datacoe/utils/paths.hpp>

auto dir = datacoe::user_data_directory("My Game");
if (!dir)
    return 1;

auto saved = datacoe::save(*dir / "save.json", data);
```

| Function | Returns |
|---|---|
| `user_data_directory(game_name)` | The per-user data folder plus `game_name` |
| `executable_directory()` | The folder of the running executable |
| `resolve_path(relative)` | A path inside the executable folder |

On Windows the user folder is `%APPDATA%`, on macOS `~/Library/Application Support` and on Linux `$XDG_DATA_HOME` or
`~/.local/share`. Portable mode (saves next to the executable) is up to the game, see
[Architecture](docs/ARCHITECTURE.md#save-location-helpers).

## Thread Safety

`save` and `load` can run at the same time on one path. Every `load` returns one complete save and the last save wins.
A crash can leave a stray `<file>.<token>.datacoe.tmp` file next to the save. It is safe to delete. Details and the
Windows notes are in [Architecture](docs/ARCHITECTURE.md#thread-safety).

## Documentation

- [Architecture](docs/ARCHITECTURE.md): how it works, rules for your own data, dependencies
- [Contributing](docs/CONTRIBUTING.md): build, test and PR rules
- [Roadmap](docs/ROADMAP.md): implemented features and planned work

## License

MIT License, see [LICENSE](LICENSE).
