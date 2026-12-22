# datacoe

C++ library that saves and loads one struct of your own to a JSON file, with optional encryption and crash-safe writes.

[![Windows](https://github.com/nircoe/datacoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/datacoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/datacoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-macos.yml)

## What is datacoe?

datacoe is a small save-game library for C++ games.\
You define a struct, add one macro, and `save` and `load` do the rest:

- The struct is written as JSON with [nlohmann/json](https://github.com/nlohmann/json)
- A save writes a temp file and renames it over the old one, so a crash never destroys the last save
- Save and load are thread-safe, the last save wins
- A missing file on load is a normal result, so a first launch is easy to detect
- Helpers find the right save folder on each platform

## Requirements

- Compiler: C++23 with `<expected>` and `<format>`
- Build system: CMake 3.22+
- Platforms: Windows, Linux, macOS

## Dependencies

Fetched with FetchContent at configure time, so configuring needs network access.

- [nlohmann/json](https://github.com/nlohmann/json): JSON parsing and serialization
- [CryptoPP](https://github.com/weidai11/cryptopp): AES encryption, only with encryption on
- [logcoe](https://github.com/nircoe/logcoe): logging, only with logging on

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

The macro goes right after the struct, in the same namespace.\
A key missing from the file keeps the field's default, so an old save still loads after you add a field.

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

- `DATACOE_ENABLE_ENCRYPTION` (default `OFF`): builds [CryptoPP](https://github.com/weidai11/cryptopp) and turns on
  `save(path, data, true)`.\
  `load` detects an encrypted file by itself.\
  With it OFF, asking for encryption returns `encryption_failure`.\
  The key is fixed in the source, so this keeps casual editing out and is not secure.
- `DATACOE_USE_LOGCOE` (default `OFF`): logs through [logcoe](https://github.com/nircoe/logcoe).\
  With it OFF, nothing is logged.\
  Your game calls `logcoe::initialize()`, datacoe never does.\
  If your game uses [logcoe](https://github.com/nircoe/logcoe) itself, turn it ON, see
  [Architecture](docs/ARCHITECTURE.md).

## Save location

`datacoe/utils/paths.hpp` has helpers that find the save folder on each platform.

```cpp
#include <datacoe/utils/paths.hpp>

auto dir = datacoe::user_data_directory("My Game");
if (!dir)
    return 1;

auto saved = datacoe::save(*dir / "save.json", data);
```

## Documentation

- [Architecture](docs/ARCHITECTURE.md): how it works, rules for your own data, dependencies
- [Contributing](docs/CONTRIBUTING.md): build, test and PR rules
- [Roadmap](docs/ROADMAP.md): version history and planned work

## License

MIT License, see [LICENSE](LICENSE).
