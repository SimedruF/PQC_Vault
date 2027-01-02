# Conținutul bazei de credențiale (versiunea 6.0)

Implementat la 2 ianuarie 2027. Adaugă cardurile de plată la
[versiunea 5.0](DATABASE_CONTENT_V5.md). Intrările și browserele aprobate sunt neschimbate;
regulile lor sunt descrise în [versiunea 4.0](DATABASE_CONTENT_V4.md) și în 5.0.

## Container

Baza folosește `PQCDB006` (versiunea 6), cu aceeași structură, scrypt N=131072, r=8, p=1 și
AES-256-GCM ca `PQCDB005`. Identificatorul s-a schimbat pentru ca aplicațiile mai vechi să
refuze fișierul. Un container `PQCDB006` acceptă numai conținut 6.0.

Criptarea este simetrică și nu folosește ML-KEM. Protecția datelor depinde de parola master.

## Conținut

```text
PQCDBJSON6\n{"algorithm":"...","browser_<id>":"{...}","card_<id>":"{...}","created_at":"...","entry_<id>":"{...}","version":"6.0"}
```

`<id>` are 128 de biți aleatorii, scriși ca 32 de caractere hexazecimale mici. Sunt permise
maximum 50 de carduri. Fiecare are exact aceste câmpuri:

| Câmp | Conținut |
|---|---|
| `label` | numele ales de utilizator, obligatoriu, fără caractere de control |
| `holder` | titularul, așa cum apare pe card; poate fi gol |
| `number` | 12–19 cifre, fără spații |
| `exp_month` | `01`–`12` |
| `exp_year` | `2000`–`2099` |
| `notes` | text; poate conține linii noi și tab |
| `created_at` | data adăugării, în secunde Unix |

Un conținut care nu respectă aceste reguli este refuzat, iar fișierul rămâne neschimbat.
Cifra de control (Luhn) este verificată numai la introducere, pentru ca o schimbare
ulterioară a regulii să nu blocheze accesul la bază.

## CVV și PIN

Nu există câmp pentru CVV sau PIN, iar unul adăugat în fișier este refuzat. Astfel, cine
obține seiful nu are toate datele cerute de obicei la o plată online. Aplicația nu poate
împiedica scrierea lor în note; formularul avertizează.

## Backup

Backup-ul folosește `PQCBKP04`, cu prefixul `PQCBKJSON4\n` și conținut 6.0 **fără browserele
aprobate**. La restaurare:

- din `PQCBKP04`, cardurile curente sunt înlocuite cu cele din backup;
- din `PQCBKP01`–`PQCBKP03`, care nu puteau conține carduri, cardurile curente sunt păstrate.

## Migrare

Conținuturile 1.0–5.0 sunt convertite automat după autentificare. Fișierul este înlocuit
atomic, după ce rezultatul a fost decriptat și comparat. Din 4.0 și 5.0 nu se modifică nicio
înregistrare. Dacă scrierea eșuează, fișierul vechi rămâne neschimbat și seiful este utilizabil.

După migrare, versiunile mai vechi ale aplicației nu mai pot deschide baza.

## Interfață

`Cards`, în meniul din stânga. Lista arată numai ultimele patru cifre. Numărul complet apare la
cerere, iar `Copy Number` îl șterge din clipboard după 30 de secunde, dacă nu a fost copiat
altceva între timp. Extensia de browser vede numele, ultimele 4 cifre și
expirarea; numărul complet cere aprobare ([BROWSER_PROTOCOL.md](BROWSER_PROTOCOL.md)).

## Teste

`encrypted_database_security_test` acoperă câmpurile invalide, limita de 50, întreruperea
scrierii, migrarea din `PQCDB005`, parola greșită, fișierul modificat și seiful blocat.
`database_backup_security_test` verifică restaurarea cardurilor din backup-uri noi și vechi.
Sunt folosite numai numere de test publicate.
