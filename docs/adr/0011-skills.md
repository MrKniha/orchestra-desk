# ADR-0011: Skills – formát, úložisko a import

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec kapitola 7: skill je priečinok so `SKILL.md` (YAML front matter + Markdown), voliteľne `scripts/`,
`references/` a `assets/`. Treba ho importovať z priečinka, ZIP-u a git URL, ukázať náhľad, držať viac verzií,
riešiť závislosti a dať ho agentom postupne (progressive disclosure). Skill je obsah tretej strany.

## Rozhodnutie

- **Front matter** parsuje `yaml-cpp` (schválený stack), každý skalár sa berie ako reťazec a celé front matter sa
  overí JSON schémou `resources/skills/skill.schema.json` (tá istá knižnica ako pre konfiguráciu). Chyby menujú pole
  a dôvod. Neznáme kľúče sú varovanie.
- **ZIP** číta `libzip` (bez voliteľných šifrovacích a kompresných backendov, iba deflate): ochrana proti zip-slip
  (absolútne cesty, `..`, písmená diskov), symlinky odmietnuté, limit veľkosti archívu, počtu položiek
  a rozbalenej veľkosti, kontrola skutočnej veľkosti voči hlavičke (zip bomb).
- **Git** používa nainštalovaný `git` namiesto libgit2: `clone --no-checkout --template=` (žiadne šablóny ani
  hooky), `core.hooksPath` na neexistujúci priečinok, `protocol.ext.allow=never`, `core.symlinks=false`,
  `core.fsmonitor=false`, bez submodulov, potom `checkout --detach <ref>` a uloží sa presný commit. Dôvod: libgit2
  s HTTPS a SSH ťahá OpenSSL a libssh2 na troch platformách, kým git CLI má používateľ už nastavené vrátane
  prihlasovania. Odchýlka od spec 3 je vedomá; ak git chýba, import z URL vráti zrozumiteľnú chybu.
- **Úložisko** `<dáta>/skills/<meno>/<verzia>/` a `index.json` (aktívna verzia, zapnutie, hash obsahu, pôvod,
  schválené skripty). Hash je SHA-256 nad zoradeným zoznamom (cesta, SHA-256 súboru). Pri štarte sa prepočíta;
  zmenený skill je nepoužiteľný, kým ho používateľ neschváli. Rovnaká verzia s iným obsahom je konflikt.
- **Progressive disclosure:** do systémového promptu ide len `name` a `description` zapnutých, nezmenených skills
  so splnenými závislosťami. Nástroje `skill.load`, `skill.read_file` (len v priečinku skillu, politika
  `readRoots` povolí čítanie, nič iné) a `skill.run_script`.
- **Skripty** bežia vždy v platformovom sandboxe (nikdy bez neho), vo workspace; zápis iba ak skill deklaruje
  `fs.write`, sieť iba ak deklaruje `network`, a vždy cez dialóg povolení. Priečinok skillu je v sandboxe len na
  čítanie. Prvé spustenie každého skriptu (cesta + hash) sa pýta s obsahom skriptu aj pri udelenom povolení.
- Cudzie skills (ZIP, git) sa v kontexte modelu označia ako tretia strana a ich výstup je nedôveryhodný (taint).

## Dôsledky

- Dve nové závislosti cez vcpkg (`yaml-cpp`, `libzip`), žiadna pre git.
- Zapnutie per projekt a per agent príde s projektmi (M7) a agentmi (M8); M6 má globálne zapnutie.
