# ADR-0018: Vykresľovanie odpovede po odsekoch s cache pixmáp

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Akceptačné kritérium 7 žiada latenciu event loopu počas streamingu < 16 ms v 99. percentile. Test
`streamingKeepsTheLoopResponsive` (400 odsekov Markdownu, delta každú ms) ukázal na 4-jadrovom stroji p99 ≈ 20 ms.
Pôvodný `MessageDelegate` pri každej delte znova vyrenderoval celú správu do jedného `QTextDocument`, čo rastie
s dĺžkou odpovede. Po rozdelení na odseky zostalo ~14 ms na snímku v `QTextDocumentLayout::draw`: Qt po layoute
uvoľní tvarovanie textu (HarfBuzz) a pri každom vykreslení ho počíta znova pre celú viditeľnú plochu.

## Rozhodnutie

- `markdownSegments` delí text na odseky na prázdnych riadkoch mimo blokov kódu, ktoré nasleduje neodsadený
  riadok (zoznamy a citácie zostanú celé). Každý odsek je samostatný `RenderedMarkdown` v cache podľa obsahu,
  takže delta prerenderuje iba posledný odsek.
- Viditeľné odseky sa kreslia z `QPixmapCache` (kľúč = kľúč odseku + device pixel ratio). Odsek vyšší ako
  4096 px (obrovský blok kódu) sa kreslí priamo s orezaním. Limit cache je aspoň 64 MB, aby sa celá obrazovka
  pri 2× škálovaní zmestila. Zmena témy cache vyprázdni.

## Dôsledky

- p99 latencia počas streamingu klesla z ~20 ms na ~3 ms (release, 4 jadrá).
- Text v pixmape má odtieňové (nie subpixelové) vyhladzovanie. Pri bežných DPI je rozdiel nepostrehnuteľný.
- Klik na odkaz a kopírovanie bloku kódu fungujú ďalej cez `anchorAt` a `codeBlock`, ktoré pracujú s dokumentmi,
  nie s pixmapami.
