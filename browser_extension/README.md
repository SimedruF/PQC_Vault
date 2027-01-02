# Extensia de browser PQC Wallet

Completează conturi și carduri din PQCWallet și salvează conturi, pe același calculator. Comunică prin
[pqcwallet-bridge](../browser_bridge/README.md). Nu are server, analytics sau resurse externe.
Riscurile sunt descrise în
[BROWSER_THREAT_MODEL.md](../documentation/BROWSER_THREAT_MODEL.md).

## Instalare în Chrome, Chromium și Brave

```bash
./install.sh    # din rădăcina proiectului: aplicația, legătura și extensia
```

Pe Windows, rulează `connect_browser.cmd` din arhiva de release, iar extensia este în
`browser_extension\chromium`, lângă program.

Pașii separați, pentru dezvoltare: `cmake --build build`, `./browser_bridge/install.sh`,
`./browser_extension/build.sh`. Ghid pentru utilizator:
[BROWSER_GUIDE.md](../documentation/BROWSER_GUIDE.md).

1. În PQCWallet: Settings, „Allow browsers on this computer to connect”, apoi Save Settings.
2. În browser: `chrome://extensions`, activează „Developer mode”, „Load unpacked” și alege
   `build/browser_extension/chromium`.
3. Apasă pe iconița extensiei, apoi „Connect”. Aprobă în PQCWallet numai dacă vezi același cod.

Chromium și Brave instalate ca snap sunt acceptate. Dacă au fost instalate după rularea
`install.sh`, deschide browserul o dată, rulează din nou scriptul și repornește PQCWallet.

Browserul citește extensia din acel director: nu îl șterge. După o actualizare a proiectului,
rulează din nou scriptul și apasă „Reload” în `chrome://extensions`. Fără „Reload”,
browserul poate folosi în continuare codul vechi.

**Firefox:** `build/browser_extension/firefox` se poate încărca temporar din
`about:debugging`, până la închiderea browserului. Instalarea permanentă cere o semnătură
Mozilla. La prima conectare, acceptă întrebarea Firefox despre pornirea programului de
legătură.

## Folosire

- Deschide pagina de login și apasă `Alt+Shift+L` sau iconița din bară. Enter completează
  primul cont. Extensia nu trimite formularul.
- Dacă utilizatorul și parola sunt pe pagini diferite, repetă pe a doua pagină.
- Apar numai conturile salvate pentru adresa exactă a paginii.
- Opțional, din „Connection and options”, poți afișa o iconiță în câmpurile de login. Ea
  numai deschide lista de conturi.

### Carduri

Dacă pagina cere un card, popup-ul arată cardurile din seif: numele, ultimele 4 cifre și
expirarea. Alege unul și aprobă în PQCWallet; apoi tastezi CVV-ul. Butonul „Payment cards”
spune de ce nu apar carduri.

- Recunoaște atributele `autocomplete` (`cc-number` etc.) sau numele și etichetele câmpurilor, în
  engleză și română. Numărul singur nu este suficient: trebuie să existe și expirarea sau CVV-ul.
- Completează numărul, titularul și expirarea, inclusiv din liste. CVV-ul nu este completat.
- Nu completează un număr împărțit în mai multe câmpuri.
- Dacă nu poate completa tot, de exemplu lista nu conține anul cardului, o spune.
- Cadrele procesatorilor de plăți: numai cei din `src/processors.js`, acum **Stripe** și
  **PayU**. Accesul este cerut la prima folosire, cu „Allow for …”, și se retrage din opțiuni. Fiecare cadru
  primește numai datele câmpurilor lui. Excepția nu se aplică parolelor.
- Câmpurile pentru CVV sau numărul cardului nu sunt tratate ca parole, chiar dacă arată așa.

### Salvare

- **Automat (opțional):** activează „Offer to save a login after you sign in” din
  „Connection and options”. După login, extensia întreabă dacă salvezi contul sau
  actualizezi parola. „Never here” oprește întrebarea pentru site; lista este în opțiuni.
- **La cerere:** înainte de a trimite formularul, deschide extensia și alege „New account
  or new password”, apoi „Save what I typed”. Nu cere acces la toate paginile.
- **Parolă nouă:** în același loc, „Generate and fill” o completează în câmpurile pentru
  parola nouă. Salveaz-o înainte de a închide pagina.
- Înlocuirea unei parole cere aprobare în PQCWallet.
- Dacă întrebarea nu apare singură, iconița din bară arată „+”.

Parolele salvate deja în browser se importă din PQCWallet:
[CSV_IMPORT.md](../documentation/CSV_IMPORT.md).

## Permisiuni

| Permisiune | Motiv |
|---|---|
| `activeTab` | acces la pagina curentă, numai după ce deschizi extensia |
| `scripting` | găsirea și completarea câmpurilor |
| `nativeMessaging` | legătura cu PQCWallet |
| `storage` | jetonul, opțiunile și site-urile din „Never here” |
| `https://*.js.stripe.com/*`, `https://secure.payu.ro/*`, `https://secure.payu.com/*` (opționale, oprite) | completarea cardului în cadrele procesatorului; o acorzi din popup |
| `https://*/*` (opțională, oprită) | iconița din câmpuri și întrebarea despre salvare; o acorzi din opțiuni |

## Când nu completează

- pagina nu este HTTPS, este izolată cu `sandbox` sau s-a schimbat între timp;
- câmpul este ascuns, transparent, prea mic, în afara paginii sau acoperit;
- câmpul este într-un cadru (iframe) de pe alt site, cu excepția cardurilor la procesatorii acceptați;
- formularul cere o parolă nouă;
- formularul trimite datele fără HTTPS. Dacă le trimite la altă adresă HTTPS, extensia
  arată adresa și cere confirmarea.

Parola sau cardul este cerut de la PQCWallet numai după aceste verificări. Ele sunt repetate imediat
înainte de completare.

## Limite

- După completare, orice script al paginii poate citi parola sau cardul.
- Un script poate trimite datele oriunde; este verificată numai adresa din formular.
- Un element opac care nu primește clicuri (`pointer-events: none`) poate acoperi câmpul
  fără să fie observat.
- Pentru un cadru al procesatorului, extensia verifică vizibilitatea numai în interiorul lui. Nu
  vede dacă magazinul l-a acoperit sau l-a făcut transparent.
- Jetonul este păstrat necriptat în profilul browserului. Poate fi revocat din PQCWallet.
- O parolă tastată și nesalvată rămâne în memoria browserului cel mult 10 minute, iar una
  generată, 60 de minute sau până la închiderea paginii.
- Întrebarea despre salvare nu apare pentru formulare din iframe-uri, în ferestre private
  sau când pagina arată în continuare un formular de login. Folosește salvarea la cerere.
- Iconița nu apare în iframe-uri, în shadow DOM și peste ferestrele modale ale paginii.
  Popup-ul funcționează și în primele două cazuri.

## Structură

- `src/native.js`: cererile către PQCWallet; `src/background.js`: deciziile;
- `src/page.js`: găsirea și completarea câmpurilor, izolat de scripturile paginii;
- `src/capture.js`: observă trimiterea unui login; `src/typed.js`: loginurile nesalvate încă;
- `src/icon.js`: iconița opțională; `src/popup.*`, `src/options.*`: interfața;
- `manifests/`: manifestul pentru fiecare tip de browser.

Testul `browser_extension` folosește un browser real, fără fereastră, un profil temporar și
pagini normale și ostile. Este omis dacă nu există Chrome, Chromium sau Brave.

```bash
node test_files/browser_extension_test.js google-chrome brave-browser
node test_files/browser_extension_firefox_test.js   # cere geckodriver
node test_files/browser_extension_policy_test.js    # permisiuni și reguli pentru sursă
```
