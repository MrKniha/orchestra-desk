# Orchestra Desk

Natívna desktopová aplikácia AI asistenta pre Windows, Linux a macOS v **C++20 a Qt 6 Widgets**.
Projekty, orchestrátor a subagenti, Skills, MCP klient, prísny bezpečnostný model a maskot **Bystrík**.

> Stav: **M12 – Akceptácia**, všetky milníky M0–M12 sú hotové. Návod pre používateľov je v
> [`docs/user-guide.md`](docs/user-guide.md). Plán milníkov je v [`docs/architecture.md`](docs/architecture.md),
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

Presety: `dev-debug`, `dev-asan`, `dev-tsan`, `release`, `ci-linux`, `ci-windows`, `ci-macos`, `ci-asan`, `ci-tsan`,
`ci-fuzz` (Clang, libFuzzer ciele pre SSE/NDJSON parsery a dekodéry providerov).

## Spustenie

```
orchestra-desk [--safe-mode] [--log-level trace|debug|info|warn|error] [--profile <meno>]
```

Logy (JSON, rotované 10 × 10 MB, tajomstvá redigované) sú v `AppDataLocation/logs`,
databáza `app.db` v `AppDataLocation`, konfigurácia `config.json` v `AppConfigLocation`
(schéma: [`resources/config/config.schema.json`](resources/config/config.schema.json)).
Každý kľúč sa dá prepísať premennou prostredia, napr. `ORCHESTRA_LOGGING__LEVEL=debug`,
`ORCHESTRA_LIMITS__MAX_AGENTS=4`. API kľúče sa nikdy neukladajú do configu, iba do OS keychainu.

## Provideri

V **Settings** (Ctrl+, alebo tlačidlo v sidebare) sa vyberá aktívny provider, endpoint, model a API kľúč:

| Provider | Predvolený endpoint | Kľúč |
|---|---|---|
| Anthropic | `https://api.anthropic.com` (model `claude-opus-5-5`) | áno |
| OpenAI-kompatibilný (OpenAI, LM Studio, vLLM…) | `https://api.openai.com/v1` | podľa servera |
| Ollama | `http://localhost:11434` | nie |
| Mock | bez siete, echo alebo scenár `providers.mock.scenario` | nie |

Endpoint musí byť `https`, `http` je povolené iba pre localhost. Kľúč ide iba do OS keychainu.

## Nástroje a bezpečnosť

Chat môže čítať a meniť súbory vo workspace (`security.workspace`, predvolene `<dáta>/workspace`), spúšťať
programy v sandboxe a sťahovať https stránky. Všetko okrem čítania vo workspace sa pýta cez dialóg povolení;
Enter neschváli. Kill switch (Ctrl+Shift+K) zastaví všetko. Podrobnosti v [`docs/security.md`](docs/security.md).

Linux potrebuje `bubblewrap`; na Ubuntu 23.10+ aj povolené neprivilegované user namespaces
(`sysctl kernel.apparmor_restrict_unprivileged_userns=0` alebo AppArmor profil pre `bwrap`).

## MCP servery

Pravý panel → záložka **MCP**: pridať server (lokálny program cez stdio alebo vzdialený cez HTTP), import
konfigurácie Claude Desktop, stav, log JSON-RPC. Servery sú v `mcp.servers` v `config.json`; tajomstvá patria
do keychainu a v konfigurácii sa na ne odkazuje `${secret:MENO}`. Nedôveryhodný server sa pýta pri každom volaní
nástroja, zmena popisu nástroja vyžaduje nové schválenie. Podrobnosti v [ADR-0010](docs/adr/0010-mcp-client.md).

## Skills

Bočný panel → **Skills**: import z priečinka, ZIP-u alebo git URL, náhľad pred inštaláciou (obsah, súbory
s hashmi, oprávnenia, pôvod), verzie a rollback. Model vidí len mená a popisy zapnutých skills a celý návod si
načíta, keď ho potrebuje. Skripty skills bežia iba v sandboxe a prvé spustenie každého skriptu ukáže jeho obsah.
Import z git URL potrebuje nainštalovaný `git`. Podrobnosti v [ADR-0011](docs/adr/0011-skills.md).

## Projekty

Ctrl+Shift+N alebo „New project“: názov, priečinok a šablóna povolení. Projekt má vlastné chaty, workspace,
artefakty s verziami, skills, MCP servery, pravidlá, limity a audit log v priečinku s `project.db`
(predvolene `Documents/OrchestraDesk/Projects`, mení sa cez `projects.root`). Export do `.odproj` neobsahuje
tajomstvá; pri importe sú MCP servery a skills projektu vypnuté a nedôveryhodné, kým ich neschváliš.
Podrobnosti v [ADR-0012](docs/adr/0012-projects.md).

## Inštalácia a aktualizácie

Balíčky z CI (`Package …`) alebo z GitHub release: MSI (Windows), DMG (macOS), `.deb` a AppImage (Linux).
Lokálne: `cmake --preset release && cmake --build --preset release && (cd build/release && cpack)`.
Aktualizácie sa overujú Ed25519 podpisom a nikdy neponúknu nižšiu verziu (Nastavenia → Aktualizácie,
kanál stable/beta). Pri prvom spustení ťa privíta onboarding; jazyk (slovenčina/angličtina) zmeníš
v Nastaveniach → Všeobecné. Detaily: [`docs/milestones/M11.md`](docs/milestones/M11.md).

## Klávesové skratky

| Skratka | Akcia |
|---|---|
| Ctrl+N | nový chat |
| Ctrl+Shift+N | nový projekt |
| Ctrl+F | vyhľadávanie v histórii |
| Ctrl+. | skryť/zobraziť pravý panel |
| Ctrl+Shift+K | kill switch (zastaví aj všetky streamy) |
| Ctrl+, | nastavenia |
| Enter / Shift+Enter | odoslať / nový riadok |
| Esc | zastaviť generovanie |

## Dokumentácia

- [Používateľská príručka](docs/user-guide.md)
- [Akceptačné kritériá a manuálny test plán](docs/acceptance.md)
- [Architektúra](docs/architecture.md)
- [Bezpečnostný model](docs/security.md)
- [ADR](docs/adr/)
- [Milníky](docs/milestones/)
- [Licencie závislostí](THIRD_PARTY_LICENSES.md)
