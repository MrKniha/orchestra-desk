# ADR-0001: UI rámec – Qt 6 Widgets v čistom C++

- Stav: prijaté
- Dátum: 2026-12-07

## Kontext

Aplikácia musí byť natívna, multiplatformová (Windows, Linux, macOS), celá v C++ a bez JavaScriptovej vrstvy.
Potrebujeme prístupnosť, výkonné zoznamy pre dlhé histórie (100k+ udalostí) a vlastný rendering (chat bubliny,
timeline, agent graph, maskot).

## Rozhodnutie

Použijeme **Qt 6 Widgets** (≥ 6.5 LTS, cieľovo 6.8 LTS) pod LGPLv3 s dynamickým linkovaním.
Moduly: Core, Gui, Widgets, Network, Svg, Concurrent, Test (+ WebSockets).

Nepoužijeme QML/Qt Quick ani Qt WebEngine.

## Dôvody

- zrelý multiplatformový rámec s natívnym vzhľadom a prístupnosťou (`QAccessible`);
- UI aj logika ostávajú v C++, bez QML/JS;
- Model/View (`QAbstractItemModel`) s virtualizáciou pre timeline a históriu;
- `QPainter` stačí na vlastný rendering;
- integrované sieťovanie, TLS, procesy (`QProcess`) a vlákna.

## Zamietnuté alternatívy

- **Dear ImGui:** nemá natívne správanie textu ani prístupnosť.
- **wxWidgets:** slabší Model/View.
- **Slint:** menej zrelý ekosystém pre takúto zložitosť UI.
- **Electron / webové UI / QML:** zakázané zadaním (non-goals).

## Dôsledky

- CI kontroluje, že v repozitári nie sú `.js`, `.ts`, `.qml`, `.py` mimo `tests/fixtures/skills/` a `docs/`.
- Qt sa linkuje dynamicky kvôli LGPLv3; licencia je v `THIRD_PARTY_LICENSES.md`.
