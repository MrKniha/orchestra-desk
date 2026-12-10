# Changelog

Formát podľa [Keep a Changelog](https://keepachangelog.com/), verzie podľa [SemVer](https://semver.org/).

## [Unreleased]

### M12 – Akceptácia
- Mapa všetkých 34 akceptačných kritérií na testy a manuálny test plán (`docs/acceptance.md`).
- Používateľská príručka (`docs/user-guide.md`), bezpečnostný model doplnený o MCP, skills, projekty,
  multi-agent a updater (`docs/security.md`).
- Chat kreslí dlhé odpovede po odsekoch z cache pixmáp: p99 latencia event loopu počas streamingu 20 ms → 3 ms.
- Nové testy: `acceptance.Scenarios` (thinking sa nikdy nezobrazí ani neuloží), `idleMemory`,
  `streamingKeepsTheLoopResponsive`; CI job pokrytia `core/` ≥ 80 %.
- Opravy: manifest aktualizácie s poľom nesprávneho typu je chyba, nie pád (nájdené fuzzerom); `getenv` na MSVC;
  časové testy odolné voči pomalým CI runnerom. ADR-0018.

### M11 – Balenie, podpisovanie, aktualizácie
- CPack: MSI (WiX), DMG, `.deb` s pribaleným Qt, AppImage (linuxdeploy); `.desktop`, ikony v hicolor, AppStream.
- Podpisovanie Authenticode a codesign s hardened runtime pred zabalením, notarizácia DMG; bez secrets sa preskočí.
- Updater: podpísaný manifest (Ed25519, OpenSSL 3), kanály stable/beta, ochrana proti downgrade, SHA-256 balíka,
  inštalácia po potvrdení a nikdy počas behu agentov; nástroj `od-update-sign`, CI job `release`.
- Onboarding pri prvom spustení, záložky Všeobecné, Aktualizácie a O aplikácii v nastaveniach.
- Slovenský a anglický preklad UI (Qt Linguist), test `i18n.Complete`.
- Núdzový režim viditeľný v titulku okna; ikona aplikácie z maskota (`od-render-icons`).
- Fuzz cieľ `od_fuzz_update_manifest`. ADR-0016, ADR-0017.

### M10 – Výkon a robustnosť
- Watchdog GUI vlákna (`UiWatchdog`): zablokovanie > 50 ms so zásobníkom v logu; debug buildy, `OD_WATCHDOG=1`.
- Výkonnostné testy `perf.Budgets` (štart, projekt so 100k eventmi, scroll, fulltext v 10k konverzáciách,
  100k eventov cez EventBus) a záťažový test 8 agentov s pamäťou na agenta a kill switchom.
- Redactor: regex iba pri výskyte kľúčového slova; 100k eventov 10,8 s → 0,6 s.
- MCP konfigurácia: pole nesprávneho typu je chyba konfigurácie, nie výnimka (nájdené fuzzerom).
- Fuzz ciele `od_fuzz_mcp_config` a `od_fuzz_markdown`; nočný CI beh 10 min na cieľ. ADR-0015.

### M9 – Agentské UI
- Záložka Agenti: graf (vlastný `QPainter`, vrstvený layout, zoom, posun, klik otvorí detail) a zoznam agentov.
- Záložka Úlohy: Kanban podľa stavu alebo tabuľka, „blokované: N“, zrušenie a opätovné spustenie s úpravou vstupu.
- Detail agenta: systémový prompt a inštrukcie, nástroje, skills, MCP, efektívne oprávnenia so zdrojom, história
  stavov, spotreba voči rozpočtu, výstupy, chyby; pause, resume, cancel, retry, kill, inšpekcia handoffu.
- Inšpekcia handoffu s diffom voči šablóne (`handoffTemplate`).
- Timeline: rozsah celý projekt / agent / úloha, filtre plánov, handoffov, stavov agentov a MCP.
- Stavový riadok: agenti aktívni/limit a bežiace úlohy.
- Maskot: animácie všetkých stavov, plynulé prechody, `mascotStateFor`, maskot v dialógu povolení.
- `AgentManager`: história stavov, `systemPromptFor`, posledné inštrukcie a chyba agenta. ADR-0014.

### M8 – Multi-agent
- `core/agents`: stavový automat agenta, rozpočet, povolenia a `agentPolicy`, správy s pôvodom, `RetryPolicy`,
  `TaskGraph` (DAG, priorita, FIFO, backoff), `HandoffPrompt` (validácia, render, SHA-256) a `PreviewPolicy`.
- `AgentRepository`: agenti, história stavov, úlohy, handoffy, správy; reštart pozastaví nedokončenú prácu.
- `AgentManager`: orchestrátor v chate projektu, spawn len z handoffu, paralelné úlohy, retry a eskalácia,
  rozpočty, mailbox, kill switch projektu aj agenta.
- Async nástroje (`ITool::isAsync`), orchestrátorské nástroje `plan.*`, `task.*`, `handoff.create`, `agent.*`,
  `results.collect`, `user.ask`; `orchestrationRule()`.
- `ToolExecutor`: reťaz politík per agent (`decideAll`), `cancelWhere`, `IPermissionPrompter::cancel`.
- UI: `HandoffPreviewDialog`, `UserQuestionDialog`, kill/resume a agenti v Prehľade projektu.
- ADR-0013.

### M7 – Projekty
- `ProjectStore`: index projektov, priečinok projektu (`project.db`, `artifacts/`, `workspace/`, `skills/`,
  `backups/`, `exports/`), vlastnosti v `meta`, presun do koša.
- Schéma `project.db` (migrácia 4): agenti, úlohy, handoffy, správy agentov, artefakty s verziami a pôvodom,
  FTS artefaktov, granty, projektové skills a MCP servery.
- Otvorený projekt má vlastný writer a read pool; udalosti a audit sa smerujú podľa `projectId`.
- Chat v projekte: jeho databáza, workspace, politika (šablóna, pravidlá, pracovné priečinky, taint),
  inštrukcie, len jeho skills a MCP servery.
- Verzované artefakty: nemenné verzie so SHA-256, pôvod, diff, obnovenie; nástroj `artifact.save`.
- UI: sekcia Projekty v bočnom paneli, wizard (Ctrl+Shift+N), záložky projektu, Prehľad so schvaľovaním
  povolení z karty, Artefakty, Nastavenia projektu.
- Export/import `.odproj`: manifest s hashmi, bez tajomstiev, zip-slip ochrana, importované MCP servery a skills
  vypnuté a nedôveryhodné. Spoločný `infra/archive/Zip`.
- Fuzz cieľ `od_fuzz_odproj_manifest`, ADR-0012, `core::util::handoffFence` pre TSan.

### M6 – Skills
- Parser `SKILL.md` (yaml-cpp + JSON schéma) so zrozumiteľnými chybami, SemVer rozsahy, kontrola závislostí a cyklov.
- Import z priečinka, ZIP-u (libzip, zip-slip, limity) a git URL (git CLI bez hookov, pripnutý commit).
- Knižnica `<dáta>/skills`: verzie vedľa seba, prepínanie a rollback, zapnutie, detekcia zmien mimo aplikácie.
- Náhľad pred inštaláciou s varovaním pre cudzie skills; dialóg Skills v bočnom paneli.
- Nástroje `skill.load`, `skill.read_file`, `skill.run_script` (sandbox, prvé spustenie s obsahom skriptu),
  katalóg skills v systémovom prompte, udalosť `skill_used` a audit.
- Sandbox: `readOnlyPaths`; politika povolení: `readRoots`.
- Fuzz cieľ `od_fuzz_skillmd`, ADR-0011.

### M5 – MCP klient
- JSON-RPC 2.0 a `McpConnection`: vyjednanie verzie protokolu, stránkovaný katalóg nástrojov, zdrojov a promptov,
  `list_changed`, `ping`, `roots/list`, časové limity s `notifications/cancelled`, rate limit, reconnect
  s backoffom a circuit breakerom.
- Transporty stdio (v sandboxe), Streamable HTTP (session, SSE odpovede, GET stream) a legacy HTTP+SSE.
- MCP nástroje v spoločnom `ToolExecutor`-e: nedôveryhodné servery sa pýtajú vždy, zmena popisu nástroja
  (rug pull) vyžaduje nové schválenie, výsledky sú nedôveryhodné.
- `McpManager`: servery z `mcp.servers`, tajomstvá `${secret:MENO}` z keychainu, import Claude Desktop,
  prevádzka v Activity Timeline.
- Záložka MCP (servery, varovania, log s filtrom), dialóg pridania servera, „MCP x/y“ v stavovom riadku.
- Mock MCP servery (stdio, HTTP), integračné testy, fuzz cieľ `od_fuzz_jsonrpc`, ADR-0010.

### M4 – Nástroje, povolenia, audit, sandbox
- Built-in nástroje `fs.read`, `fs.list`, `fs.write`, `fs.delete`, `process.run`, `net.fetch` a `ToolExecutor`
  (prepare → povolenie → vykonanie na vlastnom vláknovom poole → udalosti a audit).
- `PermissionEngine` ako čistá funkcia: rozsahy, deny > ask > allow, udelenia, taint tracking, prienik politík.
  Pravidlá v `security.rules`, workspace v `security.workspace`.
- Dialóg povolení (`open()`, fronta s počítadlom, predvolene Zamietnuť, náhľad diffu, zoznamu súborov, príkazu a URL).
- Audit log `audit_log` (migrácia v3): append-only, SHA-256 hash reťaz, overenie, export JSONL.
- Sandbox: bubblewrap, sandbox-exec, AppContainer + Job Object; limity, kill celého stromu procesov.
- Slučka tool use v chate, výsledky obalené ako dáta, bezpečnostná sekcia systémového promptu,
  heuristický detektor prompt injection.
- Kill switch zastaví nástroje a čakajúce žiadosti a zapíše sa do auditu.
- Activity Timeline: stránkovanie, live, filtre, detail a farebný diff.
- ADR-0008, ADR-0009, `docs/security.md`.

### M3 – Model provideri a streaming
- `IModelProvider`, `StreamEvent`, `ProviderRegistry`; retry s exponenciálnym backoffom, jitterom a `Retry-After`,
  iba pred prvou doručenou udalosťou. Orezanie histórie na rozpočet kontextu.
- Sieťové vlákno s `QtHttpClient`, SSE (WHATWG) a NDJSON parsery, fuzz ciele pre libFuzzer (preset `ci-fuzz`, CI 60 s/cieľ).
- Adaptéry Anthropic Messages, OpenAI-kompatibilné API, Ollama a mock provider zo scenára JSON.
- Streamovanie odpovede do chatu, zastavenie (Esc, ■, kill switch), zrozumiteľné chyby, stavy maskota.
- Dialóg nastavení (Ctrl+,): provider, endpoint, model s načítaním zoznamu, API kľúč iba v OS keychaine, systémový prompt.
- Endpointy iba https (http iba loopback). Thinking obsah sa nikdy nezobrazuje ani neukladá.
- `od::core::util::Inbox` na odovzdávanie medzi vláknami, viditeľné pre TSan. ADR-0007.

### M2 – Hlavné okno a chat
- Konverzácie ako strom správ (vetvy pri úprave a regenerácii), migrácia `app.db` v2, FTS5 vyhľadávanie
  s ignorovaním diakritiky, read-only connection pool mimo GUI vlákna.
- Téma z design tokenov (svetlá/tmavá/systémová, terakotový akcent), kontrast overený testom (WCAG AA).
- Markdown cez md4c do `QTextDocument`: nadpisy, zoznamy, tabuľky, úlohy, citácie, zvýraznenie kódu,
  tlačidlo Kopírovať; bez surového HTML a bez načítania vzdialených obrázkov.
- Chat view s virtualizovaným delegátom, prepínač vetiev `‹ i/n ›`, tlačidlo „New ↓“, zlučovanie
  streamovaných zmien (16 ms).
- Vstupné pole (Enter odošle, Shift+Enter nový riadok, Esc zastaví, úprava správy), sidebar so skupinami
  podľa času, pripnutím, premenovaním, mazaním a vyhľadávaním (debounce 150 ms).
- Maskot Bystrík (QPainter): idle dýchanie, žmurkanie, redukovaný pohyb, pauza pri skrytí okna.
- Skratky Ctrl+N, Ctrl+., Ctrl+F, Ctrl+Shift+K.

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
