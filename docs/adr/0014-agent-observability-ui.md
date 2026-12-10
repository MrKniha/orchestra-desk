# ADR-0014: Agentské UI a stavy maskota

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec 5.7, 5.9 a 15: používateľ musí vidieť agentov projektu v zozname aj v grafe, úlohy na boarde, detail agenta
s úplným promptom, ovládať pause/resume/cancel/retry/kill, prezrieť handoff a filtrovať timeline per agent alebo
úlohu. Maskot má mať všetky stavy s animáciami a plynulými prechodmi. Akceptácia 33 a 34 chce maskota vo všetkých
miestach a snapshot testy pre všetky stavy.

## Rozhodnutie

- **Graf vlastným `QPainter`-om** (`AgentGraphView`), nie `QGraphicsView`. Uzlov je málo (desiatky), vlastný widget
  je jednoduchší, testovateľný (`nodeCenter`, `agentAt`) a kreslí uzol orchestrátora malým maskotom. Zoom kolieskom
  okolo kurzora, posun ťahaním, „0“ alebo dvojklik do prázdna = prispôsobiť.
- **Rozloženie** `layeredLayout`: zjednodušený Sugiyama. Spätné hrany DFS sa ignorujú (cyklus nezasekne layout),
  vrstva = najdlhšia cesta od koreňov cez hrany spawn/handoff, poradie vo vrstve podľa barycentra rodičov (jeden
  prechod). Hrany správ sa kreslia čiarkovane a vrstvy nemenia.
- **UI nezávisí od app vrstvy.** `ui/agents` má vlastné dátové štruktúry (`AgentInfo`, `TaskInfo`, `GraphEdge`);
  `ShellAgents.cpp` ich plní z `AgentManager`. Zmeny agentov, úloh a správ sa zlučujú časovačom (100 ms) do jedného
  obnovenia, trvania tikajú raz za sekundu, len keď agenti bežia.
- **Detail agenta** ukazuje presne to, čo model dostal: `AgentManager::systemPromptFor` (bezpečnostné pravidlá,
  vyrenderovaný handoff, inštrukcie projektu) a posledný task message. Efektívne oprávnenia: explicitné z handoffu
  a zdedené obmedzenie politikou projektu (prienik, ADR-0013). História stavov sa drží v pamäti a pri otvorení
  projektu sa načíta z `agent_state_history`.
- **Inšpekcia handoffu**: read-only dialóg s textom, diffom voči `handoffTemplate()` (rovnaký render s
  placeholdermi, takže vynikne len to, čo agent vyplnil) a JSON-om.
- **Spustiť znova** otvorí editor vstupu (JSON, OK len pre platný JSON); zmenený vstup ide ako `revisedInput`
  do `retryTask`. Všetky ovládacie akcie idú pod menom `user` a `AgentManager` ich zapisuje do auditu.
- **Maskot.** `mascotStateFor` zjednocuje stav aplikácie s prioritou offline > čaká na povolenie > chyba >
  pracuje (nástroje alebo agenti) > premýšľa (stream) > počúva (písanie) > úspech > idle. `MascotAnimator`
  animuje každý stav podľa spec 15.2, prechody interpoluje 200 ms (čísla lineárne, tvar očí a bublina v polovici),
  úspech sa po 1,5 s sám vráti do idle. Reduced motion = statické pózy. Maskot je aj v dialógu povolení (48 px)
  a v uzle orchestrátora.
- **Snapshot testy maskota** sú štrukturálne, nie porovnanie s uloženými PNG: deterministický render, každý stav
  sa viditeľne líši od každého iného v light aj dark téme a má svoje znaky (červený hrot anténky pri chybe, nižšia
  sýtosť offline, bublina pri povolení). Pixelové PNG by sa líšili medzi platformami kvôli antialiasingu a fontom.

## Dôsledky

- Žiadna nová závislosť.
- Graf so stovkami uzlov by potreboval virtualizáciu a lepší layout; pre limity projektu (spec 9.6) netreba.
