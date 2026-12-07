# Orchestra Desk

Natívna desktopová aplikácia AI asistenta pre Windows, Linux a macOS v **C++20 a Qt 6 Widgets**.
Projekty, orchestrátor a subagenti, Skills, MCP klient, prísny bezpečnostný model a maskot **Bystrík**.

> Stav: **M2 – hlavné okno a chat**. Plán milníkov je v [`docs/architecture.md`](docs/architecture.md),
> priebeh v [`CHANGELOG.md`](CHANGELOG.md) a [`docs/milestones/`](docs/milestones/).

## Požiadavky

- CMake ≥ 3.25, Ninja
- Kompilátor: MSVC 19.38+, GCC 13+, Clang 17+ / Apple Clang 15+
- Qt 6.5+ (odporúčané 6.8 LTS), viď [ADR-0004](docs/adr/0004-dependency-acquisition.md)
- [vcpkg](https://github.com/microsoft/vcpkg) (`VCPKG_ROOT`)

## Build

```sh
cmake --preset dev-debug -DCMAKE_PREFIX_PATH=<Qt>/6.8.x/<platforma>
cmake --build --preset dev-debug
ctest --preset dev-debug
```

Release: `cmake --preset release && cmake --build --preset release`.

Presety: `dev-debug`, `dev-asan`, `dev-tsan`, `release`, `ci-linux`, `ci-windows`, `ci-macos`, `ci-asan`, `ci-tsan`.

## Spustenie

```
orchestra-desk [--safe-mode] [--log-level trace|debug|info|warn|error] [--profile <meno>]
```

Logy (JSON, rotované 10 × 10 MB, tajomstvá redigované) sú v `AppDataLocation/logs`,
databáza `app.db` v `AppDataLocation`, konfigurácia `config.json` v `AppConfigLocation`
(schéma: [`resources/config/config.schema.json`](resources/config/config.schema.json)).
Každý kľúč sa dá prepísať premennou prostredia, napr. `ORCHESTRA_LOGGING__LEVEL=debug`,
`ORCHESTRA_LIMITS__MAX_AGENTS=4`. API kľúče sa nikdy neukladajú do configu, iba do OS keychainu.

## Klávesové skratky

| Skratka | Akcia |
|---|---|
| Ctrl+N | nový chat |
| Ctrl+F | vyhľadávanie v histórii |
| Ctrl+. | skryť/zobraziť pravý panel |
| Ctrl+Shift+K | kill switch |
| Enter / Shift+Enter | odoslať / nový riadok |
| Esc | zastaviť generovanie |

## Dokumentácia

- [Architektúra](docs/architecture.md)
- [ADR](docs/adr/)
- [Milníky](docs/milestones/)
- [Licencie závislostí](THIRD_PARTY_LICENSES.md)
