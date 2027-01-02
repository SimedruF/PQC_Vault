# Îmbunătățiri de Securitate PQC Wallet - Versiunea 2.0

> Notă istorică: secțiunile până la „Starea curentă” descriu trecerea de la V1 la
> V2 și nu implementarea de azi. Aplicația scrie formatul V6 cu ML-KEM-768 și
> nonce-uri AES-GCM independente; V1–V5 sunt păstrate numai pentru autentificare
> și migrare automată. Vezi `USER_FORMAT_V5.md`.

## Problema identificată
Versiunea anterioară a PQC Wallet avea următoarele vulnerabilități:
- Cheia secretă Kyber era stocată în clar în fișierul .enc
- Parola era criptată doar cu XOR simplu
- Fișierele puteau fi decriptate de oricine cu acces la ele
- Nu exista autentificare sau verificare de integritate

## Soluțiile implementate

### 1. Protecție la nivel de sistem de fișiere
```bash
# Permisiuni restrictive pentru directorul users
chmod 700 users/

# Permisiuni restrictive pentru fișierele .enc
chmod 600 users/*.enc
```

### 2. Criptare multi-nivel îmbunătățită

#### Structura nouă a fișierului (Versiunea 2):
```
[Version: uint32_t] - Versiunea formatului (2)
[Salt: 32 bytes] - Salt aleator pentru derivarea cheii
[IV: 16 bytes] - Vector de inițializare pentru AES
[Ciphertext: variable] - Kyber768 KEM ciphertext
[Public Key: variable] - Kyber768 cheia publică
[Encrypted Secret Key: variable] - Cheia secretă criptată cu AES-256-GCM
[Encrypted Password: variable] - Parola dublu criptată
[Auth Tags: 32 bytes] - Tag-uri de autentificare (2x16 bytes)
```

#### Algoritmul de criptare îmbunătățit:

1. **Derivarea cheii din parolă**:
   ```
   Scrypt(password, salt, N=32768, r=8, p=1) → derived_key (256-bit)
   ```

2. **Protecția cheii secrete Kyber**:
   ```
   AES-256-GCM(secret_key, derived_key, IV) → encrypted_secret_key + tag1
   ```

3. **Criptarea dublă a parolei**:
   ```
   XOR(password, kyber_shared_secret) → temp_encrypted
   AES-256-GCM(temp_encrypted, derived_key, IV) → final_encrypted + tag2
   ```

### 3. Verificare de integritate și autentificare
- Folosește AES-GCM care oferă atât criptare, cât și autentificare
- Tag-uri de autentificare separate pentru cheia secretă și parolă
- Verificarea integrității eșuează dacă fișierul a fost modificat

### 4. Parametri de securitate îmbunătățiți

#### Scrypt pentru derivarea cheii:
- **N=32768**: Factor de cost (memorie și timp)
- **r=8**: Dimensiunea blocului
- **p=1**: Factor de paralelizare
- **Salt=32 bytes**: Salt aleator unic pentru fiecare utilizator

#### AES-256-GCM:
- **Cheie=256 bits**: Derivată din parolă cu Scrypt
- **IV=128 bits**: Vector de inițializare aleator
- **Tag=128 bits**: Tag de autentificare pentru verificarea integrității

### 5. Compatibilitate retroactivă
- Detectarea automată a formatului vechi (versiunea 1)
- Funcție `VerifyPasswordLegacy()` pentru fișierele vechi
- Unealta de migrare pentru actualizarea utilizatorilor existenți

## Beneficiile de securitate

### Înainte (Versiunea 1):
❌ Cheia secretă în clar
❌ Criptare XOR simplă
❌ Fără verificare de integritate
❌ Fără protecție împotriva modificării fișierelor
❌ Vulnerabil la atacuri offline

### După (Versiunea 2):
✅ Cheia secretă criptată cu AES-256-GCM
✅ Criptare dublă (Kyber + AES)
✅ Verificare de integritate cu tag-uri de autentificare
✅ Protecție împotriva modificării fișierelor
✅ Parametri Scrypt puternici împotriva atacurilor de forță brută
✅ Permisiuni restrictive la nivel de sistem de fișiere

## Testarea securității

### Încercare de decriptare cu vechile unelte:
```bash
$ ./extract_password
Aborted (core dumped)

$ ./analyze_user
terminate called after throwing an instance of 'std::bad_alloc'
```

### Verificarea permisiunilor:
```bash
$ ls -la users/
drwx------  2 simedruf simedruf 4096 Jul 13 11:45 .
-rw-------  1 simedruf simedruf 4828 Jul 13 11:45 simedruf.enc
```

## Migrarea utilizatorilor existenți

Migrarea la V6 este automată, după o autentificare reușită, prin scriere
atomică. Nu este necesar un instrument separat.

## Recomandări suplimentare

### Pentru securitate maximă:
1. **Criptarea discului**: Folosiți FileVault (macOS), BitLocker (Windows), sau LUKS (Linux)
2. **Backup-uri criptate**: Stocați backup-urile într-un mod criptat separat
3. **Parole puternice**: Folosiți parole complexe și unice
4. **Actualizări regulate**: Mențineți sistemul și aplicația actualizate

### Pentru dezvoltatori:
1. **Audit de securitate**: Efectuați audituri de securitate regulate
2. **Testare de penetrare**: Testați rezistența la atacuri
3. **Logging de securitate**: Implementați logging pentru încercările de acces
4. **Rate limiting**: Implementați limitări pentru încercările de logare

## Starea curentă

### Algoritmi folosiți

| Componentă | Format | Construcție |
|---|---|---|
| Cont utilizator | V6, `PQCUSR06` | scrypt + HKDF → AES-256-GCM; ML-KEM-768 + HKDF → AES-256-GCM |
| Arhive | [`PQCENC04`](ARCHIVE_FORMAT_V4.md) | zstd opțional, apoi scrypt → AES-256-GCM |
| Bază de date | `PQCDB006` | scrypt → AES-256-GCM |
| Backup | `PQCBKP04` | scrypt → AES-256-GCM |

`PQCENC02`, `PQCENC03` și `PQCDB002` sunt citite și rescrise automat în formatul nou după
autentificare: noul container este decriptat și comparat înainte să îl
înlocuiască atomic pe cel vechi. `PQCBKP01` rămâne restaurabil, dar fișierul de
backup nu este modificat. `PQCENC01` nu are autentificare, deci migrează numai la
următoarea salvare. Versiunile vechi ale aplicației nu pot citi formatele noi.

Arhivele, baza de date și backup-urile **nu** folosesc ML-KEM sau Kyber. Sunt
protejate simetric, cu o cheie derivată din parolă.

### Parametri

- scrypt: N=131072, r=8, p=1, aproximativ 128 MiB memorie, cheie de 256 biți;
  formatele vechi folosesc N=32768 și sunt numai citite;
- AES-256-GCM: nonce de 96 biți, tag de 128 biți;
- ML-KEM-768 (FIPS 203, categoria 3): cheie publică 1184 octeți, cheie secretă
  2400, ciphertext 1088.

Parametrii sunt ficși. Vechea setare „Security Level” nu a influențat niciodată
criptarea și a fost eliminată din interfață.

### Ce protejează și ce nu

- Datele nu depind de RSA sau ECC, deci algoritmul lui Shor nu li se aplică.
  Grover reduce teoretic marja pentru AES-256, care rămâne adecvată.
- Cheia secretă ML-KEM este stocată local, criptată cu o cheie derivată din
  parolă. ML-KEM nu adaugă protecție împotriva ghicirii offline a parolei;
  aceasta depinde de puterea parolei și de scrypt.
- ML-KEM se bazează pe Module-LWE. Nu se cunosc atacuri cuantice eficiente, dar
  aceasta este o ipoteză, nu o demonstrație.
- Aplicația nu protejează datele pe un sistem compromis în timp ce este deschisă.
- Nu există audit independent și nici validare FIPS 140-3.
