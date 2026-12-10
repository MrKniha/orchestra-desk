# ADR-0015: Výkon a robustnosť – merania, watchdog, fuzz

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec 12 stanovuje výkonnostné ciele (štart, otvorenie projektu so 100k eventmi, fulltext v 10k konverzáciách,
plynulosť UI, réžia na agenta, kill switch) a techniky (watchdog hlavného vlákna, lazy loading, dávkové zápisy,
benchmarky a CI kontrola regresií). M10 chce záťažové testy (100k eventov, 8 agentov), čistý TSan a dlhé fuzz behy.

## Rozhodnutie

- **Merania ako testy, nie samostatný benchmark framework.** `perf.Budgets` (`tests/perf`) meria studený štart,
  otvorenie projektu so 100k eventmi, scroll timeline, fulltext v 10k konverzáciách a 100k eventov cez EventBus;
  `eightAgentsUnderLoad` (integration.Agents) 8 agentov × 3 úlohy, pamäť na agenta a kill switch s 8 bežiacimi
  agentmi. Každý test vypíše nameranú hodnotu (trend v CI logu) a padne pri prekročení rozpočtu. Google Benchmark
  by bola nová závislosť bez pridanej hodnoty pre tieto end-to-end merania.
- **Rozpočty** sú hodnoty zo spec 12.1 pre referenčný HW, násobené 3 na CI (premenná `CI`) a 5 pod sanitizérmi.
  Desaťnásobná regresia teda stále padne, ale pomalý zdieľaný runner nespôsobí falošný poplach. Pod TSan sa
  `perf.*` nespúšťa (rovnako ako UI testy).
- **Watchdog** (`UiWatchdog`): pomocné vlákno každých 20 ms pošle prázdne volanie do GUI event loopu; ak sa do
  50 ms nevykoná, zachytí zásobník GUI vlákna (Linux a macOS: `SIGUSR2` + `backtrace`, handler je predhriaty, aby
  nealokoval) a po uvoľnení zaloguje dĺžku zablokovania so zásobníkom. Zapnutý v debug buildoch, v release cez
  `OD_WATCHDOG=1`. Na Windows sa zásobník nezachytáva (iba dĺžka); `StackWalk64` cudzieho vlákna by vyžadoval
  DbgHelp a pozastavenie vlákna, čo pre diagnostiku nestojí za riziko.
- **Redactor**: záťažový test ukázal ~100 µs na event (100k eventov = 10,8 s na GUI vlákne), skoro všetko
  v `std::regex`. Každé pravidlo potrebuje doslovné kľúčové slovo (`authorization`, `token`, `sk-`, `AKIA`…),
  takže sa regex spúšťa iba vtedy, keď text obsahuje niektoré z nich (porovnanie bez ohľadu na veľkosť písmen).
  Výsledok je rovnaký, 100k eventov trvá 0,6 s. Ručný skener (pôvodný shortcut) netreba.
- **Fuzz**: nové ciele `od_fuzz_mcp_config` (konfigurácia MCP serverov a import z Claude Desktop) a
  `od_fuzz_markdown` (md4c → QTextDocument). Prvý odhalil, že pole nesprávneho typu (`"name": 5`) vyhodilo
  `json::type_error` z `parseServer` a `importClaudeDesktop`; teraz je to chyba konfigurácie, nie pád.
  PR beží 60 s na cieľ, nočný beh (`schedule`) 10 minút na cieľ.
- Indexy `(project_id, wall_time_us)`, `(agent_id, wall_time_us)`, `(task_id)`, WAL, pripravené statementy
  a dávkový writer (50 ms alebo 100 jobov) už existovali (M1); merania ukázali, že stačia.

## Dôsledky

- Žiadna nová závislosť.
- Studený štart sa meria v teste bez skutočného GPU a fontov systému; na koncovom HW treba overiť v M12.
