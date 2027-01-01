# Protocolul dintre browser și PQCWallet (versiunea 1, propunere)

Redactat la 1 ianuarie 2027. Nu este implementat. Riscurile sunt în
[BROWSER_THREAT_MODEL.md](BROWSER_THREAT_MODEL.md).

## Lanțul de comunicare

```text
extensie --stdio--> pqcwallet-bridge --socket Unix--> PQCWallet
```

Pe ambele segmente, un mesaj este format din lungime (u32, ordinea nativă a
octeților) și un obiect JSON UTF-8. Lungimea maximă este 64 KiB în ambele sensuri.
Bridge-ul verifică lungimea și transmite conținutul fără să îl interpreteze.

- Socket: `$XDG_RUNTIME_DIR/pqcwallet/browser.sock`, director 0700, fișier 0600.
- PQCWallet verifică prin `SO_PEERCRED` că utilizatorul este același.
- Dacă aplicația nu rulează, bridge-ul răspunde cu `not_running`. Nu o pornește.

## Cerere și răspuns

```json
{"v":1,"id":"<32 hex>","type":"find-logins","token":"<64 hex>","origin":"https://exemplu.test"}
{"v":1,"id":"<același>","ok":true,"logins":[{"entry":"<32 hex>","username":"ana","title":"Exemplu"}]}
{"v":1,"id":"<același>","ok":false,"error":"locked"}
```

Câmpurile necunoscute, duplicate, lipsă sau cu alt tip duc la `bad_request`.

| Cerere | Câmpuri | Răspuns |
|---|---|---|
| `status` | fără jeton | `locked`, versiunea aplicației |
| `associate` | `browser`, `code` | `token`, după aprobarea în aplicație |
| `find-logins` | `token`, `origin` | maximum 50 de conturi, fără parole |
| `get-password` | `token`, `origin`, `entry` | `username`, `password` |
| `save-login` | `token`, `origin`, `username`, `password`, `title` | `entry` |
| `update-login` | `token`, `origin`, `entry`, `password` | confirmare; cere aprobare în aplicație |
| `generate-password` | `token`, `length`, `symbols` | `password` |
| `lock` | `token` | confirmare |

Erori: `bad_request`, `unsupported_version`, `locked`, `not_running`,
`not_associated`, `denied`, `not_found`, `origin_mismatch`, `rate_limited`,
`timeout`, `internal`. Mesajele nu conțin detalii despre seif.

Limite: adresă 300 de octeți, utilizator și titlu 1024, parolă 4096.

## Asociere

1. Extensia generează un cod aleatoriu de 6 cifre și îl afișează.
2. PQCWallet afișează același cod și numele declarat al browserului.
3. Utilizatorul compară codurile și aprobă în PQCWallet, în cel mult 60 de secunde.
4. PQCWallet generează jetonul, păstrează SHA-256 al lui în seif și îl trimite o
   singură dată.

Numele browserului este informativ, nu o dovadă. Este permisă o singură cerere de
asociere la un moment dat.

## Potrivirea adresei

- `origin` este luat de extensie din informațiile browserului, nu din pagină.
- PQCWallet normalizează adresa și compară exact schema, gazda și portul.
- Este acceptat numai `https`. Subdomeniile sunt adrese diferite; utilizatorul
  poate adăuga mai multe adrese la un cont.
- `get-password` verifică din nou adresa, chiar dacă identificatorul este corect.

## Blocare și limite

- Cu seiful blocat, numai `status` răspunde cu succes. Blocarea este descrisă în
  [SESSION_LOCK.md](SESSION_LOCK.md).
- Maximum 4 conexiuni și 10 cereri pe secundă; cererile de parolă au o limită mai
  mică. Depășirea întoarce `rate_limited`.
- Bridge-ul se închide când browserul închide stdin.

## Compatibilitate verificată

Probă din 1 ianuarie 2027 pe Ubuntu 24.04, cu o extensie minimă, un bridge C legat
static, un socket Unix, profiluri temporare și fără date reale:

| Browser | Rezultat | Manifest și observații |
|---|---|---|
| Chrome 159 `.deb` | merge | `~/.config/google-chrome/NativeMessagingHosts/` |
| Brave 159.1.101.68 `.deb` | merge | `~/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts/`, cale fixă, independentă de `--user-data-dir` |
| Chromium 159 snap | merge cu adaptări | manifestul, în directorul de profil |
| Brave 1.101.68 snap | merge cu adaptări | manifestul, în `~/snap/brave/<revizie>/.config/BraveSoftware/...` |
| Firefox 161.0.1 snap | **neconfirmat** | manifestul din `~/.mozilla/native-messaging-hosts/` este găsit prin portal; pornirea a fost refuzată la cererea de permisiune |

**Chromium și Brave snap:** accesul la `$XDG_RUNTIME_DIR/pqcwallet` este refuzat. A
funcționat cu bridge-ul și socketul în `~/snap/<nume>/common/`. Un bridge Python nu
a pornit în Chromium snap. Suportul ar cere un al doilea socket, deci este amânat;
se recomandă variantele `.deb`.

**Firefox snap:** portalul pornește bridge-ul în afara izolării și întreabă
utilizatorul o singură dată pentru fiecare bridge. Testul trebuie repetat cu
permisiunea acceptată.

**Cerințe rezultate:** bridge compilat, fără interpretor și fără dependențe de
biblioteci care pot lipsi din snap.
