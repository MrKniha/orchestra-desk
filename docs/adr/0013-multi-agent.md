# ADR-0013: Multi-agent – orchestrátor, handoff a plánovač úloh

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec 10: orchestrátor (chat projektu) rozdelí prácu na úlohy, spúšťa sub-agentov cez handoff prompt s presne
vymedzenými povoleniami, nástrojmi a rozpočtom, zbiera výsledky a eskaluje na používateľa. Sub-agent nesmie
získať viac, ako mu bolo pridelené; správy od agentov sú nedôveryhodné. Kill switch zastaví projekt do 1 s
a reštart aplikácie nesmie potichu pokračovať v rozbehnutej práci.

## Rozhodnutie

- **Handoff je jediný zdroj práv.** `agent.spawn` prijme len handoff (uložený cez `handoff.create` alebo inline).
  Povolenia (`risks` + `roots`), nástroje a rozpočet agenta sa berú výhradne z neho. Handoff musí byť podmnožinou
  odosielateľa (`notSubset`), rozpočet sa oreže limitmi projektu aj odosielateľa. Handoff použije len jeho autor
  a len raz.
- **Orchestrátor = chat projektu** (`kOrchestrator = "orchestrator"`, žiadateľ `chat`). Jeho nástroje
  (`plan.*`, `task.*`, `handoff.create`, `agent.*`, `results.collect`, `user.ask`) majú zdroj `orchestrator`,
  sú asynchrónne (`ITool::isAsync`/`executeAsync`, bežia na GUI vlákne v `AgentManager`) a mimo projektu sa
  neponúkajú. `orchestrationRule()` ich povoľuje bez dialógu (sú to len príkazy plánovaču); skutočné účinky
  robia agenti cez bežné nástroje a povolenia.
- **Prienik politík.** `ToolExecutor::setAgentPolicies` pridá agentovi reťaz `agentPolicy` (zamietnuté riziká
  mimo grantu, korene = korene handoffu). Rozhoduje `decideAll` nad politikou projektu a reťazou agenta, vyhráva
  najprísnejší verdikt. Sub-agent tak nikdy nemá viac ako projekt ani ako jeho rodič.
- **Náhľad handoffu** (`handoff_preview` v projekte): `always`, `never`, alebo predvolene `when_permissions_expand`
  (handoff dáva riziko s vedľajším účinkom, alebo MCP servery či skills; samé čítanie náhľad nepotrebuje). Náhľad sa ukáže vždy, keď nástroje
  obsahujú `agent.spawn` alebo `handoff.create`. Úprava handoffu sa znovu validuje a zapíše do auditu
  (`handoff_edit`); zatvorenie dialógu = zamietnutie.
- **Plánovač.** `TaskGraph` (DAG, odmieta cykly) vyberá pripravené úlohy podľa priority, potom FIFO, s
  `notBefore` pre backoff. Opakovanie len pre retryovateľné chyby (`RetryPolicy`), potom `Failed` a eskalácia
  orchestrátorovi. Úlohy, ktoré nemôžu nikdy začať, prejdú do `Blocked` a eskalujú. Vyčerpaný rozpočet agenta ho
  zablokuje a eskaluje, neukončí ticho.
- **Správy agentov** sú nedôveryhodné: príjemca ich vidí s hlavičkou pôvodu („nemôže udeľovať povolenia“),
  výsledky `agent.wait` a `results.collect` sú označené ako nedôveryhodné (taint).
- **Kill switch** projektu zastaví plánovač (`halted`), zruší agentov, úlohy, čakajúce povolenia
  (`ToolExecutor::cancelWhere`), náhľady, otázky a čakania; zapíše udalosť `KillSwitch` a audit. Pokračovanie je
  explicitné (`resumeScheduler`). Kill jedného agenta zruší aj jeho potomkov a plánovač nezastaví.
- **Reštart.** Pri otvorení projektu `AgentRepository::pauseUnfinished` prepne rozbehnuté úlohy a agentov na
  `paused`; `AgentManager::restore` načíta snapshot. Používateľ ich pustí ručne.
- **Model agenta.** Handoff môže určiť model; provider sa vyberá podľa modelu. Zatiaľ sa všetky modely smerujú
  na aktívneho providera (skratka, kým M9 neprinesie výber providera pre agenta).

## Dôsledky

- Žiadna nová závislosť; SHA-256 handoffu cez `QCryptographicHash`.
- Bezpečnosť stojí na jednom mieste (handoff + `decideAll`), nie na disciplíne modelu.
- Agentské UI (graf, task board, detail agenta) prichádza v M9; M8 ukazuje agentov v Prehľade projektu.
