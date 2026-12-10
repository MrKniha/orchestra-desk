# ADR-0010: MCP klient

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec kapitola 8 žiada MCP klienta (JSON-RPC 2.0) so stdio, Streamable HTTP a starým HTTP+SSE transportom,
vyjednaním verzie protokolu, katalógom nástrojov, zdrojov a promptov, reconnectom a s bezpečnosťou na úrovni
built-in nástrojov. MCP server je cudzí kód a cudzí text: jeho popisy nástrojov aj výsledky môžu obsahovať
prompt injection a popis sa môže po schválení zmeniť („rug pull“).

## Rozhodnutie

- Vlastná implementácia v C++ (`core/mcp`), bez SDK: `JsonRpc` (parsovanie rámcov a dávok, nikdy nehádže),
  `McpConnection` (životný cyklus, žiadosti s časovým limitom a `notifications/cancelled`, stránkovaný katalóg,
  `list_changed`, `ping`, `roots/list`, rate limit, reconnect s exponenciálnym backoffom a circuit breakerom).
  Spojenie žije na GUI vlákne; transporty doručujú správy tam (HTTP cez `Inbox`).
- Podporované verzie protokolu: `2025-06-18` a `2025-03-26`. Iná verzia od servera ukončí spojenie so zrozumiteľnou
  chybou a bez reconnect slučky.
- Transporty (`infra/mcp`): stdio spúšťa server v platformovom sandboxe (ADR-0009) s workspace ako pracovným
  priečinkom, sieť iba ak ju server má povolenú; Streamable HTTP drží `Mcp-Session-Id`, posiela
  `MCP-Protocol-Version`, číta JSON aj SSE odpovede a voliteľný GET stream s `Last-Event-ID`; legacy SSE overí,
  že ohlásený endpoint je na rovnakom origine. Plain http iba na localhost.
- Nástroje MCP idú cez ten istý `ToolExecutor` ako built-in (`McpToolAdapter`): meno pre model
  `mcp__<server>__<nástroj>`, pravidlá sa viažu na `mcp:<server>:<nástroj>`. Popis dostane model s označením
  „untrusted“, výsledky sú vždy nedôveryhodné (taint).
- Dôvera: nedôveryhodný server (predvolené) sa pýta pri každom volaní, udelenie „pre úlohu“ ani pravidlo allow to
  neobídu (`PreparedCall::alwaysAsk`). Anotácie (`readOnlyHint`, `destructiveHint`) znižujú riziko iba pri
  dôveryhodnom serveri.
- Rug pull: odtlačok SHA-256 z mena, popisu, schémy a anotácií. Pri prvom pripojení sa uloží ako schválený
  (`<dáta>/mcp/approved.json`), pretože používateľ server práve pridal a videl presný príkaz. Zmena odtlačku
  zobrazí varovanie v paneli MCP a nástroj sa pýta pri každom volaní, kým používateľ zmenu neschváli.
- Sampling a elicitation server nedostane (`MethodNotFound`), kým ich spec nepovolí.
- Tajomstvá v `env` a `headers` sa zapisujú ako `${secret:MENO}` a čítajú z keychainu až pri pripojení;
  do UI ani logov sa nedostanú. Import z Claude Desktop (`mcpServers`) pridá servery ako nedôveryhodné.

## Dôsledky

- Žiadna závislosť navyše; mock servery v testoch (stdio proces bez Qt a HTTP v procese) pokrývajú protokol.
- Volanie nástroja blokuje pool vlákno executora, kým príde odpoveď; zrušenie (kill switch) pošle
  `notifications/cancelled` a vlákno uvoľní najneskôr do 2 s.
- Zmena zoznamu serverov zatiaľ znovu pripojí všetky servery (jednoduché, pri desiatkach serverov treba diff).
