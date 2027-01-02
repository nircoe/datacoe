# Contributing to datacoe

## Development Setup

### Prerequisites
- CMake 3.22+
- C++23 compatible compiler, and a C compiler with `DATACOE_ENCRYPTION=ON`
- Network access at configure time, all dependencies except [Monocypher] are fetched with FetchContent

### Building from Source

```bash
git clone https://github.com/nircoe/datacoe.git
cd datacoe
mkdir build && cd build
cmake -DDATACOE_BUILD_TESTS=ON -DDATACOE_ENCRYPTION=ON ..
cmake --build .
```

CMake options:

| Option | Default | Effect |
|---|---|---|
| `DATACOE_ENCRYPTION` | `OFF` | Builds and links [Monocypher]. OFF makes `encrypt` and `decrypt` failing stubs |
| `DATACOE_LOGGING` | `OFF` | Fetches and links [logcoe]. OFF logs nothing |
| `DATACOE_BUILD_TESTS` | `OFF` | Fetches [testcoe] (which pulls in [Google Test]) and builds `tests/` |
| `DATACOE_BUILD_INDIVIDUAL_TESTS` | `OFF` | With `DATACOE_BUILD_TESTS=ON`, also builds one executable per test file |

Both `src` and `tests` build with `-Werror -Wall -Wextra -Wpedantic` (GCC and Clang) or `/W4 /WX` (MSVC).

### Running Tests

```bash
cd build
./tests/datacoe_tests                                      # the full suite
./tests/datacoe_tests --help                               # flags and test suites
./tests/datacoe_tests --list                               # every test
./tests/datacoe_tests --suite=SaveLoadTests                # one suite
./tests/datacoe_tests --test=SaveLoadTests.PlainRoundTrip  # one test
```

To run one test file as its own executable, configure with `-DDATACOE_BUILD_INDIVIDUAL_TESTS=ON`, rebuild, then run
for example `./tests/save_load_tests`, which takes the same flags.

Tests that need encryption skip themselves when `DATACOE_ENCRYPTION` is OFF.

### Web Tests

With the Emscripten SDK (7.0.5), Node and Chrome or Chromium (change `google-chrome` to its command):

```bash
emcmake cmake -B build-web -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_CXX_FLAGS=-fwasm-exceptions -DCMAKE_EXE_LINKER_FLAGS=-fwasm-exceptions \
    -DDATACOE_BUILD_TESTS=ON -DDATACOE_ENCRYPTION=ON -DDATACOE_LOGGING=ON
cmake --build build-web
node tests/web/run.js build-web/tests 120 google-chrome           # the full suite
node tests/web/run.js build-web/tests 120 google-chrome --reload  # saves across page reloads
```

Without `Release`, Emscripten prints an extra warning that fails the reload test.\
The exit tests are not built for the web.

## Project Structure

```
datacoe/
├── .clang-format         # Formatting rules
├── cmake/                # CMake helpers and dependency fetching
├── docs/                 # Architecture, contributing and roadmap
├── external/             # Vendored Monocypher, don't edit its sources
├── include/datacoe/      # Headers (save_load.hpp, saveable.hpp, encryption_key.hpp, utils/)
├── src/datacoe/utils/    # crypto, error, io, log, paths, random, task_thread and work_queue .cpp files, the private logger.hpp, web_storage.js
├── tests/                # Test files, support/ helpers, exit/ test program, web/ runner
├── tools/                # keygen.py, prints a random save key
└── .github/workflows/    # CI configuration
```

## Continuous Integration

Every PR is tested on Windows (MSVC and MinGW), Linux (GCC and Clang with libc++) and macOS (Apple Clang).\
All jobs build with logging and encryption ON, except Linux GCC, which builds with both OFF.

The web workflow (`ci-web.yml`) builds with Emscripten on Linux, Windows and macOS hosts.\
Linux runs the tests in headless Chrome and checks the link errors, the others only build and link the reload test page.

`retry-macos.yml` reruns a macOS job that never got a runner.

The Linux workflow also has a format check job:

```bash
git ls-files '*.cpp' '*.hpp' | xargs clang-format --dry-run -Werror
```

The Linux workflow's `Sanitizers` job runs the tests in a GCC Debug build, with encryption and logging ON.\
It uses AddressSanitizer, UndefinedBehaviorSanitizer and `float-cast-overflow`, and any finding fails it.

Jobs skip draft PRs.

## Coverage

The `Code Coverage` job in `ci-linux.yml` runs on pushes to `main` and on PRs that are ready for review.
- Linux, GCC, Debug build with `--coverage`, encryption ON and [logcoe] ON
- gcovr counts only `src/` and `include/`, and leaves out throw branches
- The job fails below 98% lines, 100% functions or 86% branches
- Failure paths that the OS almost never produces are reached through the `fail_point` test seam
- The full report is an HTML file attached to the run as an artifact
- PRs from forks and from Dependabot get no PR comment, because their token is read only

## Making Changes

### Code Style
- Keep lines under 120 characters
- Run `clang-format -i` on the C++ files you changed before pushing
- Build every error through `internal::make_error` so it is logged once
- Error messages start with the public function name (`datacoe::save()`, `datacoe::load()`, `datacoe::delete_save()`,
  `datacoe::save_async()` or `datacoe::load_async()`)
- Pin CI actions to a commit SHA, with the version in a comment

### Testing
- Shared helpers and test-local `saveable` structs live in `tests/support/test_support.hpp`
- Put a test in the file that matches the code it covers (`save_load_tests`, `paths_tests` and so on)
- Describe a new fixture with `TESTCOE_DESCRIBE_SUITE` in its test file, `--help` shows it
- To test a failure the OS almost never produces, declare a `fail_point_guard` from
  `tests/support/test_support.hpp` in the test body, for example
  `fail_point_guard guard(datacoe::internal::fail_point::write_file);`
- `fail_point` checks are compiled in only when `DATACOE_FAIL_POINTS` is 1, which `DATACOE_BUILD_TESTS` sets

## Pull Requests

- Title: `[Category]: Brief description`, in the imperative mood (`Add`, `Fix`)
- The description lists the major changes as bullet points
- Update the docs the change touches

[Monocypher]: https://github.com/LoupVaillant/Monocypher
[logcoe]: https://github.com/nircoe/logcoe
[testcoe]: https://github.com/nircoe/testcoe
[Google Test]: https://github.com/google/googletest
