# datacoe Roadmap

## Implemented Features

- Generic `save` and `load` for any struct that is `saveable`, with JSON serialization using nlohmann/json
- Crash-safe save (write to a temp file, then rename)
- Thread-safe save and load, concurrent calls on one path are safe and the last save wins
- Save location helpers (per-user data folder, executable folder)
- Optional AES encryption using CryptoPP, detected from the file on load
- Optional logging with logcoe
- Typed error handling with `std::expected` and `error_code`
- Automated dependency management with FetchContent
- Test suite with testcoe and Google Test
- Test coverage report in CI
- Cross-platform support (Windows, macOS, Linux)

## Future Plans

### High Priority
- Secure encryption key management: Replace the fixed key with secure storage and derivation
- Backup of the previous save to recover from corrupted files
- Save data versioning and migration

### Medium Priority
- Asynchronous save and load operations
- Auto-save with configurable intervals
- Save data compression
- Multiple save slots with profile management

### Future Considerations
- Performance optimizations for large data sets
- Support for additional build systems (Make, Visual Studio, Meson)
- Cloud save integration
- Save data analytics and statistics

## Feature Requests

Have an idea for datacoe? Please open an issue on GitHub with the "enhancement" label.

## Versioning

datacoe follows [Semantic Versioning](https://semver.org/) (SemVer).
