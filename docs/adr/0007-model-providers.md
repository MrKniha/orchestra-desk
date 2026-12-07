# ADR-0007: Model provideri, streaming a odovzdávanie medzi vláknami

- Stav: prijaté
- Dátum: 2026-12-07

## Kontext

Spec 6 požaduje jednotné rozhranie pre viacerých providerov (Anthropic, OpenAI-kompatibilné API, Ollama, mock),
streaming po tokenoch, zrušenie, retry a bezpečné narábanie s API kľúčmi. Sieť beží na vlastnom vlákne (ADR-0002).

## Rozhodnutie

1. **`IModelProvider` v `core`** (iba Qt Core): `stream(request, context, onEvent)` vráti handle, udalosti
   `StreamEvent` (MessageStart, TextDelta, ToolUseStart/Delta/End, Reasoning, Usage, MessageEnd, Error) chodia
   na vlákno objektu `context`. Kontrakt: po `cancel()`, po terminálnej udalosti (MessageEnd/Error) ani po zániku
   `context` už žiadny callback nepríde.
2. **Protokol oddelený od dopravy.** `ProtocolAdapter` (čistá funkcia: zostav request, dekóduj stream, zoznam
   modelov) + generický `HttpModelProvider`, ktorý rieši vlákno, retry, zrušenie a kľúč. Nový provider = nový adaptér.
   Parsery SSE (WHATWG) a NDJSON sú samostatné a fuzzované (libFuzzer, preset `ci-fuzz`).
3. **Retry iba pred prvou doručenou udalosťou.** Exponenciálny backoff s jitterom (4 pokusy, 0,5 s až 30 s),
   rešpektuje `Retry-After` (najviac 5 min). Opakuje sa pri sieťovej chybe, 408/409/429/529/5xx a pri chybách
   overloaded/rate_limit v streame. Keď už používateľ videl časť odpovede, chyba sa ohlási a neopakuje,
   aby sa text nezdvojil.
4. **Endpointy**: iba `https`, `http` len na loopback (lokálne Ollama/LM Studio). Lokálny endpoint nepotrebuje kľúč.
   Nastavenia nedovolia uložiť nebezpečný endpoint.
5. **API kľúče** sú iba v pamäti providera a v OS keychaine (`ISecretStore`), nikdy v configu ani v logu.
   Prázdne pole v nastaveniach kľúč nemení, „Forget key“ ho zmaže z keychainu.
6. **Anthropic**: `anthropic-version: 2026-10-21`, predvolený model `claude-opus-5-5`, `max_tokens` 64000,
   bez `temperature`/`top_p`/`top_k`, thinking ponechaný na predvolenom (adaptívnom) správaní. Obsah thinking
   blokov sa zahadzuje už v dekodéri, aplikácia dostane iba bezobsahovú udalosť Reasoning (pre maskota a timeline).
7. **Kontext**: história sa pred odoslaním oreže na rozpočet (`providers.contextBudgetTokens` mínus rezerva
   na výstup); vypúšťajú sa najstaršie správy a okno vždy začína správou používateľa. Odhad tokenov je heuristika
   (4 bajty na token).
8. **Odovzdávanie medzi vláknami cez `od::core::util::Inbox`.** Uzávery sa posielajú cez frontu chránenú
   `std::mutex` a Qt dostane iba `invokeMethod(box, "drain")`. Inbox je potomok cieľového objektu, takže žije
   na jeho vlákne a zanikne s ním; neodoslané uzávery sa zahodia. Dôvod: Qt v CI nie je inštrumentované pre
   ThreadSanitizer, takže pri `invokeMethod(obj, lambda)` TSan nevidí synchronizáciu a hlási falošné race.
   Cez `std::mutex` je hrana viditeľná a TSan ostáva užitočný aj pre sieťovú vrstvu.
   TSan beží s `ignore_noninstrumented_modules=1`, aby ignoroval prístupy priamo z neinštrumentovaných knižníc
   (Qt, glib).

## Dôsledky

- Tool use (ToolUse udalosti) sa dekóduje už teraz, slučka nástrojov príde v M4.
- Sieťové vlákno sa ukončí `quit()` + `wait()`; worker sa zruší na vlastnom vlákne po skončení event loopu.
- Kontext sa reže, nesumarizuje. Sumarizácia staršej histórie je samostatná úloha.
