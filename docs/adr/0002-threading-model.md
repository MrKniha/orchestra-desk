# ADR-0002: Threading model

- Stav: prijaté
- Dátum: 2026-12-07

## Kontext

GUI vlákno nesmie nikdy blokovať (žiadne synchrónne I/O, sieť, DB, procesy ani parsovanie veľkých dát).
Agenti bežia paralelne a kill switch musí všetko zastaviť do 1 s.

## Rozhodnutie

| Vlákno | Úloha | Komunikácia |
|---|---|---|
| GUI (hlavné) | iba widgety a view-modely | prijíma signály cez `Qt::QueuedConnection` |
| Sieťové | jeden `QNetworkAccessManager` na dedikovanom `QThread` | signály, `StreamHandle` |
| DB zápis | jedno vlákno so zápisovou frontou; dávky (50 ms alebo 100 eventov) | thread-safe fronta |
| DB čítanie | pool spojení (WAL umožňuje paralelné čítania) | `QFuture` / queued signál |
| Agenti | `AgentRuntime` ako stavový automat v `QThreadPool` | mailboxy, queued signály |
| Procesy | `QProcess` vlastnené vláknom agenta, sandbox podľa OS | signály |

Pravidlá:

1. Medzi vláknami iba signály/sloty s `Qt::QueuedConnection` alebo thread-safe fronty.
2. Žiadne globálne mutable singletony okrem `AppContext` (ten nie je prístupný staticky).
3. Každé čakanie (HTTP, MCP, proces) berie `CancellationToken` a musí reagovať do 500 ms.
4. V debug buildoch beží watchdog hlavného vlákna (M10), ktorý loguje blokovanie > 50 ms.

## Dôsledky

- Doménová logika v `core` je čo najviac čisto funkcionálna a testovateľná bez event loopu.
- Testy agentov a schedulera bežia aj pod TSan (preset `ci-tsan`).
