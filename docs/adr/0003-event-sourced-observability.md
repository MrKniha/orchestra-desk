# ADR-0003: Event-sourced observability

- Stav: prijaté
- Dátum: 2026-12-07

## Kontext

Každá akcia AI musí byť viditeľná (plán, tool cally, MCP JSON-RPC, diffy, chyby, čakanie na povolenie)
a zároveň auditovateľná. Skryté chain-of-thought sa nikdy nezobrazuje.

## Rozhodnutie

1. Každá akcia v systéme sa emituje ako `ActivityEvent` na `EventBus`.
2. `EventBus` event perzistuje append-only do tabuľky `events` (SQLite, WAL) cez DB zápisové vlákno
   a doručí ho odberateľom cez `Qt::QueuedConnection`.
3. Activity Timeline je `QAbstractItemModel` nad tabuľkou `events` s lazy načítaním po stránkach.
4. Audit log je samostatná append-only tabuľka `audit_log` so SHA-256 hash chainom (`prev_hash`, `hash`).
   Záznamy vznikajú z bezpečnostne relevantných eventov (tool cally, MCP, handoffy, povolenia, kill switch…).
5. ID eventov sú UUIDv7 (časovo zoradené). Čas je v μs, monotónny aj wall clock.
6. Obsah thinking/reasoning blokov sa do eventov nikdy nezapisuje. Povolená je iba neutrálna položka
   „Model uvažoval (n s)“ bez obsahu.
7. Všetky `input_json`/`output_json` prechádzajú redakciou tajomstiev pred perzistenciou.

## Dôsledky

- Timeline, audit, maskot aj stavový riadok sú len pohľady na jeden prúd udalostí.
- Zápis eventov je dávkový, aby nezaťažoval DB.
- Pri reštarte je stav agentov a úloh rekonštruovateľný z DB (nedokončené úlohy ako `paused`).
