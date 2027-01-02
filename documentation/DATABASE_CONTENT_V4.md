# Conținutul bazei de credențiale (versiunea 4.0)

> Baza folosește acum [versiunea 6.0](DATABASE_CONTENT_V6.md). [Versiunea 5.0](DATABASE_CONTENT_V5.md) a adăugat browserele
> aprobate. Descrierea intrărilor și a adreselor de aici rămâne valabilă, iar conținutul
> 4.0 este în continuare cel din backup-uri.

Implementat la 1 ianuarie 2027. Înlocuiește [versiunea 3.0](DATABASE_CONTENT_V3.md),
în care cheia unei intrări era numele de utilizator. Aceeași adresă de e-mail nu
putea fi folosită pe două site-uri.

## Container

Baza folosea `PQCDB004` (versiunea 4), iar backup-ul `PQCBKP03` (versiunea 3).
Structura, scrypt N=131072, r=8, p=1 și AES-256-GCM sunt identice cu `PQCDB003` și
`PQCBKP02`. Identificatorul s-a schimbat pentru ca aplicațiile mai vechi să refuze
fișierul, în loc să îi interpreteze greșit conținutul.

Un container `PQCDB004` acceptă numai conținut 4.0.

## Conținut

```text
PQCDBJSON4\n{"algorithm":"...","created_at":"...","entry_<id>":"{...}","version":"4.0"}
```

Codificarea este cea din versiunea 3.0: șiruri cu escape, chei unice în ordine
crescătoare, o singură formă validă. Payload-ul de backup are prefixul
`PQCBKJSON3\n` și `backup_version` 3.

`<id>` are 128 de biți aleatorii, scriși ca 32 de caractere hexazecimale mici.
Identificatorul nu se schimbă la editare.

Fiecare intrare are exact aceste câmpuri:

| Câmp | Conținut |
|---|---|
| `title` | numele afișat; nu poate fi gol |
| `username` | utilizatorul; nu poate fi gol, se poate repeta |
| `email` | opțional |
| `origins` | adresele exacte, câte una pe linie, maximum 50 |
| `unconfirmed_address` | adresa veche care nu a putut fi convertită |
| `notes` | text liber, pe mai multe linii |
| `password` | parola recuperabilă |
| `encrypted_password`, `salt` | verificatorul SHA-256 al intrărilor vechi |
| `created_at`, `last_used` | secunde Unix sau `Never` |

## Adrese

Adresele sunt păstrate ca origine: schemă, gazdă și port, de exemplu
`https://exemplu.test`. Normalizarea folosește biblioteca `ada` 4.1.1
(`third_party/ada`), care urmează standardul WHATWG URL.

- Este acceptat numai `https`. `exemplu.test` devine `https://exemplu.test`.
- Calea și parametrii sunt eliminați.
- Numele internaționale devin punycode, deci literele asemănătoare din alt alfabet
  sunt vizibile.
- Sunt refuzate adresele cu `@`, `\`, spații sau forme numerice prescurtate și
  cuvintele simple fără schemă.
- Căutarea după site compară originea completă. Un subdomeniu, alt port sau un
  domeniu care conține adresa nu se potrivesc.

## Migrare

Conținuturile 1.0–3.0 sunt convertite automat după autentificarea containerului.
Fișierul este înlocuit atomic, după ce rezultatul a fost decriptat și comparat.

- `website` exact devine adresă, iar titlul devine numele site-ului. Dacă adresa
  veche conținea mai mult decât originea, textul ei este păstrat în `notes`.
- Alt text, inclusiv `http://`, este păstrat în `unconfirmed_address`. Interfața îl
  arată ca „Address to confirm” și cere corectarea lui la editare.
- Dacă ceva nu poate fi convertit complet, originalul criptat este păstrat ca
  `<baza>.recovery`, ca în versiunea 3.0.
- Dacă scrierea eșuează, fișierul vechi rămâne neschimbat și seiful este utilizabil.

Backup-urile `PQCBKP01` și `PQCBKP02` rămân restaurabile și nu sunt rescrise.

Regulile pentru parole recuperabile și riscurile lor sunt neschimbate față de
[versiunea 3.0](DATABASE_CONTENT_V3.md#parolele-din-seif).

## Teste

`encrypted_database_security_test` acoperă zece intrări cu același utilizator pe
site-uri diferite (repornire, schimbarea parolei, backup și restaurare), adrese
înșelătoare, migrarea din fiecare format vechi, întreruperea scrierii și conținut
autentificat, dar invalid. `database_backup_security_test` restaurează fiecare
format vechi de backup. Fuzzing-ul verifică și stabilitatea normalizării adreselor.
