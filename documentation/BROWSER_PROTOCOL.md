# Protocolul dintre browser și PQCWallet (versiunea 1)

Redactat la 1 ianuarie 2027. Serverul local din PQCWallet,
[bridge-ul](../browser_bridge/README.md) și
[extensia](../browser_extension/README.md) sunt implementate.
Riscurile sunt în [BROWSER_THREAT_MODEL.md](BROWSER_THREAT_MODEL.md).

Serverul este oprit implicit. Se pornește din Settings, „Allow browsers on this computer
to connect”, și există numai pe Linux.

## Lanțul de comunicare

```text
extensie --stdio--> pqcwallet-bridge --socket Unix--> PQCWallet
```

Pe ambele segmente, un mesaj este format din lungime (u32, ordinea nativă a
octeților) și un obiect JSON UTF-8. Lungimea maximă este 64 KiB în ambele sensuri.
Bridge-ul verifică lungimea și transmite conținutul fără să îl interpreteze.

- Socket: `$XDG_RUNTIME_DIR/pqcwallet/browser.sock`, director 0700, fișier 0600.
- PQCWallet verifică prin `SO_PEERCRED` că utilizatorul este același.
- Un singur PQCWallet folosește socketul (`browser.lock`, în același director).
- O conexiune are o singură cerere în lucru; următoarea este citită după răspuns.
- O lungime zero sau prea mare primește `bad_request` și închide conexiunea.
- Dacă aplicația nu rulează, bridge-ul răspunde cu `not_running`. Nu o pornește.
- Bridge-ul deschide câte o conexiune pentru fiecare mesaj și verifică și el, prin
  `SO_PEERCRED`, că serverul aparține aceluiași utilizator.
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

Hash-ul este păstrat în seif ([DATABASE_CONTENT_V5.md](DATABASE_CONTENT_V5.md)), deci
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

## Blocare și limite

- Cu seiful blocat, numai `status` răspunde cu succes. Blocarea este descrisă în
  [SESSION_LOCK.md](SESSION_LOCK.md).
- Maximum 4 conexiuni; a cincea este închisă.
- Maximum 10 cereri pe secundă, 10 parole pe minut și 5 întrebări către utilizator pe
  minut, pentru toate browserele la un loc. Depășirea întoarce `rate_limited`.
- Un mesaj trebuie transmis în 5 secunde. O cerere neacceptată de aplicație în 10 secunde
  primește `timeout` și nu mai este executată.
- Cererile browserului nu prelungesc timpul până la blocarea automată.
- La blocare sunt șterse răspunsurile netrimise, iar întrebarea deschisă este retrasă.

## Jurnal

Cu „Enable security logging” activ, `browser_access.log`, din directorul aplicației,
păstrează ora, browserul, site-ul, comanda și rezultatul. Nu conține utilizatori, titluri,
parole sau jetoane. Fișierul are permisiuni 0600 și maximum 256 KiB, plus o copie mai
veche. **Nu este criptat**, deci arată pe ce site-uri ai cerut conturi.

## Compatibilitate verificată

Probă din 1 ianuarie 2027 pe Ubuntu 24.04, cu o extensie minimă, un bridge C legat
static, un socket Unix, profiluri temporare și fără date reale:

| Browser | Rezultat | Manifest și observații |
|---|---|---|
| Chrome 159 `.deb` | merge | `~/.config/google-chrome/NativeMessagingHosts/` |
| Brave 159.1.101.68 `.deb` | merge | `~/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts/`, cale fixă, independentă de `--user-data-dir` |
| Chromium 159 snap | merge cu adaptări | manifestul, în directorul de profil |
| Brave 1.101.68 snap | merge cu adaptări | manifestul, în `~/snap/brave/<revizie>/.config/BraveSoftware/...` |
| Firefox 161.0.1 snap | merge | manifestul din `~/.mozilla/native-messaging-hosts/` este găsit prin portal, care cere permisiunea utilizatorului |

Lanțul real (extensie de test, `pqcwallet-bridge`, PQCWallet cu date sintetice) a fost
verificat la 1 ianuarie 2027 în Chrome și Brave `.deb`: stare, aprobare, conturi, parolă,
blocare, aplicație închisă și refuzul unei extensii cu alt identificator.

Extensia a fost verificată la 1 ianuarie 2027 în Chrome 159 și Brave `.deb`, cu lanțul real.
În Firefox 161, testele au folosit legătura simulată. Lanțul real a fost încercat manual
de utilizator, în aceeași zi, și funcționează.

Salvarea și actualizarea au fost verificate în aceeași zi cu lanțul real, în Chrome și
Brave `.deb`, inclusiv aprobarea înlocuirii. În Firefox 161 au fost verificate numai cu
legătura simulată.

**Chromium și Brave snap:** accesul la `$XDG_RUNTIME_DIR/pqcwallet` este refuzat. A
funcționat cu bridge-ul și socketul în `~/snap/<nume>/common/`. Un bridge Python nu
a pornit în Chromium snap. Suportul ar cere un al doilea socket, deci este amânat;
se recomandă variantele `.deb`.

**Firefox snap:** portalul pornește bridge-ul în afara izolării și întreabă
utilizatorul o singură dată pentru fiecare bridge. Permisiunea trebuie
acceptată.

**Cerințe rezultate:** bridge compilat, fără interpretor și fără dependențe de
biblioteci care pot lipsi din snap.
