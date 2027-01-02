> [!IMPORTANT]
> **This is the README of the next version, which is not released yet.**\
> For the latest release, read [README.md](README.md).

# datacoe

C++ library that saves and loads one struct of your own to a JSON file, with optional encryption and crash-safe writes.

[![Windows](https://github.com/nircoe/datacoe/actions/workflows/ci-windows.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-windows.yml)
[![Linux](https://github.com/nircoe/datacoe/actions/workflows/ci-linux.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-linux.yml)
[![macOS](https://github.com/nircoe/datacoe/actions/workflows/ci-macos.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-macos.yml)
[![Web](https://github.com/nircoe/datacoe/actions/workflows/ci-web.yml/badge.svg)](https://github.com/nircoe/datacoe/actions/workflows/ci-web.yml)

## What is datacoe?

datacoe is a small save-game library for C++ games.\
You define a struct, add one macro, and call `save` and `load`, or their async versions:

- The struct is written as JSON with [nlohmann/json](https://github.com/nlohmann/json)
- A save writes a temp file and renames it over the old one, so a crash or a power cut never destroys the last save\
  On the web, a power cut can lose the newest saves
- `save` and `load` wait for the disk and can take several ms, use `save_async` and `load_async` during gameplay
- Save and load are thread-safe, the last save wins
- A missing file on load is a normal result, so a first launch is easy to detect
- Helpers find the right save folder on each platform
- Web games keep their saves in the browser, see [Web games](#web-games)

## Requirements

- Compiler: C++23 with `<expected>` and `<format>`
- Build system: CMake 3.22+
- Platforms: Windows, Linux, macOS, web (tested with Emscripten 7.0.5)

## Dependencies

- [nlohmann/json](https://github.com/nlohmann/json): JSON parsing and serialization
- [logcoe](https://github.com/nircoe/logcoe): logging, only with logging on
- [Monocypher](https://github.com/LoupVaillant/Monocypher): encryption, only with encryption on

[Monocypher](https://github.com/LoupVaillant/Monocypher) is included in this repo.\
The others are fetched with FetchContent at configure time, so configuring needs network access.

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
    DATACOE_SAVEABLE(save_data, nickname, highscore, unlocked_levels)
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

`datacoe::delete_save(path)` deletes a save, it returns `file_not_found` if there is none.\
A web game needs a different path, see [Web games](#web-games).

### 4. Save and load without blocking

`save_async` and `load_async` return a `std::future` and do the work on another thread (on the web, on the caller):

```cpp
// data is copied at the call, so the game can keep changing it
auto saving = datacoe::save_async(path, data);

auto loading = datacoe::load_async<game::save_data>(path);
while (loading.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
    draw_loading_screen(); // your own code
auto loaded = loading.get();

if (auto saved = saving.get(); !saved)
    std::cerr << saved.error().message << '\n';

datacoe::wait_for_pending(); // before main returns
```

- Calls run in the order you make them, and `save`, `load` and `delete_save` first wait for all of them.
- Call `wait_for_pending()` before `main` returns.
- Don't save every frame, the queue has no limit.

The rules for your own data and the limits at exit are in [Architecture](docs/ARCHITECTURE.md#thread-safety).

## Encryption and Logging

Both are CMake options, set before `FetchContent_MakeAvailable`:

```cmake
set(DATACOE_ENCRYPTION ON)
set(DATACOE_LOGGING ON)
```

- `DATACOE_ENCRYPTION` (default `OFF`): lets you pass a key to `save`, `load` and the async calls, see
  [Encrypted saves](#encrypted-saves).\
  It also needs a C compiler.\
  With it OFF, `save` with a key returns `encryption_failure`.
- `DATACOE_LOGGING` (default `OFF`): logs through [logcoe](https://github.com/nircoe/logcoe).\
  Warnings and errors print to the console as `[datacoe]` lines, no setup needed.\
  `datacoe::set_log_level` changes the level, `datacoe::log_level::none` silences them.\
  With it OFF, nothing is logged.\
  On the web, browser storage errors print to the browser console with any of these settings.\
  A game that uses [logcoe](https://github.com/nircoe/logcoe) itself links it too, see
  [Architecture](docs/ARCHITECTURE.md#logging-includedatacoeutilsloghpp).

### Encrypted saves

With Python 3, run `python3 tools/keygen.py` from this repo once, and paste the key it prints into your game:

```cpp
constexpr datacoe::encryption_key SAVE_KEY = { /* the bytes from keygen.py */ };

auto saved = datacoe::save(path, data, SAVE_KEY);
auto loaded = datacoe::load<game::save_data>(path, SAVE_KEY);
```

- Without the key, the content of a save can't be read, and `load` rejects a file that was changed.
- The key is inside your game, so a player who looks for it can find it.
- Keep the key, saves made with it can't be loaded with another one.
- Don't commit the key to a public repo.

The other limits are in [Architecture](docs/ARCHITECTURE.md#encryption-includedatacoeutilscryptohpp).

## Save location

`datacoe/utils/paths.hpp` has helpers that find the save folder on each platform.

```cpp
#include <datacoe/utils/paths.hpp>

auto dir = datacoe::user_data_directory("My Game");
if (!dir)
    return 1;

auto saved = datacoe::save(*dir / "save.json", data);
```

## Web games

Set the C++ exceptions flag for your whole project, before fetching datacoe:

```cmake
if(EMSCRIPTEN)
    add_compile_options(-fwasm-exceptions) # or -fexceptions, on both lines
    add_link_options(-fwasm-exceptions)
endif()
```

`save` and `delete_save` work only under `user_data_directory()` (`/datacoe/`), `load` works on any path.\
Use a game name no other game uses:

```cpp
auto dir = datacoe::user_data_directory("My Unique Game");
if (!dir)
    return 1;

auto saved = datacoe::save(*dir / "save.json", data);
```

Two games on the same site that use the same path overwrite each other's saves.\
Any game on the same site can read, change and delete datacoe saves, so don't store secrets or tokens.

Don't ship files under `/datacoe/`, load defaults from another folder.\
A shipped file with a stored save at the same path can stop the page at start.

- Saves are stored in the browser's IndexedDB and loaded before `main`.
- A successful `save` means the data is in memory and the browser write has started.\
  A later failure shows only in the browser console.
- Reloading or closing the page right after `save` or `delete_save` rarely loses that change, but it can.
- A power cut or a system crash can lose the newest saves, the ones before them stay.
- Delete saves only with `delete_save`, a file removed with `std::filesystem::remove` is back after a reload.
- With two open tabs the last save wins, and the other tab sees it only after a reload.
- `save_async` and `load_async` run on the caller.
- `-sWASMFS` is not supported, the link fails.
- Tested in Chrome and Firefox.\
  Safari and pages embedded in another site (such as itch.io) are untested.

When the browser blocks storage, or doesn't answer within 10 seconds, the game starts without its saves:

| Call | Result |
|---|---|
| `save` | `file_write_failure`, the data is kept in memory until the page is closed |
| `load` of a save that is not in memory | `file_read_failure`, not `file_not_found` |
| `delete_save` | `file_write_failure` |

Don't treat `file_read_failure` as a new game.

## Documentation

- [Architecture](docs/ARCHITECTURE.md): how it works, rules for your own data, dependencies
- [Contributing](docs/CONTRIBUTING.md): build, test and PR rules
- [Roadmap](docs/ROADMAP.md): version history and planned work

## License

MIT License, see [LICENSE](LICENSE).\
[Monocypher](https://github.com/LoupVaillant/Monocypher) has its own license, see
[LICENCE.md](external/monocypher/LICENCE.md).
