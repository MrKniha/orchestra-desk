# ADR-0009: Sandbox pre spúšťanie procesov

- Stav: prijaté
- Dátum: 2026-12-08

## Kontext

`process.run` (a neskôr skill skripty) musí bežať izolovane na všetkých troch OS (spec 11.3): bez prístupu mimo
workspace, bez siete, ak nebola povolená, s limitmi a s istotou, že kill zastaví celý strom procesov.

## Rozhodnutie

| OS | Mechanizmus | Súbory | Sieť | Limity a kill |
|---|---|---|---|---|
| Linux | `bubblewrap` (`--unshare-all`, `--cap-drop ALL`, `--die-with-parent`, `--new-session`) | systém read-only, workspace ro/rw, `/tmp` tmpfs | `--share-net` iba na žiadosť | rlimits (CPU, pamäť, súbor, NPROC), skupina procesov |
| macOS | `sandbox-exec` s vygenerovaným SBPL profilom `(deny default)` | čítanie systému a workspace, zápis iba do workspace (ak rw) a dočasného priečinka | `network*` iba na žiadosť | rlimits, skupina procesov |
| Windows | AppContainer (`PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES`) + Job Object (`PROC_THREAD_ATTRIBUTE_JOB_LIST`) | ACL pre SID kontajnera iba na workspace | capability `internetClient` iba na žiadosť | limity jobu, `KILL_ON_JOB_CLOSE`, `TerminateJobObject` |

- Kill: SIGTERM skupine procesov, po 500 ms SIGKILL; na Windows ukončenie jobu.
- Prostredie sa nededí: iba zoznam bezpečných premenných (PATH, locale, systémové premenné Windows) plus
  premenné, ktoré nástroj výslovne zadá. Tajomstvá sa tak do procesu nedostanú.
- Dostupnosť sa overí raz, pri prvom použití. Keď sandbox nie je dostupný, `process.run` sa odmietne,
  pokiaľ používateľ výslovne nezapol `security.allowUnsandboxedExecution`; aj vtedy je akcia vždy `ask`
  a dialóg ukáže „Sandbox: NIE“.

## Známe riziká

- `sandbox-exec` je v macOS označený ako deprecated, ale je stále dostupný a používajú ho aj iné nástroje.
  Náhrada (Endpoint Security / App Sandbox s XPC službou) je väčšia zmena; sledujeme ju.
- Ubuntu 23.10+ obmedzuje neprivilegované user namespaces cez AppArmor
  (`kernel.apparmor_restrict_unprivileged_userns`). Bubblewrap potom nefunguje bez profilu; aplikácia to zistí
  pri overení a príkazy odmietne. CI to vypína sysctl-om.
- RLIMIT_NPROC počíta všetky procesy používateľa, preto sa limit nastaví na aktuálny počet + povolený počet.
- GCC TSan padá v interceptore `clone()` pri každom štarte `QProcess`, preto TSan job vynecháva testy
  `integration.Sandbox` a `integration.Tools`; pokrýva ich ASan a bežné buildy.
