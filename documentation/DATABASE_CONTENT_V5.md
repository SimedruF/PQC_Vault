# Conținutul bazei de credențiale (versiunea 5.0)

> Baza folosește acum [versiunea 6.0](DATABASE_CONTENT_V6.md), care adaugă cardurile de
> plată. Acest document descrie versiunea 5.0.

Implementat la 1 ianuarie 2027. Adaugă browserele aprobate la
[versiunea 4.0](DATABASE_CONTENT_V4.md). Intrările, adresele și regulile lor sunt
neschimbate și sunt descrise acolo.

## Container

Baza folosește `PQCDB005` (versiunea 5), cu aceeași structură, scrypt N=131072, r=8, p=1 și
AES-256-GCM ca `PQCDB004`. Identificatorul s-a schimbat pentru ca aplicațiile mai vechi să
refuze fișierul. Un container `PQCDB005` acceptă numai conținut 5.0.

## Conținut

```text
PQCDBJSON5\n{"algorithm":"...","browser_<id>":"{...}","created_at":"...","entry_<id>":"{...}","version":"5.0"}
```

`<id>` are 128 de biți aleatorii, scriși ca 32 de caractere hexazecimale mici. Sunt
permise maximum 16 browsere. Fiecare are exact aceste câmpuri:

| Câmp | Conținut |
|---|---|
| `name` | numele declarat de browser, 1–64 de octeți, fără caractere de control |
| `token_hash` | SHA-256 al jetonului, 64 de caractere hexazecimale mici |
| `created_at` | data aprobării, în secunde Unix |

Jetonul nu este păstrat. Are 256 de biți aleatorii, deci un hash simplu este suficient.
Un conținut care nu respectă aceste reguli este refuzat, iar fișierul rămâne neschimbat.

## Aprobare și revocare

- Jetonul este trimis browserului numai după ce hash-ul a fost salvat.
- Revocarea șterge înregistrarea. Dacă salvarea eșuează, browserul rămâne aprobat și
  aplicația afișează eroarea.
- Schimbarea parolei master păstrează aprobările.

## Backup

Backup-ul rămâne `PQCBKP03`, cu conținut 4.0, **fără browserele aprobate**. La restaurare
rămân valabile aprobările existente în acel moment. Astfel, un backup vechi nu readuce un
browser revocat. Pe alt calculator, browserele trebuie aprobate din nou.

O copie a fișierului bazei, făcută în afara aplicației, conține aprobările de la acea
dată. Dacă o pui la loc, verifică lista din Settings.

## Migrare

Conținuturile 1.0–4.0 sunt convertite automat după autentificare. Fișierul este înlocuit
atomic, după ce rezultatul a fost decriptat și comparat. Din 4.0 nu se modifică nicio
intrare. Dacă scrierea eșuează, fișierul vechi rămâne neschimbat și seiful este utilizabil.

După migrare, versiunile mai vechi ale aplicației nu mai pot deschide baza.

## Teste

`encrypted_database_security_test` acoperă migrarea din `PQCDB004`, parola greșită,
întreruperea scrierii, limita de 16, conținutul invalid, backup-ul și revocarea.
`browser_service` verifică revocarea și confirmarea parolelor.
