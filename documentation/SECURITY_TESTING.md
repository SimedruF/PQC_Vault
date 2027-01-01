# Testare automată de securitate

## Acoperire

Suita conține 23 de teste CTest pe Linux; `system_lock_monitor` cere libdbus și
`dbus-run-session`. Pe lângă fluxurile criptografice și tranzacționale
existente, sunt verificate acum:

- parsarea structurală a formatelor de utilizator V1–V6;
- arhivele, bazele de date și backup-urile în versiunile vechi și noi: trunchiate,
  supradimensionate, cu date suplimentare sau cu alți parametri scrypt;
- migrarea automată la formatele noi, inclusiv întreruptă sau cu parolă greșită;
- arhive cu fișiere goale și cu un fișier reprezentativ de 8 MiB;
- limite de 64 MiB pentru fișierul utilizatorului, 16 MiB per componentă,
  512 MiB per intrare de arhivă și 1 GiB per container criptat;
- scrierea și înlocuirea atomică, inclusiv erorile simulate înainte de publicare;
- [blocarea sesiunii](SESSION_LOCK.md): cereri refuzate, memorie ștearsă, semnale de
  sistem simulate și instanța unică;
- [conexiunea cu browserul](BROWSER_PROTOCOL.md): mesaje refuzate, aprobare, potrivirea
  exactă a site-ului, limite, blocare, jurnal și socketul local;
- [`pqcwallet-bridge`](../browser_bridge/README.md): programul real, pornit ca de browser,
  și instalarea într-un HOME temporar, inclusiv `install.sh`, care nu atinge datele;
- [extensia](../browser_extension/README.md), într-un browser real fără fereastră, pe pagini
  normale și ostile, inclusiv salvarea, generarea și un bridge
  care cade sau răspunde greșit. Cere Node.js și Chrome, Chromium sau Brave. Testul Firefox
  cere `geckodriver` și înlocuiește PQCWallet cu date sintetice. Dacă lipsește browserul,
  testul este omis local și eșuează în CI;
- permisiunile și regulile sursei extensiei (`browser_extension_policy`);
- [importul CSV](CSV_IMPORT.md): formate, duplicate, limite și întreruperea scrierii;
- [compresia arhivelor](ARCHIVE_FORMAT_V4.md): recuperarea exactă, date malițioase, anulare,
  întreruperea scrierii și migrarea `PQCENC03`.

`FormatValidation` este folosit de fluxurile reale de încărcare înainte de
operațiile criptografice costisitoare și de același harness libFuzzer. Astfel,
fuzzing-ul nu testează o copie simplificată a parserului. Mesajele browserului au un
harness separat, `browser_protocol_fuzz`, cu corpusul din `fuzz/browser_corpus/`,
importul CSV, `csv_import_fuzz`, cu `fuzz/csv_corpus/`, iar conținutul decriptat al
arhivelor, `archive_content_fuzz`, cu `fuzz/archive_corpus/`.

## Teste normale

Din rădăcina proiectului:

```bash
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build -j2
ctest --test-dir build --output-on-failure
```

## AddressSanitizer și UndefinedBehaviorSanitizer

Debug:

```bash
cmake --preset linux-sanitized-debug
cmake --build --preset linux-sanitized-debug
ctest --preset linux-sanitized-debug
```

Release:

```bash
cmake --preset linux-sanitized-release
cmake --build --preset linux-sanitized-release
ctest --preset linux-sanitized-release
```

Preseturile activează oprirea imediată la prima constatare ASan/UBSan și
detectarea scurgerilor de memorie.

## Fuzzing local

Este necesar Clang cu libFuzzer. Se folosește un corpus de lucru temporar pentru
ca libFuzzer să nu scrie cazurile descoperite peste corpusul inițial din proiect:

```bash
cmake --preset linux-fuzz
cmake --build --preset linux-fuzz
fuzz_work_corpus="$(mktemp -d)"
cp -R fuzz/corpus/. "$fuzz_work_corpus/"
build/linux-fuzz/format_parser_fuzz "$fuzz_work_corpus" \
  -runs=20000 -max_len=1048576 -timeout=10
mkdir -p build/fuzz-browser-corpus build/fuzz-csv-corpus build/fuzz-archive-corpus
cp -R fuzz/browser_corpus/. build/fuzz-browser-corpus/
cp -R fuzz/csv_corpus/. build/fuzz-csv-corpus/
cp -R fuzz/archive_corpus/. build/fuzz-archive-corpus/
build/linux-fuzz/browser_protocol_fuzz build/fuzz-browser-corpus -runs=100000 -max_len=70000
build/linux-fuzz/csv_import_fuzz build/fuzz-csv-corpus -runs=100000 -max_len=65536
build/linux-fuzz/archive_content_fuzz build/fuzz-archive-corpus -runs=300000 -max_len=65536
```

Pentru o campanie mai lungă se elimină `-runs=20000` și se oprește manual
procesul. Orice crash este o eroare de securitate care trebuie rezolvată înainte
de publicare.

## CI și Windows

`.github/workflows/security-ci.yml` rulează la fiecare push și pull request:

1. toate testele Linux în Debug și Release cu ASan/UBSan;
2. extensia, în Chrome și în Firefox;
3. cele patru fuzzere: 20.000 de execuții pentru formate, câte 100.000 pentru protocol și CSV,
   300.000 pentru conținutul arhivelor;
4. build Release Windows cu dependențe statice și toate testele CTest, inclusiv
   `atomic_file_integrity` care exercită `MoveFileExW`;
5. jobul agregat `Security gate`, care eșuează dacă oricare dintre celelalte
   joburi nu reușește.

În setările repository-ului GitHub, `Security gate` trebuie configurat ca
required status check pentru ramura protejată. Fără această regulă externă,
workflow-ul semnalează eroarea, dar GitHub poate permite în continuare merge-ul.

Prima execuție Windows trebuie urmărită în GitHub Actions; mediul Linux local nu
poate valida apelurile Win32 reale.
