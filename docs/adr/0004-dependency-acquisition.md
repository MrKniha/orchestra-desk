# ADR-0004: Získavanie závislostí – Qt z oficiálnych binárok, ostatné cez vcpkg

- Stav: prijaté
- Dátum: 2026-12-07

## Kontext

Zadanie predpisuje vcpkg v manifest režime. Build Qt 6 cez vcpkg trvá v CI na každej platforme hodiny
a vcpkg port Qt linkuje predvolene podľa tripletu (na Linuxe staticky), čo komplikuje dodržanie LGPLv3.

## Rozhodnutie

- **Qt 6** (pinned 6.8 LTS) sa v CI inštaluje z oficiálnych binárnych balíkov (`jurplel/install-qt-action`),
  lokálne z Qt online installera alebo systémového balíka. Linkuje sa dynamicky.
- **Všetky ostatné závislosti** (spdlog, fmt, nlohmann-json, GoogleTest, neskôr SQLite, yaml-cpp, md4c,
  OpenSSL, libzip, libgit2, QtKeychain, …) idú cez `vcpkg.json` s pinned `builtin-baseline`.
- Minimálna verzia Qt je cache premenná `OD_QT_MIN_VERSION` (predvolene 6.5). Nižšia hodnota je povolená iba
  na lokálne experimenty, nie v CI.

## Dôsledky

- CI používa `install-qt-action`, ktorý interne beží na Pythone (aqtinstall). Ide iba o nástroj CI runnera,
  nie o súčasť aplikácie ani repozitára, takže to neporušuje non-goals.
- Reprodukovateľnosť zabezpečuje pinned vcpkg commit (rovnaký v `vcpkg.json` aj v `ci.yml`) a pinned Qt.
