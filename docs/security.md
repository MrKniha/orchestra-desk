# Bezpečnostný model (STRIDE)

Stav k M4. Rozhodnutia sú v [ADR-0008](adr/0008-permissions-and-audit.md) (povolenia, audit, prompt injection)
a [ADR-0009](adr/0009-sandbox.md) (sandbox).

## Aktíva

- Súbory používateľa a jeho workspace, API kľúče v OS keychaine, obsah konverzácií v `app.db`,
  audit log, počítač používateľa (procesy, sieť).

## Hranice dôvery

1. Používateľ a aplikácia (dôveryhodné inštrukcie).
2. Model providera (generuje volania nástrojov, nedôveryhodný návrh akcie).
3. Výstupy nástrojov: súbory, procesy, web, neskôr MCP a správy agentov (nedôveryhodné dáta).
4. Spustené procesy (bežia v sandboxe).

## STRIDE

| Hrozba | Príklad | Opatrenie |
|---|---|---|
| **S**poofing | Webová stránka predstiera inštrukcie aplikácie alebo používateľa | Výstupy nástrojov sú obalené ako dáta s proveniencou, pevná bezpečnostná sekcia v systémovom prompte, vnorené značky sa zneškodnia |
| **T**ampering | Model prepíše súbor mimo workspace cez `..` alebo symlink | `resolveInside`: zákaz `..` a NUL, rozlíšenie symlinkov, kontrola koreňov; zápis atomicky, pred prepisom a mazaním záloha |
| **T**ampering | Úprava audit logu | Append-only triggery, SHA-256 hash reťaz per projekt, `verify` |
| **R**epudiation | „Toto som nepovolil“ | Audit záznam pre každé rozhodnutie aj volanie (kto, čo, cieľ, rozhodnutie a jeho zdroj, výsledok) |
| **I**nformation disclosure | Exfiltrácia cez URL alebo proces | `net.fetch` iba https, bez presmerovaní, `ask` per doména, varovanie pri URL s dátami; proces bez siete a bez zdedených premenných; redakcia tajomstiev v udalostiach a audite |
| **D**enial of service | Fork bomba, nekonečná slučka, obrovský výstup | rlimits / Job Object, timeout, kill celého stromu, limit výstupu, limit 25 kôl nástrojov na odpoveď |
| **E**levation of privilege | Prompt injection prinúti model zmazať súbory | Povolenia (`ask` pre všetko okrem čítania vo workspace), taint vynúti `ask` aj pri pravidle `allow`, Enter neschváli, kill switch |

## Prompt injection

1. Inštrukcie (systémový prompt, používateľ) sú oddelené od dát (výsledky nástrojov v `<tool_output>`).
2. Pevná bezpečnostná sekcia v systémovom prompte, keď sú ponúknuté nástroje.
3. Taint: nedôveryhodný výstup (proces, web) označí konverzáciu; odvtedy sú rizikové akcie vždy `ask`
   a dialóg ukáže varovanie.
4. Heuristický detektor pridá do timeline varovanie. Je to signál, nie záruka.

## Kill switch

Tlačidlo v stavovom riadku, Ctrl+Shift+K alebo menu: zastaví generovanie, zruší HTTP streamy, ukončí procesy
nástrojov (celý strom), zamietne čakajúce žiadosti o povolenie a zapíše udalosť `kill_switch` aj audit záznam.

## Známe obmedzenia (M4)

- Taint a udelenia sú v pamäti; po reštarte sa zabudnú (udelenia zámerne).
- Pravidlá sa zatiaľ nastavujú iba v `config.json` (`security.rules`), UI príde s nastaveniami projektu.
- Detektor injection je jednoduchý zoznam vzorov.
