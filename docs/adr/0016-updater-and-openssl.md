# ADR-0016: Updater – podpísaný manifest, Ed25519 cez OpenSSL 3

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec 14.5 chce aktualizácie s kanálmi `stable` a `beta`, manifest stiahnutý cez HTTPS a overený **Ed25519
podpisom** verejným kľúčom zabudovaným v aplikácii (OpenSSL), ochranu proti downgrade, overenie SHA-256 balíka,
inštaláciu až po potvrdení a nikdy počas behu agentov. Akceptačné kritérium 32 vyžaduje automatický test, že
updater odmietne zlý podpis aj nižšiu verziu. Spec 2 uvádza OpenSSL 3 ako knižnicu pre hashovanie a podpisy.

## Rozhodnutie

- **Nová závislosť OpenSSL 3** (`libcrypto`, Apache-2.0) z vcpkg (port `openssl`), linkovaná do `od_infra`.
  Používame iba `EVP_PKEY_ED25519` (`EVP_DigestSign`/`EVP_DigestVerify`). Qt má vlastný TLS backend; ten sa nemení.
- **Formát**: `update-manifest-<kanál>.json` je obálka `{"payload": base64(manifest), "signature":
  base64(Ed25519(payload))}`. Podpisujú sa presné bajty manifestu, takže netreba kanonizovať JSON. Najprv sa
  overí podpis, až potom sa manifest parsuje.
- **Manifest** (`schema: 1`): `channel`, `version` a `minimumVersion` (SemVer 2.0.0), `released`, `notes`
  (text alebo mapa jazyk → text), `packages` (kľúč platformy → `url` iba https, `sha256` hex, `size`). Kľúče
  platforiem: `windows-x64`, `macos-arm64`, `macos-x86_64`, `linux-x86_64-appimage`, `linux-x86_64-deb`.
- **Rozhodovanie** (`core::update::decide`, čistá funkcia): ponuka iba pri verzii **ostro vyššej** než bežiaca;
  kanál stable berie iba stable manifesty, beta oba; `required`, ak je bežiaca verzia pod `minimumVersion`;
  `.deb` je iba upozornenie (rieši správca balíkov).
- **Sťahovanie** do `<data>/updates/<súbor>.part`, kontrola veľkosti a SHA-256, potom premenovanie; pri nezhode sa
  súbor zmaže. **Inštalácia**: Windows spustí MSI a aplikácia sa ukončí; macOS otvorí DMG; AppImage sa nahradí
  jedným `rename` v tom istom priečinku. Pri bežiacich agentoch sa inštalácia odmietne.
- **Kľúč a URL** sú v builde (`OD_UPDATE_PUBLIC_KEY`, `OD_UPDATE_URL` s `{channel}`), URL sa dá prepísať
  v `config.json` (`updates.url`). Bez kľúča je updater vypnutý a nastavenia to povedia. Kontrola beží 5 s po
  zobrazení okna (spec 12.6), iba ak je zapnutá `updates.autoCheck`.
- **Nástroj `od-update-sign`** (`keygen`, `pubkey`, `sign`, `verify`) a `packaging/make-manifest.sh` vytvárajú
  podpísané manifesty; CI job `release` (tagy `v*`) ich priloží k GitHub release. Privátny kľúč je iba v CI
  secrete `OD_UPDATE_PRIVATE_KEY`.

## Dôsledky

- Testy: `Update.*` (SemVer, validácia, downgrade, kanály, obálka so zlým kľúčom aj podvrhnutým payloadom),
  `integration.Updater` (skutočné HTTP, zlý podpis, downgrade, hash balíka, atomické nahradenie, agenti),
  fuzz `od_fuzz_update_manifest`.
- Kompromitovaný server nevie podvrhnúť balík ani downgrade bez privátneho kľúča. Útočník s kľúčom áno: kľúč
  sa preto nikdy nedostane do repozitára ani do logov.
- Replay staršieho podpísaného manifestu nepomôže: bežiaca verzia je vždy dolná hranica.
