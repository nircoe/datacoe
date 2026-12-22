# Contributing to datacoe

## Development Setup

### Prerequisites
- CMake 3.22+
- C++23 compatible compiler
- Network access at configure time, dependencies are fetched with FetchContent

### Building from Source

```bash
git clone https://github.com/nircoe/datacoe.git
cd datacoe
mkdir build && cd build
cmake -DDATACOE_BUILD_TESTS=ON -DDATACOE_ENABLE_ENCRYPTION=ON ..
cmake --build .
```

CMake options:

| Option | Default | Effect |
|---|---|---|
| `DATACOE_ENABLE_ENCRYPTION` | `OFF` | Links [CryptoPP] for real AES. OFF makes `encrypt` and `decrypt` failing stubs |
| `DATACOE_USE_LOGCOE` | `OFF` | Fetches and links [logcoe]. OFF gives no-op `logcoe` stubs from `datacoe_config.hpp` |
| `DATACOE_BUILD_TESTS` | `OFF` | Fetches [testcoe] (which pulls in [Google Test]) and builds `tests/` |
| `DATACOE_BUILD_INDIVIDUAL_TESTS` | `OFF` | With `DATACOE_BUILD_TESTS=ON`, also builds one executable per test file |

Both `src` and `tests` build with `-Werror -Wall -Wextra -Wpedantic` (GCC and Clang) or `/W4 /WX` (MSVC), so a
warning fails the build.

### Running Tests

```bash
cd build
./tests/datacoe_tests                                      # the full suite
./tests/datacoe_tests --suite=SaveLoadTests                # one suite
./tests/datacoe_tests --test=SaveLoadTests.PlainRoundTrip  # one test
```

To run one test file as its own executable, configure with `-DDATACOE_BUILD_INDIVIDUAL_TESTS=ON`, rebuild, then run
for example `./tests/save_load_tests`.

Tests that need encryption skip themselves when `DATACOE_ENABLE_ENCRYPTION` is OFF.\
CI only builds with it ON, so check the OFF build locally when you touch `io.cpp`.

## Project Structure

```
datacoe/
├── .clang-format         # Formatting rules
├── cmake/                # CMake helpers and dependency fetching
├── docs/                 # Architecture, contributing and roadmap
├── include/datacoe/      # Public headers (save_load.hpp, saveable.hpp, utils/)
├── src/datacoe/utils/    # error.cpp, io.cpp, paths.cpp
├── tests/                # Test files, shared helpers in tests/support/
└── .github/workflows/    # CI configuration
```

## Continuous Integration

Every PR is tested on Windows (MSVC and MinGW), Linux (GCC and Clang with libc++) and macOS (Apple Clang).\
Every job builds with `DATACOE_ENABLE_ENCRYPTION=ON` and runs `./tests/datacoe_tests`.\
All jobs build with `DATACOE_USE_LOGCOE=ON` except Linux GCC, which covers the stubs with it OFF.

The Linux workflow also has a format check job:

```bash
git ls-files '*.cpp' '*.hpp' | xargs clang-format --dry-run -Werror
```

Jobs skip draft PRs.

## Coverage

The `Code Coverage` job in `ci-linux.yml` runs on pushes to `main` and on PRs that are ready for review.
- Linux, GCC, Debug build with `--coverage`, encryption ON and [logcoe] ON
- gcovr counts only `src/` and `include/`, and leaves out throw branches
- The job fails below 98% lines, 100% functions or 86% branches
- To change a floor, edit `--fail-under-line`, `--fail-under-function` or `--fail-under-branch` in the gcovr step
- Failure paths that the OS and [CryptoPP] never produce are
  reached through the `fail_point` test seam
- The full report is an HTML file attached to the run as an artifact
- PRs from forks and from Dependabot get no PR comment, because their token is read only

## Making Changes

### Code Style
- Keep lines under 120 characters
- Formatting follows `.clang-format`
- Run `clang-format -i` on the C++ files you changed before pushing
- Build every error through `internal::make_error` so it is logged once
- Error messages start with the public function name (`datacoe::save()` or `datacoe::load()`)

### Testing
- Add tests for new behavior
- Shared helpers and test-local `saveable` structs live in `tests/support/test_support.hpp`
- Put a test in the file that matches the code it covers (`save_load_tests`, `paths_tests` and so on)
- To test a failure the OS or [CryptoPP] never produces, declare a
  `fail_point_guard` from `tests/support/test_support.hpp` in the test body, for example
  `fail_point_guard guard(datacoe::internal::fail_point::write_file);`
- The point stays on until the end of the scope
- `fail_point` checks are compiled in only when `DATACOE_ENABLE_FAIL_POINTS` is 1, which `DATACOE_BUILD_TESTS` sets
- In every other build each check is a constant false

## Pull Requests

- Open a PR from a feature branch, CI must pass
- Title: `[Category]: Brief description`, in the imperative mood (`Add`, `Fix`)
- The description lists the major changes as bullet points
- Update the docs the change touches

[CryptoPP]: https://github.com/weidai11/cryptopp
[logcoe]: https://github.com/nircoe/logcoe
[testcoe]: https://github.com/nircoe/testcoe
[Google Test]: https://github.com/google/googletest
