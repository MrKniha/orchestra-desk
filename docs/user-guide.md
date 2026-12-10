# Používateľská príručka Orchestra Desk

Orchestra Desk je desktopový AI asistent. Rozpráva sa s jazykovým modelom, ktorý si vyberieš, a na tvoju žiadosť
pracuje so súbormi, programami, MCP servermi a skills. Vo väčších úlohách rozdelí prácu medzi viac agentov.
Nič rizikové neurobí bez tvojho súhlasu a všetko, čo urobí, vidíš v časovej osi.

## 1. Inštalácia

| Systém | Balík | Poznámka |
|---|---|---|
| Windows 10 22H2+ / 11 | `orchestra-desk-<verzia>-Windows-AMD64.msi` | dvojklik, inštalácia pre používateľa |
| macOS 13+ | `orchestra-desk-<verzia>-Darwin-<arch>.dmg` | presuň aplikáciu do Applications |
| Ubuntu 22.04+ | `orchestra-desk_<verzia>_amd64.deb` | `sudo apt install ./orchestra-desk_*.deb` |
| iný Linux | `*.AppImage` | `chmod +x` a spusti |

Na Linuxe potrebuje sandbox balík `bubblewrap`. Na Ubuntu 23.10 a novšom aj povolené neprivilegované user
namespaces: `sudo sysctl kernel.apparmor_restrict_unprivileged_userns=0` (alebo AppArmor profil pre `bwrap`).

Odinštalovanie: Windows „Aplikácie“, macOS presun do koša, Linux `sudo apt remove orchestra-desk` alebo zmazanie
AppImage. Tvoje dáta (chaty, projekty, nastavenia) zostanú v profile, kým ich nezmažeš.

## 2. Prvé spustenie

Sprievodca sa spýta na:

1. **Jazyk** (slovenčina alebo angličtina) a **tému** (svetlá, tmavá, podľa systému).
2. **Poskytovateľa modelu**: Anthropic, OpenAI-kompatibilný server (OpenAI, LM Studio, vLLM…), Ollama (lokálny
   model, funguje offline) alebo Mock (na vyskúšanie bez siete).
3. **API kľúč**, ak ho poskytovateľ potrebuje. Kľúč sa uloží do kľúčenky systému (Windows Credential Manager,
   macOS Keychain, Secret Service na Linuxe), nikdy nie do súboru.
4. Krátke vysvetlenie, ako fungujú povolenia.

Všetko sa dá neskôr zmeniť v **Nastaveniach** (Ctrl+,).

## 3. Okno aplikácie

- **Ľavý panel**: chaty (pripnuté, potom podľa času), projekty, Skills, vyhľadávanie (Ctrl+F), nastavenia
  a maskot Bystrík, ktorý ukazuje, čo aplikácia práve robí.
- **Stred**: konverzácia a pole na písanie.
- **Pravý panel** (Ctrl+. ho skryje): časová os aktivity, MCP servery, v projekte aj agenti a úlohy.
- **Stavový riadok**: model, spotreba tokenov, tlačidlo **kill switch**.

## 4. Chat

- Enter odošle, Shift+Enter je nový riadok, Esc zastaví generovanie (čiastočná odpoveď zostane).
- Odpoveď sa zobrazuje priebežne ako Markdown so zvýraznením kódu. Ikona pri bloku kódu ho skopíruje.
- Svoju správu môžeš upraviť a poslať znova. Vznikne nová vetva; medzi vetvami sa prepína šípkami ‹ 1/2 ›.
- Dlhá konverzácia sa pred odoslaním skráti zo začiatku a aplikácia to v chate oznámi.
- Ak model „premýšľa“ (reasoning), vidíš iba neutrálnu položku „Model reasoned“ v časovej osi. Obsah úvah sa
  nezobrazuje ani neukladá.

## 5. Povolenia a bezpečnosť

Model navrhuje akcie, ty rozhoduješ.

- **Čítanie** súborov vo workspace je povolené. **Zápis, mazanie, spúšťanie programov a sieť** sa pýtajú.
- Dialóg povolenia ukáže presne čo sa stane: diff súboru, celý príkaz, doménu. Enter nič neschváli, treba
  kliknúť. Môžeš povoliť raz, pre úlohu, alebo zamietnuť („zamietnuť a zastaviť“ zastaví aj agenta).
- Programy bežia v **sandboxe**: vidia iba workspace, nemajú sieť ani tvoje tajomstvá a majú časový limit.
- Keď do konverzácie prídu nedôveryhodné dáta (web, výstup programu, MCP server, správa iného agenta), rizikové
  akcie sa pýtajú vždy, aj keď by ich pravidlo inak povolilo. Dialóg na to upozorní.
- **Kill switch** (Ctrl+Shift+K alebo tlačidlo v stavovom riadku) do sekundy zastaví všetko: generovanie,
  procesy, MCP volania, agentov. Čakajúce žiadosti zamietne.
- Každé rozhodnutie a akcia sa zapíše do audit logu, ktorý sa nedá nepozorovane upraviť.

Pravidlá (napr. „vždy povoľ `git status`“) sa nastavujú v projekte alebo v `config.json` (`security.rules`).

## 6. Časová os aktivity

Každé volanie nástroja, MCP požiadavka, zmena súboru, žiadosť o povolenie, handoff a zmena stavu agenta je
položka s časom, typom, vstupom, výstupom a stavom. Rozbaľ ju kliknutím: zmena súboru ukáže diff, MCP volanie
JSON-RPC `method`, `params` a `result`. Filtrovať sa dá podľa typu, stavu, agenta a úlohy.

## 7. MCP servery

Pravý panel → **MCP** → **Pridať**:

- **Lokálny program (stdio)**: príkaz a argumenty. Pred prvým spustením uvidíš presný príkaz.
- **Vzdialený server (HTTP)**: URL (iba https, http len pre localhost) a hlavičky.
- **Import** konfigurácie z Claude Desktop.

Server môže byť dôveryhodný alebo nedôveryhodný. Nedôveryhodný sa pýta pri každom volaní nástroja. Ak server
zmení popis nástroja, ktorý si už schválil, pýta sa znova. Heslá a tokeny patria do kľúčenky; v konfigurácii
sa na ne odkazuje `${secret:MENO}`.

## 8. Skills

Skill je priečinok so súborom `SKILL.md` (návod pre model) a prípadne skriptami. Ľavý panel → **Skills** →
**Importovať** z priečinka, ZIP-u alebo git URL (potrebuje nainštalovaný `git`). Náhľad pred inštaláciou
ukáže metadáta, oprávnenia, súbory s hashmi a pôvod; pri cudzom skille aj varovanie. Skill sa dá vypnúť,
vrátiť na staršiu verziu alebo odinštalovať. Skripty bežia iba v sandboxe a pri prvom spustení každého skriptu
uvidíš jeho obsah.

## 9. Projekty a agenti

Ctrl+Shift+N alebo **Nový projekt**: názov, priečinok a šablóna povolení. Projekt má vlastné chaty, workspace,
skills, MCP servery, pravidlá, limity a audit log.

Keď v projekte zadáš väčší cieľ („Analyzuj priečinok `data/` a napíš report“), **orchestrátor**:

1. napíše plán a vytvorí úlohy na **task boarde** (Kanban alebo tabuľka),
2. vytvorí **subagentov** s rolami (napr. Analytik, Autor reportu); každý má iba oprávnenia, ktoré mu
   orchestrátor odovzdal, nikdy viac ako má sám,
3. pri **handoffe**, ktorý agentovi rozšíri oprávnenia, ti ukáže náhľad promptu na schválenie,
4. výsledky uloží ako **artefakty s verziami** a pôvodom (agent, úloha, vstupy) a v chate napíše zhrnutie.

V záložke **Agenti** vidíš graf a zoznam agentov so stavom, aktuálnou úlohou a spotrebou. Detail agenta ukáže
jeho prompt, nástroje, oprávnenia s ich zdrojom, históriu a rozpočet, a tlačidlá pozastaviť, pokračovať,
zrušiť, zopakovať a zabiť. Limity (počet agentov, paralelizmus, tokeny, čas) sa nastavujú per projekt;
keď sa minú, agent prejde do stavu `blocked` a orchestrátor sa ťa spýta, čo ďalej.

**Export** projektu do `.odproj` obsahuje konverzácie, agentov, úlohy, artefakty a audit log, nikdy tajomstvá.
Pri **importe** sú MCP servery a skills projektu vypnuté, kým ich neschváliš.

## 10. Aktualizácie

Nastavenia → **Aktualizácie**: kanál (stable alebo beta), automatická kontrola, tlačidlo Skontrolovať. Každá
aktualizácia je podpísaná; aplikácia odmietne nepodpísanú, zle podpísanú aj staršiu verziu. Inštalácia prebehne
až po tvojom potvrdení a nikdy počas behu agentov. Balík `.deb` sa aktualizuje cez `apt`, aplikácia iba upozorní.

## 11. Klávesové skratky

| Skratka | Akcia |
|---|---|
| Ctrl+N | nový chat |
| Ctrl+Shift+N | nový projekt |
| Ctrl+F | vyhľadávanie v histórii |
| Ctrl+. | skryť/zobraziť pravý panel |
| Ctrl+, | nastavenia |
| Ctrl+Shift+K | kill switch |
| Enter / Shift+Enter | odoslať / nový riadok |
| Esc | zastaviť generovanie |

Na macOS je Ctrl nahradený klávesom Cmd.

## 12. Riešenie problémov

- **Aplikácia nenaštartuje po zmene nastavení**: spusti ju s `--safe-mode`. Nespustí MCP servery a modelu neponúkne skills
  a v titulku okna je „núdzový režim“. Chybné nastavenie oprav v Nastaveniach.
- **Linux: „sandbox nie je dostupný“**: nainštaluj `bubblewrap` a skontroluj user namespaces (kapitola 1).
- **Model neodpovedá**: Nastavenia → poskytovateľ, skontroluj endpoint a kľúč. Chyba je aj v časovej osi.
- **Logy** (JSON, tajomstvá sú v nich redigované) sú v priečinku dát aplikácie, podpriečinok `logs`. Viac
  podrobností dá `--log-level debug`. Diagnostika sa nikam neposiela.

| Systém | Dáta | Konfigurácia |
|---|---|---|
| Windows | `%APPDATA%\OrchestraDesk\orchestra-desk` | `%LOCALAPPDATA%\OrchestraDesk\orchestra-desk` |
| macOS | `~/Library/Application Support/OrchestraDesk/orchestra-desk` | `~/Library/Preferences/OrchestraDesk/orchestra-desk` |
| Linux | `~/.local/share/OrchestraDesk/orchestra-desk` | `~/.config/OrchestraDesk/orchestra-desk` |
