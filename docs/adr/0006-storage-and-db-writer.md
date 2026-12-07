# ADR-0006: Storage – SQLite wrapper, migrácie a DB zápisové vlákno

- Stav: prijaté
- Dátum: 2026-12-07

## Rozhodnutie

1. **Tenký RAII wrapper** nad SQLite C API (`Database`, `Statement`, `Transaction`), bez ORM.
   Každé spojenie: WAL, `synchronous=NORMAL`, `foreign_keys=ON`, busy timeout 5 s, `SQLITE_OPEN_NOMUTEX`
   (spojenie patrí jednému vláknu).
2. **Migrácie** sú zoznam `{version, name, sql}` so striktne rastúcou verziou. Každá beží vo vlastnej transakcii
   a zapíše sa do `schema_migrations`. Databáza novšia ako kód sa odmietne (žiadny tichý downgrade).
   Vydaná migrácia sa nikdy nemení, pridáva sa nová.
3. **DB zápisové vlákno** (`DbWriteQueue`): jediný zapisovateľ, fronta úloh `std::function<void(Database&)>`.
   Dávka sa commitne pri 100 úlohách alebo 50 ms od prvej úlohy (spec 12.2.5). Každá úloha beží v `SAVEPOINT`,
   takže zlyhanie jednej úlohy vráti späť iba ju. Spojenie sa otvára a migruje priamo na zápisovom vlákne,
   GUI vlákno sa DB nikdy nedotkne.
4. **Tabuľka `events` je append-only** vynútene triggermi (UPDATE/DELETE → ABORT). Zmena stavu akcie je nová udalosť
   s `parent_event_id`. `seq` (AUTOINCREMENT) je stabilný kurzor na stránkovanie timeline.
5. Čítania (timeline, história) idú cez `DbReadPool`: read-only spojenie na vlákno `QThreadPool`,
   výsledok sa vracia queued volaním do vlákna volajúceho.
6. Doplnok M2: migrácia schémy beží pri štarte synchrónne v `AppContext`, ešte pred spustením zápisového vlákna
   a read poolu, aby nikto nevidel napoly zmigrovanú databázu. Beží pred zobrazením okna, takže GUI neblokuje.

## Dôsledky

- `flush()` blokuje a smie sa volať iba mimo GUI vlákna (testy, ukončenie).
- Pri ukončení `AppContext` najprv zruší `EventBus`, potom `DbWriteQueue`, ktorý dopíše frontu.
