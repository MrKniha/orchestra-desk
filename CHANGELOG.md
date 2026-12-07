# Changelog

Formát podľa [Keep a Changelog](https://keepachangelog.com/), verzie podľa [SemVer](https://semver.org/).

## [Unreleased]

### M0 – Základ repozitára
- CMake + presety, vcpkg manifest s pinned baseline, `.clang-format`, `.clang-tidy`.
- Knižnice `od_core`, `od_infra`, `od_ui`, `od_app` a aplikácia `orchestra-desk`.
- Logging cez spdlog: rotujúce JSON logy, redakcia tajomstiev na každom sinku.
- `AppContext`, CLI prepínače `--safe-mode`, `--log-level`, `--profile`.
- Kostra hlavného okna (sidebar, stred, pravý panel, stavový riadok s kill switch).
- Typy `ActivityEvent`.
- CI matrix: Linux (GCC, Clang, ASan+UBSan), Windows (MSVC), macOS (arm64); kontrola zakázaných jazykov.
- ADR-0001 (Qt Widgets), ADR-0002 (threading), ADR-0003 (event-sourced observability), ADR-0004 (závislosti).
