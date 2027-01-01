# Formatul fișierelor utilizatorilor V6

Fișierele noi din `users/` folosesc formatul V6, `PQCUSR06`. Față de
[V5](USER_FORMAT_V5.md), V6 mărește costul scrypt, scrie parametrii în antet,
înlocuiește pasul XOR cu KEM + KDF + AEAD și autentifică antetul. Toate numerele
sunt unsigned, big-endian.

## Antet (44 de octeți)

| Offset | Dimensiune | Câmp | Valoare |
|---:|---:|---|---|
| 0 | 8 | magic ASCII | `PQCUSR06` |
| 8 | 4 | versiune | 6 |
| 12 | 8 | lungimea totală a fișierului | |
| 20 | 4 | KDF | 1 (scrypt) |
| 24 | 8 | N | 131072 |
| 32 | 4 | r | 8 |
| 36 | 4 | p | 1 |
| 40 | 4 | număr de componente | 9 |

Urmează nouă componente, fiecare precedată de lungimea ei pe 64 de biți:

| # | Componentă | Octeți |
|---:|---|---:|
| 1 | salt | 32 |
| 2 | nonce pentru cheia secretă ML-KEM | 12 |
| 3 | nonce pentru parolă | 12 |
| 4 | ciphertext ML-KEM-768 | 1088 |
| 5 | cheie publică ML-KEM-768 | 1184 |
| 6 | cheie secretă ML-KEM criptată | 2400 |
| 7 | parolă criptată | multiplu de 256 |
| 8 | tag GCM al cheii secrete | 16 |
| 9 | tag GCM al parolei | 16 |

## Construcție

```text
master       = scrypt(parolă, salt, N=131072, r=8, p=1)
K_sk         = HKDF-SHA256(master, salt, eticheta 1)
(ct, ss)     = ML-KEM-768.Encaps(pk)
K_parolă     = HKDF-SHA256(ss, salt, eticheta 2)
AAD          = toți octeții de la începutul fișierului până la finalul
               componentei 5, inclusiv lungimile
componenta 6 = AES-256-GCM(K_sk, nonce 2, sk, AAD)
componenta 7 = AES-256-GCM(K_parolă, nonce 3, bloc, AAD)
bloc         = lungimea parolei (u32) || parola || zerouri până la un multiplu
               de 256 de octeți
```

Etichetele HKDF sunt constante publice, în ASCII:

1. `PQCWallet/user/v6/ml-kem-secret-key`
2. `PQCWallet/user/v6/password`

- AAD leagă antetul, saltul, nonce-urile, ciphertextul KEM și cheia publică de
  datele criptate: nu pot fi înlocuite separat.
- Blocul completat ascunde lungimea exactă a parolei, vizibilă în V1-V5.
- Un ciphertext ML-KEM greșit produce un secret pseudoaleator, nu o eroare;
  eșecul este detectat de AES-GCM.

## Parsare

Limitele din V5 rămân: 64 MiB per fișier, 16 MiB per componentă, fără componente
goale și fără date suplimentare. Este acceptat exact un set de parametri scrypt.
Un antet modificat nu poate cere nici un cost mai mic, nici memorie excesivă.

## Migrare

V1-V5 rămân citibile. După verificarea completă a parolei, fișierul V6 este
construit în memorie, decriptat și comparat, apoi publicat atomic. Dacă migrarea
eșuează, autentificarea continuă, fișierul vechi rămâne neschimbat, iar migrarea
este reîncercată la următoarea autentificare. O parolă greșită nu scrie nimic.

Versiunile aplicației anterioare V6 nu pot citi fișierele migrate.

## Ce protejează

Securitatea fișierului depinde de parolă și de scrypt. Cheia secretă ML-KEM este
în același fișier, deci ML-KEM nu adaugă protecție împotriva ghicirii offline a
parolei. Creșterea lui N de la 32768 la 131072 mărește de 4 ori munca și memoria
per încercare; nu compensează o parolă slabă.

Testele sunt în `password_manager_gcm_test` și `format_validation_security_test`.
