# Conținutul bazei de credențiale (versiunea 3.0)

> Format istoric, citit numai pentru migrare. Formatul curent este
> [versiunea 4.0](DATABASE_CONTENT_V4.md).

Implementat la 1 ianuarie 2027. Documentul descrie datele din interiorul
containerului `PQCDB003`, după decriptare. Containerul, parametrii scrypt și
AES-256-GCM nu s-au schimbat.

## De ce o versiune nouă

Conținutul vechi era JSON scris fără escape. Un caracter `"`, `\`, `{` sau `}`
într-un câmp putea face ilizibile înregistrările la reîncărcare. În plus, baza
păstra numai SHA-256(parolă + salt), deci seiful nu putea afișa parolele.

## Codificare

```text
PQCDBJSON3\n{"algorithm":"...","created_at":"...","user_<nume>":"{...}","version":"3.0"}
```

- Prefixul `PQCDBJSON3\n` marchează conținutul nou. Conținutul vechi începe
  direct cu `{`.
- Valorile sunt șiruri cu escape. Fiecare înregistrare este un obiect codificat
  la fel, inclus ca șir.
- Există o singură formă validă: chei unice, în ordine crescătoare, fără spații,
  fără date în plus. Parserul refuză orice altceva.
- Numele, adresa de e-mail și site-ul acceptă orice caracter, în afară de cele de
  control.

Backup-ul folosește aceeași codificare, cu prefixul `PQCBKJSON2\n` și
`backup_version` 2, în containerul `PQCBKP02`.

Aplicațiile mai vechi nu pot citi conținutul nou.

## Parolele din seif

Parola fiecărei intrări noi este păstrată în câmpul `password`, în interiorul
bazei criptate, ca să poată fi afișată și copiată.

- **Intrări vechi:** au numai hash-ul, din care parola nu poate fi recuperată.
  Rămân disponibile pentru verificare până când parola este introdusă din nou
  prin `Edit User`.
- **Clipboard:** este golit după 30 de secunde sau la închiderea ferestrei. Un
  manager de clipboard poate păstra totuși o copie în istoric.
- **Consecință:** cine are parola master sau acces la sesiunea deschisă poate
  citi toate parolele din seif. Înainte putea obține numai hash-urile. Același
  lucru este valabil pentru un backup și cheia lui.

## Migrare

1. Containerul este autentificat cu parola master.
2. Conținutul vechi este citit și convertit.
3. Dacă recitirea nu reproduce exact conținutul vechi, fișierul criptat original
   este păstrat ca `<baza>.recovery`. Dacă această copie nu poate fi scrisă, baza
   nu este deschisă și nu se modifică nimic.
4. Conținutul nou este scris atomic.

Copia `.recovery` rămâne criptată cu parola master folosită la migrare. Schimbarea
parolei nu o recriptează, iar aplicația nu o șterge. Șterge-o manual după ce ai
verificat datele.

Backup-urile vechi rămân restaurabile și nu sunt rescrise.

## Teste

`encrypted_database_security_test` și `database_backup_security_test` acoperă
caracterele speciale, conversia conținutului vechi, copia `.recovery`, intrările
fără parolă recuperabilă și refuzul codificărilor necanonice. Fuzzing-ul verifică
și parserul JSON (`fuzz/corpus/escaped_json`).
