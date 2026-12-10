# Licencie závislostí

Aktualizuje sa s každou pridanou závislosťou.

| Závislosť | Použitie | Licencia | Linkovanie |
|---|---|---|---|
| Qt 6 (Core, Gui, Widgets, Test) | UI rámec | LGPL-3.0 | dynamické |
| spdlog | logging | MIT | statické |
| {fmt} | formátovanie | MIT | statické |
| nlohmann/json | JSON | MIT | header-only |
| SQLite 3 | databáza | Public Domain | statické/dynamické podľa platformy |
| json-schema-validator (pboettch) | validácia configu | MIT | statické |
| QtKeychain | OS keychain | BSD-3-Clause | statické |
| md4c | parsovanie Markdownu (CommonMark + GFM) | MIT | statické |
| yaml-cpp | YAML front matter v SKILL.md | MIT | statické |
| libzip (+ zlib) | ZIP import skills a `.odproj` | BSD-3-Clause (zlib: Zlib) | statické/dynamické podľa platformy |
| OpenSSL 3 (libcrypto) | Ed25519 podpisy update manifestov (ADR-0016) | Apache-2.0 | statické/dynamické podľa platformy |
| GoogleTest / GoogleMock | iba testy | BSD-3-Clause | statické (nedistribuuje sa) |

Nástroje iba pre CI (nedistribuujú sa s aplikáciou): WiX Toolset, linuxdeploy a linuxdeploy-plugin-qt.
