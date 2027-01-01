# Formatul arhivelor V4

Arhivele noi din `archives/` folosesc `PQCENC04`. Față de `PQCENC03`, conținutul are o
setare de compresie, fișierele pot fi comprimate, iar numerele sunt big-endian și nu mai
depind de calculator. Protecția este aceeași: o cheie derivată din parolă. Arhivele nu
folosesc ML-KEM.

## Container

| Offset | Dimensiune | Câmp | Valoare |
|---:|---:|---|---|
| 0 | 8 | magic ASCII | `PQCENC04` |
| 8 | 4 | versiune | 4 |
| 12 | 4 | KDF | 1 (scrypt) |
| 16 | 8 | N | 131072 |
| 24 | 4 | r | 8 |
| 28 | 4 | p | 1 |
| 32 | 4 | lungimea saltului | 32 |
| 36 | 4 | lungimea nonce-ului | 12 |
| 40 | 4 | lungimea tagului | 16 |
| 44 | 8 | lungimea ciphertextului | |
| 52 | 32 | salt | aleator la fiecare salvare |
| 84 | 12 | nonce | aleator la fiecare salvare |
| 96 | | ciphertext, apoi tag | AES-256-GCM |

Primii 96 de octeți sunt autentificați ca AAD. Containerul are cel mult 1 GiB.

## Conținutul criptat

| Câmp | Octeți | Valori |
|---|---:|---|
| compresie | 1 | 0 oprită, 1 rapidă, 2 maximă |
| număr de fișiere | 4 | cel mult 1000 |

Apoi, pentru fiecare fișier, în ordinea numelor:

| Câmp | Octeți | Reguli |
|---|---:|---|
| lungimea numelui, nume | 4 + n | cel mult 1024; fără căi sau nume echivalente |
| metodă | 1 | 0 necomprimat, 1 zstd |
| dimensiune originală | 8 | cel mult 512 MiB |
| dimensiune stocată | 8 | egală cu originalul la metoda 0, mai mică la metoda 1 |
| date | | |
| lungime, dată | 4 + n | cel mult 64 |
| lungime, SHA-256 al originalului (hex) | 4 + n | cel mult 128 |

Parserul acceptă numai ce poate produce aplicația. Refuză date în plus, nume în altă
ordine, valori necunoscute și cadre zstd care nu au exact dimensiunea declarată.

## Compresia

- Setarea aparține fiecărei arhive și se află în partea criptată. Se schimbă din fereastra
  arhivei, cu „Compression”. Se aplică fișierelor adăugate de atunci înainte și, la
  cerere, celor existente.
- „Fast” este zstd 3, iar „Maximum”, zstd 19. Un fișier care nu se micșorează este păstrat
  necomprimat.
- Fiecare fișier este comprimat separat. Înainte de salvare este decomprimat și comparat cu
  originalul.
- La decomprimare, memoria este limitată de dimensiunea declarată și verificată, cel mult
  512 MiB, câte un fișier pe rând.
- Memoria de lucru a zstd este suprascrisă la eliberare.

**Risc rezidual:** criptarea nu ascunde dimensiunea. Cu compresie, dimensiunea arhivei
arată și cât de comprimabil este conținutul. Cine poate introduce fișiere alese de el și
observa dimensiunea după fiecare salvare află mai mult, dar fișierele comprimate separat
limitează acest efect. Pentru date la care contează, alege „Off”.

## Migrarea

La deschiderea unei arhive `PQCENC02` sau `PQCENC03`, după autentificare, fișierele sunt
comprimate cu „Fast”. Noua arhivă este decriptată și comparată, apoi o înlocuiește atomic pe
cea veche. La orice eroare, fișierul vechi rămâne și poate fi folosit. `PQCENC01` nu are
autentificare, deci trece la V4 numai la următoarea salvare.

La schimbarea parolei master, arhivele vechi trec la V4 fără recomprimare.

Versiunile mai vechi ale aplicației nu pot citi `PQCENC04`.
