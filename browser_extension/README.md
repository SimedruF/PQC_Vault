# Extensia de browser PQC Wallet

Completează utilizatorul și parola din PQCWallet, de pe același calculator. Comunică prin
[pqcwallet-bridge](../browser_bridge/README.md). Nu are server, analytics sau resurse externe.
Riscurile sunt descrise în
[BROWSER_THREAT_MODEL.md](../documentation/BROWSER_THREAT_MODEL.md).

## Instalare în Chrome, Chromium și Brave

```bash
cmake --build build                  # aplicația și programul de legătură
./browser_bridge/install.sh          # legătura cu browserul
./browser_extension/build.sh         # pregătește build/browser_extension/
```

1. În PQCWallet: Settings, „Allow browsers on this computer to connect”, apoi Save Settings.
2. În browser: `chrome://extensions`, activează „Developer mode”, „Load unpacked” și alege
   `build/browser_extension/chromium`.
3. Apasă pe iconița extensiei, apoi „Connect”. Aprobă în PQCWallet numai dacă vezi același cod.

Browserul citește extensia din acel director: nu îl șterge. După o actualizare a proiectului,
rulează din nou scripturile și apasă „Reload” în `chrome://extensions`.

**Firefox:** `build/browser_extension/firefox` se poate încărca temporar din
`about:debugging`, până la închiderea browserului. Instalarea permanentă cere o semnătură
Mozilla. Legătura cu PQCWallet din Firefox snap nu este confirmată.

## Folosire

- Deschide pagina de login și apasă `Alt+Shift+L` sau iconița din bară. Enter completează
  primul cont. Extensia nu trimite formularul.
- Dacă utilizatorul și parola sunt pe pagini diferite, repetă pe a doua pagină.
- Apar numai conturile salvate pentru adresa exactă a paginii.
- Opțional, din „Connection and options”, poți afișa o iconiță în câmpurile de login. Ea
  numai deschide lista de conturi.

## Permisiuni

| Permisiune | Motiv |
|---|---|
| `activeTab` | acces la pagina curentă, numai după ce deschizi extensia |
| `scripting` | găsirea și completarea câmpurilor |
| `nativeMessaging` | legătura cu PQCWallet |
| `storage` | jetonul de asociere |
| `https://*/*` (opțională, oprită) | iconița din câmpuri; o acorzi din opțiuni |

## Când nu completează

- pagina nu este HTTPS, este izolată cu `sandbox` sau s-a schimbat între timp;
- câmpul este ascuns, transparent, prea mic, în afara paginii sau acoperit;
- câmpul este într-un cadru (iframe) de pe alt site;
- formularul cere o parolă nouă;
- formularul trimite datele fără HTTPS. Dacă le trimite la altă adresă HTTPS, extensia
  arată adresa și cere confirmarea.

Parola este cerută de la PQCWallet numai după aceste verificări. Ele sunt repetate imediat
înainte de completare.

## Limite

- După completare, orice script al paginii poate citi parola.
- Un script poate trimite datele oriunde; este verificată numai adresa din formular.
- Un element opac care nu primește clicuri (`pointer-events: none`) poate acoperi câmpul
  fără să fie observat.
- Jetonul este păstrat necriptat în profilul browserului. Poate fi revocat din PQCWallet.
- Iconița nu apare în iframe-uri, în shadow DOM și peste ferestrele modale ale paginii.
  Popup-ul funcționează și în primele două cazuri.

## Structură

- `src/native.js`: cererile către PQCWallet; `src/background.js`: deciziile;
- `src/page.js`: găsirea și completarea câmpurilor, izolat de scripturile paginii;
- `src/icon.js`: iconița opțională; `src/popup.*`, `src/options.*`: interfața;
- `manifests/`: manifestul pentru fiecare tip de browser.

Testul `browser_extension` folosește un browser real, fără fereastră, un profil temporar și
pagini normale și ostile. Este omis dacă nu există Chrome, Chromium sau Brave.

```bash
node test_files/browser_extension_test.js google-chrome brave-browser
```
