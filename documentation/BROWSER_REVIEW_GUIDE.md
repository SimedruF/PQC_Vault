# Ghid pentru revizuirea independentă a integrării cu browserul

Redactat la 1 ianuarie 2027. Revizuirea **nu a fost făcută**. Testele și verificările
autorului nu o înlocuiesc. Până atunci, numai pentru conturi cu importanță mică.

Citește întâi [modelul de amenințare](BROWSER_THREAT_MODEL.md) și
[protocolul](BROWSER_PROTOCOL.md).

## Cod de revizuit, în ordinea importanței

| Fișiere | Întrebări |
|---|---|
| `browser_extension/src/background.js`, `page.js` | Poate o pagină să obțină parola altui site, să declanșeze completarea sau să păcălească verificarea vizibilității? |
| `src/BrowserService.cpp` | Poate un browser neaprobat sau revocat să obțină ceva? Este adresa verificată pe fiecare cale? Pot fi ocolite aprobarea sau limitele? |
| `browser_extension/src/capture.js`, `typed.js` | Ajunge parola tastată în altă parte decât în memoria extensiei și PQCWallet? Poate fi salvată la alt site? |
| `src/BrowserServer.cpp`, `src/BridgeMain.cpp` | Permisiunile socketului, dosarele modificabile de un snap, curse, blocaje, secrete rămase în memorie |
| `src/BrowserProtocol.cpp`, `src/CsvImport.cpp` | Intrări ostile, limite, consum de memorie |
| `src/WebOrigin.cpp` | Două adrese diferite pot ajunge egale? |
| `src/EncryptedDatabase.cpp`, browserele aprobate | Aprobări readuse din copii vechi, scriere întreruptă |
| `browser_bridge/install.sh` | Legături simbolice, dezinstalare completă |

## Limite cunoscute

- Un script din pagina reală poate citi parola după completare.
- Un element opac cu `pointer-events: none` poate acoperi câmpul fără să fie observat.
- Jetonul este păstrat necriptat în profilul browserului. Un program al aceluiași utilizator
  îl poate citi.
- Identificatorul extensiei neîmpachetate poate fi copiat. Protecția este aprobarea în
  aplicație.
- JavaScript nu permite ștergerea garantată a parolelor din memorie.

## Reproducere

Comenzile sunt în [SECURITY_TESTING.md](SECURITY_TESTING.md). Folosește numai date sintetice
și un director separat pentru aplicație. Raportează problemele în privat autorului, cu
pașii de reproducere, nu într-un issue public.
