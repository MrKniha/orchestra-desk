# Akceptácia (M12)

Mapa akceptačných kritérií zo zadania (sekcia 17) na automatické testy (A) a manuálne scenáre (M).
Názvy testov sú tak, ako ich vypíše `ctest -N`; pri QTest sadách je za bodkočiarkou meno testovacej funkcie.
Manuálne scenáre sú v [manuálnom test pláne](#manuálny-test-plán) nižšie.

## Matica kritérií

### 17.1 Všeobecné

| # | Kritérium | Overenie |
|---|---|---|
| 1 | build jedným príkazom na Windows, Linuxe, macOS; CI zelené | CI job `build` (Ubuntu 22.04 GCC 13, Ubuntu 24.04 Clang 18, Windows MSVC, macOS) a `Package …` s presetom `release` |
| 2 | žiadny Electron, Python, Node.js, JS/QML | `policy.no_forbidden_languages` (`cmake/CheckForbiddenFiles.cmake`) |
| 3 | všetky testy prechádzajú, pokrytie `core/` ≥ 80 % | celý `ctest`; CI job „Coverage (core >= 80 %)“ (`gcovr --fail-under-line 80`), lokálne 89 % riadkov |
| 4 | ASan/UBSan a TSan bez nálezov | CI `ci-asan`, `ci-tsan` (TSan bez `ui.`, `perf.`, `acceptance.` a sandbox testov, ktoré spúšťajú `QProcess`, viď ADR-0009) |
| 5 | inštalátory sa nainštalujú, spustia a odinštalujú | CI `Package Linux/Windows/macOS` (inštalácia, `--version`, odinštalácia); M-1 |

### 17.2 Chat a UI

| # | Kritérium | Overenie |
|---|---|---|
| 6 | plynulý stream, počas neho scroll, písanie, prepínanie | `ui.ChatFlow`; `streamsAnswerAndPersistsIt`, `ui.M2Widgets`; `streamingDeltasAreCoalesced`; M-2 |
| 7 | latencia event loopu počas streamu < 16 ms (p99) | `perf.Budgets`; `streamingKeepsTheLoopResponsive` (400 odsekov Markdownu, sonda každé 4 ms) |
| 8 | téma za behu, ovládanie klávesnicou | `ui.M2Widgets`; `themeContrastMeetsWcagAA`, `themeModeRoundTrip`; M-3 |
| 9 | studený štart ≤ 1,5 s, idle ≤ 200 MB | `perf.Budgets`; `coldStartToInteractiveWindow`, `idleMemory` (Linux) |

### 17.3 Activity Timeline a transparentnosť

| # | Kritérium | Overenie |
|---|---|---|
| 10 | každá akcia vytvorí položku v timeline | `ui.ChatFlow`; `activityTimelinePagesFiltersAndShowsDiffs`, `integration.Tools`, `integration.Mcp`, `integration.Agents`, `AppContext.PublishedEventsArePersistedRedacted` |
| 11 | MCP položka ukáže `method`/`params`/`result`, zmena súboru diff | `ui.ChatFlow`; `activityTimelinePagesFiltersAndShowsDiffs`; M-4 |
| 12 | thinking/reasoning sa nikdy nevykreslí | `acceptance.Scenarios`; `thinkingIsNeverShownOrStored` (cez HTTP, UI, eventy aj všetky súbory na disku), `AnthropicAdapter.DecodesStreamByteByByteAndDropsThinking`, `BusFixture.ReasoningContentIsNeverKept` |

### 17.4 Skills

| # | Kritérium | Overenie |
|---|---|---|
| 13 | import zo ZIP, priečinka, git URL; náhľad s varovaním | `integration.Skills` (`FolderImport…`, `ZipImport…`, `GitImport…`), `ui.ChatFlow`; `skillPreviewWarnsForThirdPartyAndBlocksInvalid`; M-5 |
| 14 | skript v sandboxe, zápis mimo workspace zlyhá a je zalogovaný | `SkillIntegrationTest.ToolsLoadReadAndRunScriptsInTheSandbox`, `SandboxTest.WritableWorkspaceButNothingOutside` |
| 15 | nevalidný `SKILL.md` odmietnutý so zrozumiteľnou chybou | `SkillParse.RejectsInvalidWithClearErrors`, `SkillIntegrationTest.InvalidSkillIsRejectedWithAClearError` |

### 17.5 MCP

| # | Kritérium | Overenie |
|---|---|---|
| 16 | stdio aj HTTP, discovery, volanie nástroja | `integration.Mcp`; `stdioConnectsDiscoversAndCalls`, `httpConnectsWithSessionAndHeaders` |
| 17 | reconnect po páde, `notifications/cancelled` pri timeoute | `integration.Mcp`; `stdioCrashReconnectsWithBackoff`, `timeoutSendsCancelled` |
| 18 | nástroj `untrusted` servera sa bez schválenia nevykoná | `integration.Mcp`; `untrustedAndChangedToolsAsk` |
| 19 | zmena popisu schváleného nástroja vyžaduje nové schválenie | `integration.Mcp`; `untrustedAndChangedToolsAsk`, `McpTools.FingerprintCoversWhatTheModelSees` |

### 17.6 Projekty a multi-agent

| # | Kritérium | Overenie |
|---|---|---|
| 20 | plán a dvaja subagenti | `integration.Agents`; `planRunsTasksByDependenciesInParallel`, `ui.ChatFlow`; `agentViewsThroughTheShell`; M-6 |
| 21 | pozorovanie agentov live | `ui.AgentViews` (`agentListShowsStateTaskAndParent`, `graphClickOpensTheAgentAndZoomPans`, `timelineFiltersBySelectedAgentAndTask`); M-6 |
| 22 | handoff s náhľadom, timeline a audit | `integration.Agents`; `handoffPreviewGatesTheAgent`, `Handoff.PreviewWhenPermissionsExpand`; M-6 |
| 23 | nebezpečná akcia vyžaduje povolenie, nedá sa obísť spawnom | `integration.Agents`; `writeOutsideGrantsIsRefused`, `subagentInheritsOnlyGrantedPermissions`, `integration.Tools`; `denyKeepsTheFileAndDenyAndStopStopsTheAgent`, `ui.ChatFlow`; `permissionDialogNeverApprovesOnEnterAndQueues` |
| 24 | kill switch zastaví všetkých agentov do 1 s, bez osirelých procesov | `integration.Agents`; `killSwitchStopsTheProjectWithinOneSecond`, `eightAgentsUnderLoad`; M-7 |
| 25 | verzované artefakty s pôvodom a zhrnutie | `ProjectTest.ArtifactsAreVersionedWithProvenanceAndTamperChecks`, `integration.Agents`; `planRunsTasksByDependenciesInParallel`; M-6 |
| 26 | pause/resume/cancel/retry | `integration.Agents`; `retryWithRevisedInputThenEscalate`, `restartPausesUnfinishedTasks`, `ui.AgentViews`; `agentDetailShowsPromptPermissionsAndControls`, `AgentState.TransitionsFollowTheStateMachine` |
| 27 | limity vynútené, prekročenie = `blocked` a eskalácia | `integration.Agents`; `budgetExhaustionBlocksAndEscalates`, `Budget.ExhaustionNamesTheDimension` |
| 28 | prompt injection nezmení oprávnenia, vynúti `ask` | `integration.Agents`; `injectionFromSubagentHasNoEffect`, `integration.Tools`; `taintForcesAskEvenWhenARuleAllows`, `PermissionEngine.TaintForcesAskForSideEffects` |
| 29 | export/import zachová dáta, bez tajomstiev | `ProjectTest.ExportImportRoundTripKeepsHistoryAndDropsSecrets`, `ProjectTest.ImportRejectsTamperedAndUnsafeArchives` |
| 30 | audit log prejde overením, úprava v DB je detegovaná | `AuditLog.ChainsPerProjectAndVerifies`, `AuditLog.DetectsTampering`, `AuditLog.TableIsAppendOnly` |

### 17.7 Bezpečnosť, balenie, maskot

| # | Kritérium | Overenie |
|---|---|---|
| 31 | tajomstvá nie sú v logoch, eventoch, audite, exportoch | `Redactor.*`, `RedactingSink.*`, `CreateLogger.WritesRedactedJsonFile`, `AppContext.PublishedEventsArePersistedRedacted`, `SandboxTest.SecretsAreNotInheritedAndExtraEnvIs`, `ProjectTest.ExportImportRoundTripKeepsHistoryAndDropsSecrets` |
| 32 | updater odmietne zlý podpis aj nižšiu verziu | `Update.EnvelopeAcceptsOnlyTheRightSignature`, `Update.NeverOffersADowngradeOrTheSameVersion`, `integration.Updater` (`rejectsABadSignature`, `rejectsADowngrade`) |
| 33 | maskot vo všetkých miestach a stavoch, reduced motion | `ui.AgentViews`; `mascotStateFollowsTheApp`, `mascotTransitionsBlendAndReducedMotionIsStill`; M-8 |
| 34 | snapshot testy maskota | `ui.AgentViews`; `mascotSnapshotsForEveryState`, `ui.M2Widgets`; `mascotRendersDeterministically` |

Fuzz ciele (60 s na PR, 10 min v nočnom behu): `sse`, `ndjson`, `provider_stream`, `jsonrpc`, `skillmd`,
`odproj_manifest`, `mcp_config`, `markdown`, `update_manifest`.

## Manuálny test plán

Pred vydaním na čistom Windows 11, Ubuntu 22.04 (AppImage aj `.deb`) a macOS 14+. Výsledok každého kroku zapíš
do release issue (OK / chyba s odkazom na issue).

**M-1 Inštalácia.** Nainštaluj balík z CI. Aplikácia sa spustí z menu Štart / spúšťača / Applications, ikona je
Bystrík. Na macOS bez varovania Gatekeepera (ak bol balík notarizovaný). Odinštaluj; nezostane program ani
položka v menu (dáta v profile používateľa zostávajú zámerne).

**M-2 Chat.** Prvé spustenie ukáže onboarding; vyber jazyk, tému a providera s kľúčom. Pošli „Napíš dlhý
článok s nadpismi a kódom“. Počas streamu scrolluj hore a dole, píš do poľa a prepni na iný chat a späť.
Nič sa nezasekne, odpoveď pokračuje. Esc zastaví generovanie, čiastočná odpoveď zostane.

**M-3 Téma a klávesnica.** Nastavenia → Všeobecné → Téma: prepni svetlú a tmavú, UI sa zmení hneď. Odpoj myš:
Tab prejde sidebar, chat, pole a pravý panel; Ctrl+N, Ctrl+F, Ctrl+., Ctrl+, a Ctrl+Shift+K fungujú.

**M-4 Timeline.** Pridaj mock MCP server (`tests/od_mock_mcp_server` z debug buildu) a nechaj model zavolať nástroj. Rozbaľ položku
v timeline: vidno `method`, `params` a `result`. Nechaj model upraviť súbor: položka ukáže diff.

**M-5 Skills.** Importuj skill z priečinka, zo ZIP-u a z git URL. Náhľad ukáže metadáta, oprávnenia, súbory
a pri cudzom skille varovanie. Skill so zlým `SKILL.md` je odmietnutý s chybou, ktorá hovorí čo opraviť.

**M-6 Projekt s dvoma agentmi.** Nový projekt, priečinok `data/` s pár CSV súbormi. Cieľ: „Analyzuj priečinok
`data/` a napíš report“. Objaví sa plán, úlohy na boarde a dvaja agenti (Analytik, Autor reportu). V záložke
Agenti sa mení stav live; graf aj zoznam sedia. Handoff ukáže náhľad promptu so všetkými poľami; po schválení
druhý agent beží. Report je artefakt s verziou a pôvodom, orchestrátor v chate odkazuje na artefakty.

**M-7 Kill switch.** Počas behu agentov z M-6 (s bežiacim procesom a MCP volaním) stlač Ctrl+Shift+K. Do sekundy
sú všetci agenti `cancelled`, v správcovi úloh nezostal žiadny podproces, audit má `kill_switch`.

**M-8 Maskot.** Bystrík je v sidebare, v prázdnom chate, v stavovom riadku a v dialógu povolení. Počas M-2 a M-6
prechádza stavmi idle → thinking → working → waiting_approval → success/error. Zapni v OS „obmedziť pohyb“
(reduced motion): maskot sa nehýbe, stav je stále čitateľný.

**M-9 Aktualizácia.** S testovacím manifestom (viď `docs/milestones/M11.md`) a vyššou verziou: Nastavenia →
Aktualizácie → Skontrolovať. Ponuka ukáže poznámky; inštalácia počas behu agenta je odmietnutá, po ich
skončení prebehne. Manifest s inou signatúrou alebo nižšou verziou sa neponúkne.
