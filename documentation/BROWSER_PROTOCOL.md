# Protocolul dintre browser și PQCWallet (versiunea 1)

Actualizat la 2 ianuarie 2027. Serverul local din PQCWallet,
[bridge-ul](../browser_bridge/README.md) și
[extensia](../browser_extension/README.md) sunt implementate.
Riscurile sunt în [BROWSER_THREAT_MODEL.md](BROWSER_THREAT_MODEL.md).

Serverul este oprit implicit. Se pornește din Settings, „Allow browsers on this computer
to connect”, și există pe Linux și Windows.

## Lanțul de comunicare

```text
extensie --stdio--> pqcwallet-bridge --socket Unix (Linux) sau named pipe (Windows)--> PQCWallet
```

Pe ambele segmente, un mesaj este format din lungime (u32, ordinea nativă a
octeților) și un obiect JSON UTF-8. Lungimea maximă este 64 KiB în ambele sensuri.
Bridge-ul verifică lungimea și transmite conținutul fără să îl interpreteze.

- Linux: socketul `$XDG_RUNTIME_DIR/pqcwallet/browser.sock`, director 0700, fișier 0600.
  PQCWallet și bridge-ul verifică prin `SO_PEERCRED` că utilizatorul este același. Un singur
  PQCWallet folosește socketul (`browser.lock`, în același director).
- Windows: vezi [mai jos](#windows).
- O conexiune are o singură cerere în lucru; următoarea este citită după răspuns.
- O lungime zero sau prea mare primește `bad_request` și închide conexiunea.
- Dacă aplicația nu rulează, bridge-ul răspunde cu `not_running`. Nu o pornește.
- Bridge-ul deschide câte o conexiune pentru fiecare mesaj.
- Dacă legătura cade după trimiterea cererii, răspunsul este `connection_lost`: rezultatul
  nu este cunoscut, iar cererea nu este repetată.
- Bridge-ul se închide când browserul închide stdin, chiar dacă așteaptă un răspuns;
  PQCWallet retrage atunci întrebarea deschisă.
- Erorile create de bridge nu conțin `id`. Răspunsurile vin în ordinea cererilor.

## Cerere și răspuns

```json
{"v":1,"id":"<32 hex>","type":"find-logins","token":"<64 hex>","origin":"https://exemplu.test"}
{"v":1,"id":"<același>","ok":true,"logins":[{"entry":"<32 hex>","username":"ana","title":"Exemplu"}]}
{"v":1,"id":"<același>","ok":false,"error":"locked"}
```

Câmpurile necunoscute, duplicate, lipsă sau cu alt tip duc la `bad_request`. Răspunsul
la o cerere din care `id` nu poate fi citit nu conține `id`.

| Cerere | Câmpuri | Răspuns |
|---|---|---|
| `status` | fără jeton | `locked` (boolean) |
| `associate` | `browser`, `code` | `token`, după aprobarea în aplicație |
| `find-logins` | `token`, `origin` | `logins`: maximum 50 de conturi, fără parole; `truncated` dacă mai există altele |
| `get-password` | `token`, `origin`, `entry` | `username`, `password`; poate cere aprobare în aplicație |
| `check-login` | `token`, `origin`, `username`, `password` | `state`: `saved`, `new` sau `changed`; `entry`, dacă există contul |
| `save-login` | `token`, `origin`, `username`, `password`, `title` (poate fi gol) | `entry`; nu înlocuiește un cont existent |
| `update-login` | `token`, `origin`, `entry`, `password` | confirmare; cere aprobare în aplicație |
| `generate-password` | `token`, `length` (8–128), `symbols` (boolean) | `password` |
| `find-cards` | `token`, `origin` | `cards`: `entry`, `label`, `digits` (ultimele 4), `expires` (`MM/YYYY`); `truncated` |
| `get-card` | `token`, `origin`, `entry`; opțional `processor` | `number`, `holder`, `month`, `year`; cere **întotdeauna** aprobare în aplicație |
| `lock` | `token` | confirmare |

Erori: `bad_request`, `unsupported_version`, `locked`, `not_running`,
`not_associated`, `denied`, `not_found`, `no_password`, `already_exists`,
`origin_mismatch`, `rate_limited`, `timeout`, `internal`,
`connection_lost`. `not_running` și `connection_lost` sunt trimise numai de bridge;
`no_password` înseamnă o intrare veche, fără parolă recuperabilă. Mesajele nu conțin
detalii despre seif.

`check-login` spune numai dacă parola trimisă este cea salvată, ca extensia să nu întrebe
degeaba. Se aplică limita de 10 parole pe minut, pentru că răspunsul poate confirma o
parolă ghicită.

Limite: adresă 300 de octeți, utilizator și titlu 1024, parolă 4096, numele browserului 64.
Caracterele de control sunt refuzate.

## Asociere

1. Extensia generează un cod aleatoriu de 6 cifre și îl afișează.
2. PQCWallet afișează același cod și numele declarat al browserului.
3. Utilizatorul compară codurile și aprobă în PQCWallet, în cel mult 60 de secunde.
4. PQCWallet generează jetonul, îi păstrează numai hash-ul SHA-256 și îl trimite o
   singură dată.

Hash-ul este păstrat în seif ([DATABASE_CONTENT_V6.md](DATABASE_CONTENT_V6.md)), deci
aprobarea este valabilă după repornire și numai pentru acel cont. Dacă nu poate fi salvat,
browserul primește `internal`, fără jeton. Sunt permise maximum 16 browsere; apoi cererea
primește `denied` până la o revocare.

**Revocare:** Settings, „Approved browsers”, „Revoke”. Are efect imediat: cererile
următoare și întrebarea deja afișată primesc `not_associated`. Extensia
propune atunci o asociere nouă. Ea păstrează jetonul vechi până la aceasta, pentru că
aceeași eroare apare și când este deschis seiful altui cont.

**Confirmarea parolelor:** cu „Ask me before every password sent to a browser” (oprită
implicit), fiecare `get-password` așteaptă aprobarea în aplicație, cel mult 60 de secunde.
Răspunsul poate fi `denied` sau `timeout`. Se aplică limita de 5 întrebări pe minut.

Numele browserului este informativ, nu o dovadă. Este permisă o singură cerere de
asociere la un moment dat.

## Potrivirea adresei

- `origin` este luat de extensie din informațiile browserului, nu din pagină.
- `origin` trebuie să fie deja în forma exactă `https://gazdă[:port]`; altfel cererea
  primește `bad_request`. PQCWallet compară exact schema, gazda și portul.
- Este acceptat numai `https`. Subdomeniile sunt adrese diferite; utilizatorul
  poate adăuga mai multe adrese la un cont.
- `get-password` verifică din nou adresa, chiar dacă identificatorul este corect.

## Carduri

Adăugate la 2 ianuarie 2027. Versiunea protocolului rămâne 1: o aplicație mai veche
răspunde cu `bad_request` la cererile noi.

- Un card nu aparține unui site, deci potrivirea adresei nu protejează de phishing. De aceea
  fiecare `get-card` așteaptă aprobarea, indiferent de setarea pentru parole. Fereastra arată
  adresa, numele cardului, ultimele 4 cifre și browserul.
- La aprobare sunt verificate din nou jetonul și cardul. Dacă numele sau ultimele 4 cifre s-au
  schimbat între timp, răspunsul este `not_found`.
- Se aplică limita de 5 întrebări pe minut și o singură întrebare deschisă.
- `find-cards` nu conține numărul complet, titularul sau notele. Extensia îl trimite numai
  dacă pagina cere un card, dar PQCWallet nu poate verifica asta: un browser aprobat poate
  afla oricând numele, ultimele 4 cifre și expirarea cardurilor.
- CVV-ul nu există în seif, deci nu poate fi trimis.
- `processor` este adresa cadrului care primește cardul, dacă nu este a magazinului din
  `origin`. Trebuie să fie tot o adresă exactă, diferită de `origin`; altfel răspunsul este
  `bad_request`. Fereastra arată ambele adrese. Este singurul câmp opțional: o aplicație mai
  veche răspunde cu `bad_request` numai la cererile care îl conțin.
- Lista procesatorilor este în extensie (`src/processors.js`). PQCWallet nu o verifică și nu
  știe dacă cadrul există; arată numai ce declară browserul aprobat.

## Blocare și limite

- Cu seiful blocat, numai `status` răspunde cu succes. Blocarea este descrisă în
  [SESSION_LOCK.md](SESSION_LOCK.md).
- Maximum 4 conexiuni; a cincea este închisă.
- Maximum 10 cereri pe secundă, iar pe minut: 10 parole, 10 conturi noi și 5 întrebări
  către utilizator, pentru toate browserele la un loc. Depășirea întoarce `rate_limited`.
- Extensia renunță după 20 de secunde, sau 100 dacă utilizatorul poate fi întrebat. Este
  necesar pentru un bridge defect: browserul ignoră mesajele pe care nu le poate citi.
- Un mesaj trebuie transmis în 5 secunde. O cerere neacceptată de aplicație în 10 secunde
  primește `timeout` și nu mai este executată.
- Cererile browserului nu prelungesc timpul până la blocarea automată.
- La blocare sunt șterse răspunsurile netrimise, iar întrebarea deschisă este retrasă.

## Jurnal

Cu „Enable security logging” activ, `browser_access.log`, din directorul aplicației,
păstrează ora, browserul, site-ul, comanda și rezultatul. Nu conține utilizatori, titluri,
parole, carduri sau jetoane. Fișierul are permisiuni 0600 și maximum 256 KiB, plus o copie mai
veche. **Nu este criptat**, deci arată pe ce site-uri ai cerut conturi.

## Windows

Pipe-ul este `\\.\pipe\ro.pqcwallet.browser.<SID-ul utilizatorului>`.

- Lista de acces este protejată și conține numai utilizatorul curent. Conexiunile din rețea
  sunt refuzate. Eticheta de integritate medie refuză procesele cu integritate scăzută.
- Serverul creează de la început toate cele 4 locuri și refuză să pornească dacă numele este
  deja folosit. Cât timp rulează, nimeni nu poate adăuga alt loc la același pipe.
- Înainte de a trimite ceva, bridge-ul verifică proprietarul pipe-ului. Un alt utilizator
  poate ocupa numele cât timp PQCWallet este închis, dar numai ca proprietar propriu: bridge-ul
  răspunde `not_running`, iar în Settings apare o eroare.
- Bridge-ul permite serverului să îl identifice, nu și să acționeze în numele lui.
- Un client plecat în timpul unei cereri este observat în cel mult 200 ms.

Diferență față de Linux: bridge-ul nu își poate ascunde memoria de celelalte programe ale
aceluiași utilizator (pe Linux, `PR_SET_DUMPABLE`).

## Browsere instalate ca snap

Chromium și Brave snap nu au acces la `$XDG_RUNTIME_DIR/pqcwallet`. Pentru ele,
`browser_bridge/install.sh` creează `~/snap/<chromium|brave>/common/pqcwallet/` (0700), cu o
copie a bridge-ului. Dacă directorul există la pornirea serverului, PQCWallet deschide
acolo încă un `browser.sock` (0600), cu aceleași reguli și limite comune.

- Bridge-ul încearcă întâi socketul de lângă el, apoi pe cel din `$XDG_RUNTIME_DIR`.
- Browserul izolat poate modifica acest director. De aceea aplicația lucrează relativ la
  directorul deja deschis, nu urmează legături simbolice și șterge numai propriul socket.
- Un director nesigur este ignorat, iar Settings afișează o avertizare. Celelalte browsere
  nu sunt afectate.

Firefox snap nu are nevoie de acest socket: portalul sistemului pornește bridge-ul în afara
izolării și cere o singură dată permisiunea, care trebuie acceptată.

## Compatibilitate verificată

Ubuntu 24.04, 1 ianuarie 2027, cu PQCWallet, `pqcwallet-bridge` și extensia reale, profiluri
temporare și date sintetice:

| Browser | Conectare | Completare | Salvare și actualizare | Directorul manifestului |
|---|---|---|---|---|
| Chrome 159.0.8154.112 `.deb` | da | da | da | `~/.config/google-chrome/NativeMessagingHosts/` |
| Brave 1.101.68 `.deb` | da | da | da | `~/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts/` |
| Chromium 159.0.8154.112 snap | da | nu a fost încercată separat | da | `~/snap/chromium/common/chromium/NativeMessagingHosts/` |
| Brave 1.101.68 snap | da | nu a fost încercată separat | da | `~/snap/brave/current/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts/` |
| Firefox 161.0.1 snap | da, manual | da, manual și automat | numai cu legătura simulată | `~/.mozilla/native-messaging-hosts/` |

Windows, 2 ianuarie 2027: serverul și bridge-ul real au trecut testul `browser_pipe_test` numai
sub **Wine 9**, care nu aplică regulile de integritate și de acces. Niciun browser nu a fost
încă încercat pe Windows.

**Neîncercate:** Chromium `.deb`, Firefox `.deb`, Edge, Opera, Vivaldi și variantele Flatpak.
Instalatorul nu configurează Edge, Opera, Vivaldi și Flatpak.

Profilurile de test au primit extensia prin interfața de depanare. Pentru snap, calea către
bridge din manifest a fost adaptată la directorul temporar.

**Cerințe rezultate:** bridge compilat, fără interpretor și fără dependențe de
biblioteci care pot lipsi din snap.
