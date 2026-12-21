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
| `DATACOE_ENABLE_ENCRYPTION` | `OFF` | Links CryptoPP for real AES. OFF makes `encrypt` and `decrypt` failing stubs |
| `DATACOE_USE_LOGCOE` | `OFF` | Fetches and links logcoe. OFF gives no-op `logcoe` stubs from `datacoe_config.hpp` |
| `DATACOE_BUILD_TESTS` | `OFF` | Fetches testcoe (which pulls in Google Test) and builds `tests/` |
| `DATACOE_BUILD_INDIVIDUAL_TESTS` | `OFF` | With `DATACOE_BUILD_TESTS=ON`, also builds one executable per test file |

Both `src` and `tests` build with `-Werror -Wall -Wextra -Wpedantic` (GCC and Clang) or `/W4 /WX` (MSVC), so a
warning fails the build.

When fetching datacoe from another CMake project, set the options with `set(DATACOE_BUILD_TESTS ON)` before
`FetchContent_MakeAvailable(datacoe)`.

### Running Tests

```bash
cd build
./tests/datacoe_tests                                      # the full suite
./tests/datacoe_tests --suite=SaveLoadTests                # one suite
./tests/datacoe_tests --test=SaveLoadTests.PlainRoundTrip  # one test
```

Suites: `SaveableTests`, `IoTests`, `PathsTests`, `SaveLoadTests`, `IntegrationTests`, `ErrorHandlingTests`,
`MemoryTests`, `PerformanceTests`.

To run one test file as its own executable, configure with `-DDATACOE_BUILD_INDIVIDUAL_TESTS=ON`, rebuild, then run
for example `./tests/save_load_tests`.

Tests that need encryption skip themselves when `DATACOE_ENABLE_ENCRYPTION` is OFF. CI only builds with it ON, so
check the OFF build locally when you touch `io.cpp`.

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

All pull requests are automatically tested on:

- **Windows**: MSVC and MinGW
- **Linux**: GCC and Clang (Clang builds with libc++)
- **macOS**: Apple Clang

Every job builds with `DATACOE_ENABLE_ENCRYPTION=ON` and runs `./tests/datacoe_tests`. All jobs build with
`DATACOE_USE_LOGCOE=ON` except Linux GCC, which covers the stubs with it OFF.

The Linux workflow also has a format check job:

```bash
git ls-files '*.cpp' '*.hpp' | xargs clang-format --dry-run -Werror
```

Workflow jobs skip draft PRs. They run on push and on PRs that are ready for review.

## Coverage

The `Code Coverage` job in `ci-linux.yml` reports test coverage on every push and every PR that is ready for review.

### Job setup
- Linux, GCC, Debug build with `--coverage`, encryption ON and logcoe ON, then `./tests/datacoe_tests`
- gcovr 8.9 reads the results. It counts only files under `src/` and `include/`, so tests and fetched
  dependencies stay out
- Throw branches are excluded from the branch count (`--exclude-throw-branches`)
- Failure paths that the OS and CryptoPP never produce are reached through the `fail_point` test seam

### Floors
- The job fails if lines drop below 98%, functions below 100% or branches below 86%
- To change a floor, edit `--fail-under-line`, `--fail-under-function` or `--fail-under-branch` in the gcovr step
- When the job fails, the summary, the HTML report and the PR comment are still published first

### Reading the results
- Open the job on the PR checks page. The job summary has a table with line, function and branch coverage for
  each file
- The PR gets one comment with the three totals and a link to the full report. It is updated on each push
- The full report is one HTML file attached to the run as an artifact. It shows which lines and branches no test
  reaches
- PRs from forks and from Dependabot get no comment, because their token is read only. The job summary and the
  artifact are still there

## Making Changes

### Code Style
- Keep lines under 120 characters
- Formatting follows `.clang-format`. Run `clang-format -i` on the C++ files you changed before pushing
- Build every error through `internal::make_error` so it is logged once
- Error messages start with the public function name (`datacoe::save()` or `datacoe::load()`)

### Testing
- Add tests for new behavior. Shared helpers and test-local `saveable` structs live in
  `tests/support/test_support.hpp`
- Put a test in the file that matches the code it covers (`save_load_tests`, `paths_tests` and so on)
- To test a failure the OS or CryptoPP never produces, declare a `fail_point_guard` from
  `tests/support/test_support.hpp` in the test body, for example
  `fail_point_guard guard(datacoe::internal::fail_point::write_file);`. The point stays on until the end of the scope

### Pull Request Process

Open a PR from a feature branch. CI must pass.

### Commit Messages
- Use the prefix `[Category]: Brief description` for the PR title, in the imperative mood (`Add`, `Fix`)
- The PR description lists the major changes as bullet points
- The squashed commit title is the PR title, and its message is the PR description

## Adding New Features

1. Update the public API in `include/datacoe/` if needed
2. Add the implementation in `src/datacoe/utils/`, or keep it a header-only template
3. Add tests for the new behavior
4. Update the docs (`README.md`, `docs/ARCHITECTURE.md`, `docs/ROADMAP.md`)

## Questions?

Open an issue on GitHub for bug reports, feature requests or questions.
