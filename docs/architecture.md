# Orchestra Desk – architektúra

Stav: **M12 – akceptácia (v1.0)**. Dokument sa aktualizuje po každom milníku.

## 1. Prehľad

Orchestra Desk je natívna desktopová aplikácia AI asistenta v C++20 a Qt 6 Widgets.
Celé UI aj logika sú v C++ (žiadne QML, JS, webview ani Python, viď ADR-0001).

## 2. Vrstvy

```mermaid
flowchart TD
    ui["ui (Qt Widgets)<br/>MainWindow, Sidebar, ChatView, ActivityPanel, MascotWidget"]
    app["app (executable)<br/>main(), AppContext, bootstrap, view-modely"]
    core["core (static lib, bez Qt Widgets)<br/>chat, providers, skills, mcp, tools, permissions,<br/>audit, config, storage, projects, agents,<br/>orchestrator, scheduler, artifacts, bus, events"]
    infra["infra (static lib)<br/>db, net, process, sandbox, fs, keychain, updater, logging"]
    app --> ui
    app --> core
    app --> infra
    ui --> core
    infra --> core
```

Pravidlá závislostí:

- `core` závisí iba na štandardnej knižnici, Qt Core a čistých knižniciach (nlohmann/json, …). Nikdy nie na Qt Widgets.
- `infra` implementuje rozhrania z `core` (napr. `IModelProvider` cez Qt Network, `ISandbox` cez OS API).
- `ui` pozná iba `core` typy a view-modely. Nikdy nevolá `infra` priamo.
- `app` je jediné miesto, kde sa vrstvy skladajú (`AppContext`, dependency injection cez konštruktory).

## 3. Moduly

| Vrstva | Modul | Kľúčové typy | Milník |
|---|---|---|---|
| ui | okná, panely | `MainWindow`, `Sidebar`, `ChatView`, `ActivityPanel`, `AgentGraphView`, `TaskBoardView`, `AgentDetailPanel`, `SettingsDialog`, `PermissionDialog` | M2, M4, **M9** |
| ui | mascot | `MascotWidget`, `MascotAnimator`, `paintMascot` (M2), `mascotStateFor`, `mixPoses` (M9) | **M2**, **M9** |
| core | chat | `Message`, `ConversationSummary`, `SearchHit`, `toFtsQuery` | **M2** |
| core | providers | `IModelProvider`, `ModelRequest`, `StreamEvent`, `ProviderRegistry`, `RetryPolicy`, `fitToContext`, `MockProvider` | **M3** |
| core | skills | `Skill`, `SkillManifest`, `SkillRegistry`, `SkillValidator` | M6 |
| core | mcp | `McpServerConfig`, `McpConnection`, `IMcpTransport`, `JsonRpcSession` | M5 |
| core | tools | `ITool`, `ToolCall`, `ToolResult`, `ToolExecutor` | M4 |
| core | permissions | `PermissionPolicy`, `PermissionRequest`, `Grant`, `PermissionEngine` | M4 |
| core | audit | `AuditEntry`, `AuditLog`, `AuditVerifier` | M4 |
| core | config | `ConfigStore` (+ `config.schema.json`), `ISecretStore` | **M1** |
| core | storage | `Database`, `Migration`, `*Repository` | M1 |
| core / infra / app | projects | `ProjectInfo`, `ProjectStore` (export/import `.odproj`), `ProjectsManager` | **M7** |
| core / infra / app | agents | `AgentState`, `Budget`, `AgentPermissions`, `agentPolicy`, `AgentRepository`, `AgentManager` | **M8** |
| app | orchestrator | `registerOrchestratorTools`, `orchestrationRule`, plán v `meta` | **M8** |
| core | scheduler | `Task`, `TaskGraph`, `RetryPolicy` (plánovanie v `AgentManager`) | **M8** |
| infra | artifacts | `ArtifactRepository`, `ArtifactVersion`, nástroj `artifact.save` (app) | **M7** |
| core | bus | `AgentMessage`, `renderForRecipient`, `HandoffPrompt`, `PreviewPolicy` | **M8** |
| core | events | `EventBus`, `ActivityEvent` | **M1** |
| core | util | `IClock`, `UuidV7Generator`, `writeFileAtomic` (M1), `Inbox` (M3) | **M1**, **M3** |
| infra | db | `Database`, `Statement`, `Transaction`, `migrate`, `DbWriteQueue`, `DbReadPool`, `ActivityRepository`, `ConversationRepository` | **M1**, **M2** |
| ui | theme, markdown, chat | `ThemeManager`, `DesignTokens`, `renderMarkdown`, `ChatView`, `Composer`, `Sidebar` | **M2** |
| infra | net | `SseParser`, `NdjsonParser`, `IHttpClient`, `QtHttpClient` | **M3** |
| infra | providers | `ProtocolAdapter` (Anthropic, OpenAI, Ollama), `HttpModelProvider` | **M3** |
| infra | process, sandbox | `ISandbox`, `SandboxProfile`, `SandboxedProcess` | M4 |
| infra | keychain | `KeychainSecretStore` (QtKeychain) | **M1** |
| infra | updater | `UpdateChecker`, `UpdateManifest`, `SignatureVerifier` | M11 |
| infra | logging | `Log`, `Redactor`, `RedactingSink` | **M0** |

## 4. Rozloženie repozitára

```
include/od/<vrstva>/<modul>/*.hpp   verejné rozhrania
src/<vrstva>/<modul>/*.cpp          implementácia
src/app/                            main(), AppContext
tests/{unit,integration,ui,fuzz,security,fixtures,mock_mcp_server,mock_provider}
docs/{architecture.md, adr/, milestones/}
packaging/{windows,linux,macos}
```

## 5. Vlákna (ADR-0002)

```mermaid
flowchart LR
    GUI["GUI vlákno<br/>iba UI, nikdy neblokuje"]
    NET["Sieťové vlákno<br/>QNetworkAccessManager"]
    DBW["DB zápisové vlákno<br/>fronta, dávky 50 ms / 100 eventov"]
    DBR["DB čítania<br/>connection pool"]
    AG["Agenti<br/>QThreadPool, stavové automaty"]
    PR["Procesy<br/>QProcess + sandbox"]
    AG -- QueuedConnection --> GUI
    NET -- QueuedConnection --> AG
    AG -- fronta --> DBW
    GUI -- async dopyt --> DBR
    AG --> PR
```

## 6. Event-sourced observability (ADR-0003)

Každá akcia sa emituje ako `ActivityEvent` na `EventBus`. Bus ju (1) perzistuje append-only do SQLite,
(2) doručí odberateľom (Activity Timeline, maskot, stavový riadok) cez `Qt::QueuedConnection`.
Audit log je samostatná append-only tabuľka s SHA-256 hash chainom; záznamy vznikajú z vybraných eventov.

```mermaid
sequenceDiagram
    participant A as Agent / ToolExecutor / MCP
    participant B as EventBus
    participant D as DB writer
    participant U as UI (Timeline, Mascot)
    A->>B: publish(ActivityEvent)
    B->>D: enqueue (append-only)
    B-->>U: queued signal
```

## 7. Logging a tajomstvá (M0)

- `od::infra::Log::init()` nastaví spdlog s rotujúcim súborom (10 × 10 MB) v `AppDataLocation/logs` a konzolou.
- Každý sink je obalený `RedactingSink`, ktorý pred zápisom prepustí správu cez `Redactor`
  (API kľúče `sk-…`, `sk-ant-…`, `Authorization`/`Bearer`, `token`, `password`, `api_key`, `secret`).
- Technické logy sú oddelené od audit logu.

## 8. AppContext

`AppContext` je jediný zdokumentovaný „koreň“ objektového grafu. Vytvára sa v `main()` a vlastní služby
(logging, neskôr DB, EventBus, ProviderRegistry, …). Nie je to globálny singleton: služby dostávajú závislosti
cez konštruktory a `AppContext` sa nikde nečíta cez statický prístupový bod.

## 9. Storage a konfigurácia (M1, ADR-0006)

```mermaid
flowchart LR
    P["Producent (agent, tool, UI)"] -- publish --> EB["EventBus<br/>id UUIDv7, μs čas, redakcia"]
    EB -- sink: post(job) --> Q["DbWriteQueue<br/>1 vlákno, dávky 100 / 50 ms"]
    Q --> DB[("app.db (WAL)<br/>events append-only")]
    EB -- published (queued) --> UI["Timeline / maskot / stavový riadok"]
```

Konfigurácia: `defaults (embedded) < config.json < ORCHESTRA_* < CLI`; projekt (M7) má vlastné vlastnosti, pravidlá a limity v `project.db`. Každá vrstva sa validuje
proti `resources/config/config.schema.json`. Schéma aj defaulty sa pri builde vkladajú do binárky (`cmake/OdEmbed.cmake`).
Tajomstvá idú iba cez `ISecretStore` (OS keychain).

## 10. Hlavné okno a chat (M2)

```mermaid
flowchart LR
    MW["MainWindow<br/>Sidebar · ChatView · Composer"] -- signály --> CC["ChatController (app)"]
    CC -- post(job) --> W["DbWriteQueue"]
    CC -- read(query, done) --> R["DbReadPool<br/>read-only spojenia"]
    R -- queued invoke --> CC
    CC --> M["ChatModel / ConversationListModel"]
    M --> MW
```

- `Shell` (app) skladá `MainWindow`, `ThemeManager`, modely a `ChatController`; UI nepozná DB.
- Zápis je optimistický: model sa zmení hneď, DB zápis ide cez frontu. Čítanie, ktoré musí vidieť práve
  zapísané dáta, najprv na read vlákne zavolá `flush()` zápisovej fronty (nikdy nie na GUI vlákne).
- Konverzácia je strom: `messages.parent_id`, aktívna vetva sa číta rekurzívnym CTE, `‹ i/n ›` prepína súrodencov.
- Fulltext: FTS5 `unicode61 remove_diacritics 2` nad správami aj názvami, udržiavaný triggermi.
- Markdown: md4c → `QTextDocument` (bez HTML, bez externých zdrojov), dokumenty sa cacheujú v delegáte.
- Schéma sa migruje synchrónne pri štarte v `AppContext` ešte pred spustením zápisového vlákna (ADR-0006).

## 11. Provideri a streaming (M3, ADR-0007)

```mermaid
sequenceDiagram
    participant CC as ChatController (GUI)
    participant P as HttpModelProvider
    participant N as od-network (QtHttpClient)
    participant S as API
    CC->>P: stream(request, context, onEvent)
    P->>N: Inbox.post(startAttempt)
    N->>S: POST (SSE / NDJSON)
    S-->>N: chunky
    N->>N: parser + ProtocolAdapter dekodér
    N-->>CC: Inbox.post(StreamEvent[])
    CC->>CC: delta do ChatModel, MessageEnd → uložiť
```

- Protokol (`ProtocolAdapter`) je čistý: request, dekodér streamu, zoznam modelov. Doprava, retry, zrušenie
  a kľúč sú v `HttpModelProvider`.
- Retry iba pred prvou doručenou udalosťou; `cancel()` je okamžitý (atomický príznak sa kontroluje aj na cieľovom
  vlákne) a preruší HTTP spojenie.
- Odovzdávanie medzi vláknami ide cez `Inbox` (fronta pod `std::mutex`, inbox zanikne s cieľovým objektom),
  aby ho TSan videl aj s neinštrumentovaným Qt.
- `ProviderService` (app) číta a píše kľúče cez `ISecretStore`, nastavenia cez `ConfigStore`; `Shell` napája
  `SettingsDialog`, stop, kill switch a stavy maskota.
- Fuzzing: `ci-fuzz` preset (Clang, `-fsanitize=fuzzer-no-link,address,undefined`), ciele `od_fuzz_sse`,
  `od_fuzz_ndjson`, `od_fuzz_provider_stream`, korpus v `tests/fuzz/corpus/`.

## 12. Nástroje, povolenia a sandbox (M4, ADR-0008, ADR-0009)

```mermaid
sequenceDiagram
    participant CC as ChatController
    participant TE as ToolExecutor
    participant PE as PermissionEngine
    participant PD as PermissionDialog
    participant W as pool vlákno
    CC->>TE: run(call, context, tainted)
    TE->>W: tool.prepare (cieľ, náhľad)
    W-->>TE: PreparedCall
    TE->>PE: decide(policy, grants, request)
    alt ask
        TE->>PD: ask(prompt) cez open()
        PD-->>TE: odpoveď
    end
    TE->>W: tool.execute (sandbox pri process.run)
    W-->>TE: ToolResult
    TE-->>CC: výsledok, udalosti, audit
    CC->>CC: tool_result ako <tool_output> → ďalšie kolo modelu
```

- `core/permissions` (čistá logika), `core/audit` (hash reťaz), `core/tools` (ITool, registry, executor, cesty,
  diff, obal dát a detektor injection), `infra/sandbox` (platformové sandboxy), `infra/tools` (built-in nástroje),
  `infra/db/AuditRepository`.
- `AppContext` vlastní registry, sandboxy a executor; politiku skladá zo `security.*`. `Shell` napája
  `PermissionPrompter`, počítadlo žiadostí, kill switch (`AppContext::killSwitch`) a `ActivityModel`.
- `ActivityModel` (app) načítava udalosti po stránkach cez `DbReadPool` a pridáva živé z `EventBus`;
  `ActivityPanel` (ui) filtruje a zobrazuje detail.

## 13. MCP klient (M5, ADR-0010)

```mermaid
flowchart LR
    CFG[mcp.servers] --> MM[McpManager]
    MM --> C1[McpConnection]
    C1 --> T1[StdioTransport<br/>sandbox]
    C1 --> T2[HttpTransport<br/>Streamable HTTP]
    C1 --> T3[SseTransport<br/>legacy]
    MM -->|McpToolAdapter| REG[ToolRegistry]
    REG --> TE[ToolExecutor]
    C1 -->|McpTraffic| MM
    MM -->|mcp_* udalosti| BUS[EventBus]
    MM --> UI[McpPanel]
```

- `core/mcp`: `JsonRpc`, `McpConnection` (GUI vlákno), `McpToolAdapter` (vykonanie na pool vlákne čaká na
  odpoveď, ktorú spojenie doručí cez `Inbox`). `infra/mcp`: transporty. `app/McpManager`: konfigurácia,
  tajomstvá, schválené odtlačky (`<dáta>/mcp/approved.json`), log, udalosti. `ui/mcp/McpPanel`: záložka MCP.
- Adaptéry zostávajú v registri po celý beh aplikácie; keď server nie je pripojený, `offered()` je false a model
  nástroj nedostane.

## 14. Skills (M6, ADR-0011)

```mermaid
flowchart LR
    SRC[priečinok / ZIP / git] -->|stage*| ST[SkillStore<br/>.staging]
    ST -->|SkillPreviewDialog| INS[install]
    INS --> LIB[(skills/<meno>/<verzia><br/>index.json)]
    LIB --> CAT[skillCatalog<br/>systémový prompt]
    LIB --> T1[skill.load / skill.read_file]
    LIB --> T2[skill.run_script<br/>sandbox]
    T1 & T2 --> TE[ToolExecutor]
```

- `core/skills`: `parseSkillMd`, `SemVer`, `checkSkillDir` (súbory, hash, limity), `checkDependencies`.
- `infra/skills`: `SkillStore` (staging, import, inštalácia, verzie, overenie hashov), `SkillTools`.
- `app/Shell::openSkills` spúšťa operácie úložiska na pool vlákne a výsledok vracia cez `Inbox` dialógu;
  `ui/skills`: `SkillsDialog`, `SkillPreviewDialog`.

## 15. Projekty (M7, ADR-0012)

```mermaid
flowchart LR
    SB[Sidebar: Projekty] --> SH[Shell]
    SH -->|pool + Inbox| PM[ProjectsManager]
    PM --> PS[(ProjectStore<br/>projects.json)]
    PM --> SESS[ProjectSession<br/>DbWriteQueue + DbReadPool]
    SESS --> PDB[(project.db)]
    BUS[EventBus] -->|projectId| SESS
    TE[ToolExecutor audit] -->|projectId| SESS
    SH -->|setScope| CC[ChatController]
    CC --> SESS
    TE -->|setProjectPolicy| POL[politika projektu]
    AS[artifact.save] --> SESS
    PS -->|export / import| ODP[.odproj<br/>manifest + hashe]
```

- `core/projects`: `ProjectInfo` (meta), `slugify`, šablóny povolení, `stripSecrets`, `parseManifest`.
- `infra/projects/ProjectStore`: index, vytvorenie, úprava, kôš, export a import `.odproj`;
  `infra/db/ArtifactRepository`: verzie, pôvod, overenie hashu, obnovenie, FTS; `infra/archive/Zip`: rozbaľovanie
  so zip-slip ochranou (zdieľané so skills) a zápis ZIP.
- `app/ProjectsManager`: otvorené projekty, smerovanie udalostí a auditu, politika, filter nástrojov,
  `artifact.save`. `app/ShellProjects.cpp`: wizard, projektový pohľad, prehľad, artefakty, nastavenia, export
  a import. `ui/projects`: `NewProjectDialog`, `ProjectOverviewPage`, `ArtifactsPage`, `ProjectSettingsPage`.

## 16. Multi-agent (M8, ADR-0013)

```mermaid
flowchart LR
    CHAT[Chat projektu<br/>orchestrátor] -->|orchestrator:* nástroje| AM[AgentManager]
    AM --> TG[TaskGraph<br/>priorita, FIFO, backoff]
    AM -->|handoff.create / agent.spawn| HP[HandoffPrompt<br/>validácia, SHA-256]
    HP -->|náhľad podľa PreviewPolicy| DLG[HandoffPreviewDialog]
    AM -->|streamRound| PROV[provider modelu]
    AM -->|setAgentPolicies| TE[ToolExecutor<br/>decideAll: projekt ∩ agent]
    AM -->|správy s pôvodom| MB[Mailbox]
    AM -->|writer job| REPO[(AgentRepository<br/>project.db)]
    KILL[Kill switch] --> AM
    KILL -->|cancelWhere| TE
```

- `core/agents`: stavový automat, rozpočet, povolenia agenta a `agentPolicy`, správy, `RetryPolicy`,
  `TaskGraph`, `HandoffPrompt` a `PreviewPolicy`.
- `infra/db/AgentRepository`: agenti, história stavov, úlohy so závislosťami, handoffy, správy, `pauseUnfinished`.
- `app/AgentManager` (GUI vlákno): plán, úlohy, spawn, beh agentov (stream, nástroje, rozpočet), retry,
  eskalácia, kill switch, snapshot pri otvorení projektu. `app/OrchestratorTools.cpp`: async nástroje.
  `app/ShellAgents.cpp`: dialógy náhľadu a otázok, kill/resume v Prehľade. `ui/agents/AgentDialogs`.

## 17. Agentské UI (M9, ADR-0014)

```mermaid
flowchart LR
    AM[AgentManager] -->|agentChanged, taskChanged, messagePosted| T[časovač 100 ms]
    T --> R[Shell::refreshAgentViews]
    R -->|AgentInfo, GraphEdge| G[AgentGraphView<br/>layeredLayout]
    R --> L[AgentListModel]
    R -->|TaskInfo| B[TaskBoardView<br/>Kanban / tabuľka]
    R --> D[AgentDetailPanel]
    G & L -->|agentActivated| S[Shell::selectAgent]
    S --> D
    S -->|setSelection| A[ActivityPanel<br/>rozsah agent/úloha]
    D & B -->|pause, resume, cancel, retry, kill| AM
    APP[chat, nástroje, povolenia, agenti] -->|MascotInputs| M[mascotStateFor → MascotAnimator]
```

- `ui/agents/AgentViews`: graf, zoznam, board, detail, `HandoffInspectDialog`, `RetryTaskDialog`; nezávisí od app.
- `app/ShellAgents.cpp`: plnenie views z `AgentManager`, ovládanie pod menom `user`, výber agenta, stav maskota.
- `ui/mascot`: animácie všetkých stavov, prechody 200 ms, `mascotStateFor` s prioritami stavov.

## 18. Výkon a robustnosť (M10, ADR-0015)

- `app/UiWatchdog`: ping GUI event loopu z pomocného vlákna, zablokovanie > 50 ms sa zaloguje so zásobníkom.
  Vytvára ho `Shell`, keď `UiWatchdog::wanted()` (debug build alebo `OD_WATCHDOG=1`).
- `infra/logging/Redactor`: pravidlá majú kľúčové slová; regex beží len keď text niektoré obsahuje.
- `tests/perf/PerfTest.cpp` (`perf.Budgets`, label `perf`): rozpočty zo spec 12.1 × faktor pre CI a sanitizéry.
- Fuzz ciele: `sse`, `ndjson`, `provider_stream`, `jsonrpc`, `skillmd`, `odproj_manifest`, `mcp_config`,
  `markdown`; 60 s na PR, 10 min v nočnom behu.

## 19. Balenie, aktualizácie a lokalizácia (M11, ADR-0016, ADR-0017)

- `core/update`: SemVer, `parseManifest`, `decide` (downgrade ochrana, kanály, `required`, `.deb` iba upozornenie).
- `infra/updater`: Ed25519 cez OpenSSL 3, obálka `{payload, signature}`, `fetchManifest`, `downloadPackage`
  (veľkosť + SHA-256, `.part` → rename), `replaceFileAtomically` pre AppImage.
- `app/UpdateManager`: kontrola, stiahnutie a inštalácia na GUI vlákne, sieť na HTTP vlákne cez `Inbox`.
  `Shell` ho vytvára z configu (`updates.*`) a kľúča v builde, kontrola beží 5 s po zobrazení okna.
- `ui/AboutDialog`: `AboutWidget`, `OnboardingDialog`, `UpdateDialog`; `SettingsDialog` má záložky Všeobecné,
  Aktualizácie a O aplikácii.
- `app/Translations`: `.qm` z `i18n/*.ts` vložené do `:/i18n`, jazyk z `general.language` pri štarte.
- Balenie: `cmake/OdInstall.cmake` (CPack WIX/DragNDrop/DEB, `OD_BUNDLE_QT`), `packaging/` (ikony, `.desktop`,
  AppStream, `sign.cmake`, `make-appimage.sh`, `make-manifest.sh`), nástroje `od-update-sign` a `od-render-icons`.

## 20. Akceptácia (M12, ADR-0018)

- `ui/chat/ChatView`: `markdownSegments` a `MessageDelegate` s cache odsekov (`segments_`) a pixmáp
  (`QPixmapCache`); kreslia sa iba viditeľné odseky.
- `tests/acceptance` (`acceptance.Scenarios`): end-to-end scenáre cez skutočný HTTP stack a `Shell`, napr.
  thinking bloky z mock servera sa neobjavia v UI, v eventoch ani v žiadnom súbore na disku.
- `perf.Budgets` doplnený o `idleMemory` (Linux, RSS po štarte) a `streamingKeepsTheLoopResponsive` (p99
  oneskorenia 4 ms sondy počas streamu).
- CI job `coverage`: debug build s `--coverage`, `gcovr` s prahom 80 % riadkov pre `src/core` a `include/od/core`.
- Dokumentácia pre používateľov: [`user-guide.md`](user-guide.md); mapa akceptačných kritérií a manuálny test
  plán: [`acceptance.md`](acceptance.md); bezpečnostný model: [`security.md`](security.md).
