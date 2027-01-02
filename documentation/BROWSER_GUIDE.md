# Folosirea PQCWallet cu browserul

Ghid pentru Linux și Windows, actualizat la 2 ianuarie 2027. Aplicația este experimentală și **nu a fost
auditată independent**. Folosește-o numai pentru conturi cu importanță mică.

## Instalare pe Linux

```bash
./install.sh
```

Scriptul compilează aplicația, o instalează pentru utilizatorul tău, configurează browserele
găsite și creează intrarea „PQC Wallet” în meniu. Nu cere parola de administrator.
Dependențele sunt în [README.md](../README.md).

Datele rămân în directorul folosit până acum. La prima instalare, ele sunt în
`~/.local/share/pqcwallet`. `./install.sh --status` arată locul și starea.

Apoi, în fiecare browser:

1. În PQCWallet: Settings, „Allow browsers on this computer to connect”, Save Settings.
2. Încarcă extensia:
   - **Chrome, Chromium, Brave:** `chrome://extensions`, „Developer mode”, „Load unpacked”,
     `build/browser_extension/chromium`;
   - **Firefox:** `about:debugging`, „This Firefox”, „Load Temporary Add-on”,
     `build/browser_extension/firefox/manifest.json`. Se pierde la închiderea browserului;
     instalarea permanentă cere semnătura Mozilla.
3. Apasă pe iconița extensiei, apoi „Connect”. Aprobă în PQCWallet numai dacă vezi același
   cod.

Nu șterge `build/browser_extension/`: browserul citește extensia de acolo.

## Instalare pe Windows

Încă neîncercată cu un browser pe un Windows real.

1. Clic dreapta pe arhiva descărcată, Properties, „Unblock”, dacă apare. Apoi dezarhiveaz-o
   într-un director în care poți scrie și pe care nu îl vei muta.
2. Rulează `connect_browser.cmd`, fără drepturi de administrator. El copiază bridge-ul în
   `%LOCALAPPDATA%\PQCWallet\browser_bridge` și îl înregistrează în `HKEY_CURRENT_USER` pentru
   Chrome, Brave, Chromium și Firefox.
3. Pornește `PQCWallet.exe`, apoi urmează cei trei pași de mai sus. Extensia este în
   `browser_extension\chromium` sau `browser_extension\firefox`, lângă program.

`connect_browser.cmd /status` arată starea, iar `connect_browser.cmd /uninstall` elimină
legătura. După o actualizare, rulează-l din nou și apasă „Reload” la extensie.

## Folosire zilnică

| Vrei să | Faci |
|---|---|
| completezi un login | `Alt+Shift+L` în pagină, apoi Enter sau alege contul |
| completezi un card | pe pagina de plată, `Alt+Shift+L`, alege cardul, verifică adresa în PQCWallet și aprobă; tastezi CVV-ul |
| salvezi un cont | răspunde la „Save this login?” sau alege „Save what I typed” înainte de trimitere |
| creezi o parolă nouă | în extensie, „New account or new password”, „Generate and fill” |
| imporți parolele din browser | în PQCWallet: Password vault, Database, „Import from Browser” ([detalii](CSV_IMPORT.md)) |
| oprești accesul unui browser | în PQCWallet: Settings, „Approved browsers”, „Revoke” |

PQCWallet trebuie să fie deschis și deblocat.

### Carduri

Cardurile se adaugă în PQCWallet: „Cards”, în meniul din stânga. Extensia nu le poate adăuga.

- Fiecare folosire cere aprobare în PQCWallet și nu poate fi dezactivată. **Citește adresa
  înainte de a aproba:** un card funcționează și pe un magazin fals.
- CVV-ul nu este stocat. Extensia nu apasă butonul de plată.
- Multe magazine pun câmpurile cardului într-un cadru al procesatorului de plăți. Pentru
  **Stripe** și **PayU** merge: prima dată apasă „Allow for …” în extensie și acceptă întrebarea
  browserului. Dacă extensia se închide, deschide-o din nou. PQCWallet arată atunci două
  adrese: magazinul și cadrul (de exemplu `js.stripe.com` sau `secure.payu.ro`). Verifică-le pe amândouă.
- Dacă magazinul te trimite pe pagina procesatorului, cum face de obicei **Netopia**
  (`secure.mobilpay.ro`), nu este nevoie de „Allow”. Deschide extensia abia pe acea pagină;
  PQCWallet arată adresa ei, nu a magazinului.
- În rest, folosește „Copy Number” din PQCWallet.
- Până la un audit independent, folosește un card virtual cu limită mică.

## Riscuri, pe scurt

**Ajută împotriva** parolelor refolosite și a site-urilor false: un cont apare numai la adresa
exactă la care a fost salvat.

**Nu te apără de:**

- o pagină compromisă: după completare, scripturile ei pot citi parola;
- alte extensii care au acces la pagini;
- un program rău intenționat rulat cu utilizatorul tău;
- o parolă master slabă sau uitată. Parola uitată nu poate fi recuperată.

**Recomandări:**

- fă un backup al seifului și păstrează-l în alt loc;
- activează autentificarea în doi pași la conturile importante;
- instalează puține extensii;
- pentru un calculator folosit de mai mulți, activează „Ask me before every password sent to
  a browser”.

Detalii: [modelul de amenințare](BROWSER_THREAT_MODEL.md).

## Actualizare

Rulează din nou `./install.sh`, repornește PQCWallet și apasă „Reload” la extensie.

## Dezinstalare

```bash
./install.sh --uninstall
```

Elimină programele, scurtăturile și configurarea browserelor. **Nu șterge seifurile,
arhivele și setările**; scriptul afișează locul lor. Elimină separat extensia din fiecare
browser.

## Dacă nu merge

| Mesaj | Ce verifici |
|---|---|
| „The connection to PQC Wallet is not installed” | rulează `./install.sh`, apoi repornește browserul |
| „PQC Wallet is not running…” | aplicația este deschisă și browserele sunt permise în Settings |
| „This browser is not approved” | apasă din nou „Connect” |
| „Denied in PQC Wallet” la conectare | există deja 16 browsere aprobate; revocă unul |
| „No accounts for this exact address” | adresa salvată în seif; subdomeniile sunt adrese diferite |
| „No card field was found” | formularul este într-un cadru al unui procesator neacceptat; folosește „Copy Number” |
| „This page has several card forms” | lasă deschis un singur formular de card |
| extensia nu s-a schimbat după actualizare | „Reload” în pagina de extensii |
