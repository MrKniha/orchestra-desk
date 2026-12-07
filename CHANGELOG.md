# Changelog

Formát podľa [Keep a Changelog](https://keepachangelog.com/), verzie podľa [SemVer](https://semver.org/).

## [Unreleased]

### M1 – Storage a konfigurácia
- SQLite RAII wrapper, transakcie, verzované migrácie, schéma `app.db` v1 s append-only tabuľkou `events`.
- DB zápisové vlákno s dávkovaním (100 úloh / 50 ms) a savepointom na úlohu.
- `EventBus` (UUIDv7, redakcia, perzistencia, queued signál) a `ActivityRepository` so stránkovaním.
- `ConfigStore`: JSON schéma, vrstvenie defaults < súbor < env < CLI, migrácie, atomický zápis.
- Tajomstvá cez QtKeychain (`KeychainSecretStore`), `InMemorySecretStore` pre testy.
- CI: TSan job, libsecret. ADR-0005, ADR-0006.

### M0 – Základ repozitára
- CMake + presety, vcpkg manifest s pinned baseline, `.clang-format`, `.clang-tidy`.
- Knižnice `od_core`, `od_infra`, `od_ui`, `od_app` a aplikácia `orchestra-desk`.
- Logging cez spdlog: rotujúce JSON logy, redakcia tajomstiev na každom sinku.
- `AppContext`, CLI prepínače `--safe-mode`, `--log-level`, `--profile`.
- Kostra hlavného okna (sidebar, stred, pravý panel, stavový riadok s kill switch).
- Typy `ActivityEvent`.
- CI matrix: Linux (GCC, Clang, ASan+UBSan), Windows (MSVC), macOS (arm64); kontrola zakázaných jazykov.
- ADR-0001 (Qt Widgets), ADR-0002 (threading), ADR-0003 (event-sourced observability), ADR-0004 (závislosti).
