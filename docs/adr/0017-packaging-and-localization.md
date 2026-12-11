# ADR-0017: Balenie, podpisovanie, onboarding a lokalizácia

- Stav: prijaté
- Dátum: 2026-12-10

## Kontext

Spec 14.1–14.4 chce CPack balíčky pre všetky platformy (MSI/EXE, AppImage a .deb, DMG), podpisovanie
Authenticode a codesign s hardened runtime, notarizáciu, `.desktop` súbor, ikony v hicolor a AppStream. Spec 5.11
a 15.3 chce onboarding pri prvom spustení a dialóg O aplikácii s maskotom, spec 5.12 lokalizáciu SK/EN cez
Qt Linguist. Certifikáty dodá vlastník projektu; v CI sú placeholdery (predpoklad 9).

## Rozhodnutie

- **Windows: MSI cez CPack WIX** (WiX 3), `windeployqt` cez `qt_generate_deploy_app_script`, DLL z vcpkg cez
  `X_VCPKG_APPLOCAL_DEPS_INSTALL`. Pevný `CPACK_WIX_UPGRADE_GUID`, `ALLUSERS=2`: predvolene pre všetkých,
  `MSIINSTALLPERUSER=1` pre jedného používateľa. Odinštalácia maže iba nainštalované súbory, používateľské dáta
  v `AppData` zostávajú.
- **macOS: DMG (DragNDrop)**, `.app` s ikonou `.icns`, `macdeployqt`. Build je arm64 (vcpkg závislosti sú pre
  jednu architektúru); x86_64 by bol druhý build, universal binary nerobíme.
- **Linux: .deb s Qt pribaleným v `/opt/orchestra-desk`** (Qt z CI nie je systémové Qt distribúcie), odkaz
  `/usr/bin/orchestra-desk`, `.desktop`, ikony a AppStream v `/usr/share`, explicitné závislosti na systémových
  knižniciach a `bubblewrap`. **AppImage** z toho istého stromu cez linuxdeploy a jeho Qt plugin (pinned verzie).
- **Podpisovanie** robí `packaging/sign.cmake` ako `CPACK_PRE_BUILD_SCRIPTS`, teda pred zabalením: Authenticode
  (`signtool`, SHA-256, RFC 3161 časová pečiatka) a `codesign --options runtime` s `entitlements.plist`. MSI sa
  podpíše po zabalení, DMG sa notarizuje (`notarytool`) a „staple“. Bez secrets sa kroky preskočia a balíky sú
  nepodpísané.
- **Ikony** sa kreslia z maskota nástrojom `od-render-icons` (PNG 16–512, `.ico`, `.icns` s PNG obsahom), aby
  ikona vždy zodpovedala parametrickému maskotovi a netreba ďalšie nástroje.
- **Onboarding** (`OnboardingDialog`): jazyk, téma, poskytovateľ a kľúč (rovno do keychainu), základy bezpečnosti.
  Zobrazí sa iba v skutočnej aplikácii (`AppOptions::interactive`) a iba raz (`general.onboarded`, aj pri
  preskočení). **O aplikácii** je záložka nastavení s maskotom, verziou, git hashom a verziou Qt.
- **Lokalizácia**: zdrojový jazyk textov je angličtina (`tr()`), `i18n/orchestra-desk_sk.ts` má slovenské preklady,
  `_en.ts` iba tvary množného čísla. `.qm` sa generujú pri builde a vkladajú do `:/i18n`. Jazyk sa berie
  z `general.language` (predvolene `sk`) pri štarte; zmena platí po reštarte. Test `i18n.Complete` spustí lupdate
  a padne, ak nejaký text nemá preklad. Kontrola zakázaných jazykov akceptuje `.ts` iba v `i18n/` a iba ako XML
  Linguist súbor.
- **Núdzový režim** (`--safe-mode`, od M5/M6) je viditeľný v titulku okna a v stavovom riadku.

## Dôsledky

- Nové CI joby `Package …` (tri platformy) vytvoria balíky, nainštalujú ich, spustia `--version` (Linux, macOS)
  a odinštalujú. Akceptačné kritérium 5 (čistý systém) zostáva manuálny scenár.
- Žiadna nová knižnica; linuxdeploy a WiX sú iba nástroje CI.
