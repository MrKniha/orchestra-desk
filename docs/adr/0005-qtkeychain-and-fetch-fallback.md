# ADR-0005: QtKeychain cez FetchContent, záložný fetch pre json-schema-validator

- Stav: prijaté
- Dátum: 2026-12-07

## Kontext

Podľa ADR-0004 berieme Qt z oficiálnych binárok. vcpkg port `qtkeychain-qt6` závisí od vcpkg portu `qtbase`,
takže by v CI kompiloval celé Qt zo zdrojákov a miešal dve inštalácie Qt v jednom procese.
`json-schema-validator` vo vcpkg je, ale v systémových balíkoch distribúcií často chýba.

## Rozhodnutie

`cmake/OdThirdParty.cmake` používa `FetchContent_Declare(... FIND_PACKAGE_ARGS ...)`:

1. najprv `find_package()` (vcpkg, systémový balík, napr. `qtkeychain-qt6-dev`),
2. až keď balík nie je, stiahne pinned tag zo zdroja a zostaví ho proti už nájdenému Qt.

| Knižnica | Zdroj v CI | Pinned tag | Licencia |
|---|---|---|---|
| json-schema-validator | vcpkg (`json-schema-validator`) | 2.3.0 (fallback) | MIT |
| QtKeychain | FetchContent (statická knižnica) | 0.15.0 | BSD-3-Clause |

Na Linuxe QtKeychain používa libsecret (Secret Service), inak KWallet cez D-Bus.

## Dôsledky

- Build potrebuje sieť pri prvom konfigurovaní, ak balík nie je v systéme. Tagy sú pinned.
- `KeychainSecretStore` sa v CI netestuje proti reálnemu keychainu (žiadny daemon); testy používajú `InMemorySecretStore`.
  Reálny keychain je v manuálnom test pláne.
