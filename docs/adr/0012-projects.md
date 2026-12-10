# ADR-0012: Projekty – úložisko, artefakty a export

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec 9.1 a 9.2: projekt má vlastné chaty, artefakty, skills, MCP servery, povolenia a audit log, uložené
v priečinku projektu s `project.db`. Artefakty sa verzujú s pôvodom. Projekt sa dá exportovať do `.odproj`
a importovať inde, bez tajomstiev, s kontrolou hashov a ochranou proti zip-slip.

## Rozhodnutie

- **Index a priečinok.** Globálny index `<dáta>/projects.json` mapuje id projektu na priečinok. Vlastnosti projektu
  (meno, popis, stav, inštrukcie, šablóna povolení, pravidlá, limity, zapnuté skills a MCP servery, pracovné
  priečinky) sú v tabuľke `meta` v `project.db`, takže priečinok je sebestačný. Predvolený koreň je
  `Documents/OrchestraDesk/Projects` (`projects.root` ho mení). S explicitným `--data-dir` sú projekty v ňom.
- **Schéma.** `project.db` používa tie isté migrácie 1–3 ako `app.db` (konverzácie, udalosti, audit), takže
  repozitáre fungujú nad oboma bez zmeny. Migrácia 4 pridáva agentov, históriu stavov, úlohy a závislosti,
  handoffy, správy agentov, artefakty s verziami a pôvodom, FTS index artefaktov, granty a projektové skills
  a MCP servery (tabuľky pre M8 sú pripravené už teraz).
- **Otvorený projekt** má vlastný `DbWriteQueue` a `DbReadPool` (`ProjectsManager`). Udalosti z `EventBus`
  a audit z `ToolExecutor`-a idú podľa `projectId` do `project.db` otvoreného projektu, inak do `app.db`.
  Reťaz auditu je teda per projekt v jeho databáze a exportuje sa s ním.
- **Chat v projekte.** Jeden `ChatController` prepína rozsah (`setScope`): databázu, `ToolContext` (workspace
  projektu, jeho priečinky, zálohy), filter nástrojov (len MCP servery projektu) a inštrukcie projektu za
  systémovým promptom. Katalóg skills a `skill.*` nástroje berú len skills zapnuté v projekte.
- **Politika projektu.** `ToolExecutor::setProjectPolicy`: korene = workspace projektu a jeho pracovné priečinky,
  pravidlá = globálne plus projektové v rozsahu `Project` (vyhrávajú), vlastné nastavenie taint. Šablóny wizardu:
  štandard (predvolené správanie), len na čítanie (zápis, mazanie, príkazy a externé akcie zamietnuté), pýtať sa
  na všetko.
- **Artefakty.** Súbor `artifacts/<id>/v<N>/<názov>`, riadok vo `artifact_versions` (SHA-256, autor, úloha,
  rodičovská verzia, poznámka) a riadky pôvodu. Verzie sú nemenné (trigger). Čítanie overí hash, zmenený súbor
  je chyba. Obnovenie staršej verzie vytvorí novú verziu. Model ukladá cez nástroj `artifact.save` (riziko zápis,
  dialóg ukáže diff voči aktuálnej verzii), mimo projektu sa nástroj neponúka.
- **Export `.odproj`** (ZIP cez libzip, `infra/archive/Zip`): `manifest.json` (formát, verzia schémy, id, hashe
  všetkých súborov), konzistentná kópia databázy cez `VACUUM INTO`, `artifacts/`, `skills/` a priečinky globálnych
  skills, ktoré projekt používa. Konfigurácie MCP serverov projektu idú do `project_mcp_servers` bez tajomstiev:
  hodnoty `env` a `headers` sa vyprázdnia, okrem odkazov `${secret:MENO}`, a z URL sa odstráni meno a heslo.
  `workspace/` a `backups/` sa neexportujú (pracovné súbory používateľa, môžu byť veľké alebo citlivé).
- **Import** rozbalí archív do staging priečinka (zip-slip, symlinky a limity ako pri skills), overí manifest,
  každý hash a že archív neobsahuje nič navyše. Projekt si ponechá id, lebo ho pokrýva hash reťaze auditu;
  import projektu, ktorý už existuje, preto zlyhá. Skills a MCP servery z importu sú vypnuté a nedôveryhodné,
  granty sa zahodia a pracovné priečinky (cesty iného počítača) sa vymažú. MCP server z importu sa pridá
  do aplikácie až keď ho používateľ zaškrtne v nastaveniach projektu, a to ako nedôveryhodný. Skill z importu
  ostane v `skills/` projektu a inštaluje sa bežným náhľadom v dialógu Skills.
- **Mazanie** presunie priečinok do koša OS (`QFile::moveToTrash`), kde kôš nie je, do `<koreň>/.trash`.
  Vyžaduje dve potvrdenia.

## Dôsledky

- Projekt sa dá zálohovať a presunúť ako priečinok; index sa dá obnoviť importom.
- Dve databázy znamenajú dva writer vlákna na otvorený projekt; projekty sa otvárajú lenivo a zatvárajú pri
  archivácii, mazaní a ukončení.
- Udalosti bez otvoreného projektu (napr. publikované po zatvorení) skončia v `app.db`, nie v projekte.
- `ThreadSanitizer` nevidí odovzdanie úlohy čakajúcemu vláknu `QThreadPool` (futex v nenainštrumentovanom Qt).
  `core::util::handoffFence()` (std::mutex) to robí viditeľným v `DbReadPool` a v pool úlohách shellu.
