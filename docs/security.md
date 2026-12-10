# Bezpečnostný model (STRIDE)

Stav k M12 (v1.0). Rozhodnutia sú v [ADR-0008](adr/0008-permissions-and-audit.md) (povolenia, audit, prompt
injection), [ADR-0009](adr/0009-sandbox.md) (sandbox), [ADR-0010](adr/0010-mcp-client.md) (MCP),
[ADR-0011](adr/0011-skills.md) (skills), [ADR-0012](adr/0012-projects.md) (projekty, export),
[ADR-0013](adr/0013-multi-agent.md) (multi-agent) a [ADR-0016](adr/0016-updater-and-openssl.md) (updater).
Overenie každého bodu testom je v [acceptance.md](acceptance.md).

## Aktíva

- Súbory používateľa a jeho workspace, API kľúče a tajomstvá MCP serverov v OS keychaine, obsah konverzácií
  v `app.db` a `project.db`, artefakty, audit log, počítač používateľa (procesy, sieť), integrita samotnej
  aplikácie (aktualizácie).

## Hranice dôvery

1. Používateľ a aplikácia (dôveryhodné inštrukcie).
2. Model providera (generuje volania nástrojov, nedôveryhodný návrh akcie).
3. Výstupy nástrojov: súbory, procesy, web, MCP servery a správy iných agentov (nedôveryhodné dáta).
4. Spustené procesy: nástroje, skripty skills a stdio MCP servery (bežia v sandboxe).
5. Obsah zvonku: importované skills a projekty (`.odproj`), konfigurácia Claude Desktop.
6. Server s aktualizáciami a sieť medzi ním a aplikáciou.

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
| **S**poofing | MCP server po schválení zmení popis nástroja („rug pull“) | Odtlačok mena, popisu a schémy nástroja; zmena vyžaduje nové schválenie; `untrusted` server sa pýta pri každom volaní |
| **T**ampering | Skill sa zmení na disku mimo aplikácie | SHA-256 všetkých súborov pri inštalácii, pri štarte kontrola, zmenený skill sa vypne a čaká na schválenie; symlinky a binárky odmietnuté |
| **T**ampering | Zip-slip alebo symlink v importovanom skille či projekte | Import rozbaľuje iba relatívne cesty bez `..`, odmietne symlinky, manifest `.odproj` s hashmi, po importe sú MCP a skills vypnuté |
| **T**ampering | Podvrhnutá aktualizácia alebo downgrade na zraniteľnú verziu | Manifest podpísaný Ed25519 (verejný kľúč v binárke), iba https, SHA-256 a veľkosť balíka, nikdy nižšia ani rovnaká verzia, inštalácia až po potvrdení |
| **I**nformation disclosure | Tajomstvo v exporte projektu alebo v logu | Redactor na logoch, eventoch a audite; export neobsahuje keychain ani premenné; MCP tajomstvá iba ako `${secret:MENO}` |
| **I**nformation disclosure | Obsah reasoning/thinking blokov | Adaptéry ho zahodia pri dekódovaní, do UI ani DB ide iba neutrálna udalosť „Model reasoned“ |
| **E**levation of privilege | Agent rozšíri oprávnenia spawnom subagenta alebo handoffom | Oprávnenia subagenta sú prienikom s rodičom a politikou projektu; rozšírenie cez handoff vyžaduje náhľad a súhlas; správa agenta je nedôveryhodná a nastaví taint |
| **D**enial of service | Agenti minú tokeny, čas alebo spustia príliš veľa práce | Limity projektu (agenti, paralelizmus, tokeny, čas, volania za minútu); prekročenie = `blocked` a eskalácia, kill switch do 1 s |

## Prompt injection

1. Inštrukcie (systémový prompt, používateľ) sú oddelené od dát (výsledky nástrojov v `<tool_output>`).
2. Pevná bezpečnostná sekcia v systémovom prompte, keď sú ponúknuté nástroje.
3. Taint: nedôveryhodný výstup (proces, web) označí konverzáciu; odvtedy sú rizikové akcie vždy `ask`
   a dialóg ukáže varovanie.
4. Heuristický detektor pridá do timeline varovanie. Je to signál, nie záruka.

## Kill switch

Tlačidlo v stavovom riadku, Ctrl+Shift+K alebo menu: zastaví generovanie, zruší HTTP streamy, ukončí procesy
nástrojov (celý strom), zamietne čakajúce žiadosti o povolenie a zapíše udalosť `kill_switch` aj audit záznam.

## Updater

1. `fetchManifest` stiahne obálku `{payload, signature}` (max. 256 KiB, iba https alebo localhost).
2. `openEnvelope` overí Ed25519 podpis voči kľúču zakompilovanému v builde (`OD_UPDATE_PUBLIC_KEY`). Bez kľúča
   sa aktualizácie vôbec nekontrolujú.
3. `parseManifest` odmietne čokoľvek iné než https URL, 64-znakový SHA-256, známy kanál a platné verzie.
4. `decide` ponúkne iba vyššiu verziu z povoleného kanála; beta sa nikdy neponúkne na kanáli stable.
5. Balík sa stiahne do `.part`, overí sa veľkosť a SHA-256 a až potom sa premenuje. Inštalácia sa spustí až po
   potvrdení a nie, kým bežia agenti.

Privátny kľúč existuje iba v CI secret `OD_UPDATE_PRIVATE_KEY`. Jeho únik znamená vydať novú verziu s novým
verejným kľúčom; staré inštalácie treba aktualizovať ručne.

## Známe obmedzenia (v1.0)

- Taint a jednorazové udelenia sú v pamäti a po reštarte sa zabudnú (zámerne).
- Detektor injection je zoznam vzorov: signál pre používateľa, nie záruka. Ochranu dávajú povolenia a taint.
- macOS sandbox používa `sandbox-exec`, ktorý Apple označil ako zastaraný (predpoklad 8 v zadaní).
- Dáta na disku nie sú šifrované nad rámec OS (predpoklad 10); tajomstvá sú iba v keychaine.
- Na Linuxe bez funkčného `bwrap` sa programy, skripty a stdio MCP servery nespustia.
