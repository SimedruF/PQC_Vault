# Extensia de browser: model de amenințare

Redactat la 1 ianuarie 2027. Serverul local, bridge-ul și extensia sunt implementate. Protocolul este descris în
[BROWSER_PROTOCOL.md](BROWSER_PROTOCOL.md).

## Ce protejăm

1. Parola master și fișierele seifului: nu ajung niciodată în browser.
2. Parolele site-urilor: ajung numai pe site-ul potrivit, la cererea utilizatorului.
3. Lista conturilor: browserul află numai conturile paginii curente.
4. Cardurile: numărul complet pleacă numai după aprobare în PQCWallet, de fiecare dată.

## Amenințări

| Amenințare | Măsură | Risc rămas |
|---|---|---|
| Site fals sau adresă asemănătoare | HTTPS; potrivire exactă de schemă, gazdă și port, verificată în PQCWallet | Utilizatorul poate accepta manual o adresă greșită |
| Magazin fals care cere un card | Aprobare obligatorie în PQCWallet, cu adresa afișată | Cardul merge pe orice site: dacă utilizatorul aprobă o adresă falsă, cardul este pierdut |
| Câmpuri de card ascunse lângă cele vizibile | Sunt completate numai câmpurile vizibile și accesibile | Detectarea vizibilității nu este perfectă |
| CVV tratat ca parolă | Câmpurile CVV și numărul cardului nu sunt salvate și nu primesc parole | Un câmp fără niciun indiciu în nume sau etichetă nu este recunoscut |
| Script ostil în pagina reală | Completare numai la acțiunea utilizatorului, un singur cont | Scriptul poate citi parola sau cardul după completare |
| Iframe de pe alt site | Fără completare în iframe-uri cu altă origine, cu excepția cardurilor în cadrele unui procesator din lista fixă | Unele login-uri legitime și formularele altor procesatori nu vor merge |
| Cadru care imită un procesator | Adresa este citită din cadru, în codul izolat, și comparată cu lista; cadrul trebuie să fie direct în pagină | Dacă procesatorul este compromis, cardul este pierdut |
| Magazin fals cu un cadru real al procesatorului | Aprobarea arată magazinul și procesatorul | Cardul ajunge la procesator, dar plata poate fi a altcuiva. Extensia nu vede dacă pagina acoperă sau face transparent cadrul |
| Cadru care cere mai mult decât are nevoie | Fiecare cadru primește numai datele câmpurilor lui vizibile; toate trebuie să aibă aceeași adresă | Un cadru cu toate câmpurile primește tot cardul, fără CVV |
| Clickjacking, câmpuri ascunse | Alegerea contului în popup-ul extensiei; câmpurile invizibile sunt ignorate | Detectarea vizibilității nu este perfectă |
| Redirecționare în timpul completării | Adresa este reverificată înainte de completare | Interval foarte scurt între verificare și completare |
| Altă extensie | Manifestul acceptă numai identificatorul extensiei PQCWallet; browserul este aprobat în aplicație | Identificatorul poate fi copiat de o extensie neîmpachetată; o extensie cu acces la pagină poate citi câmpurile completate |
| Pagină care provoacă salvări | Numai după tastare și clic reale; întrebarea apare în popup, iar înlocuirea cere aprobare în aplicație | O pagină poate face să apară întrebarea pentru date alese de ea |
| Parolă tastată, nesalvată încă | Numai în memoria browserului, maximum 10 minute (60 pentru una generată) | Cine poate citi memoria browserului o vede |
| Export CSV din browser | Avertisment, previzualizare și ștergerea fișierului la cerere | Copii în backup-uri, sincronizare sau pe disc după ștergere |
| Pagină care trimite mesaje extensiei | Adresa vine de la browser, nu din pagină; fără mesaje externe | Defecte în extensie sau în browser |
| Alt utilizator al calculatorului | Linux: director 0700, socket 0600, `SO_PEERCRED`. Windows: pipe accesibil numai utilizatorului, cu proprietarul verificat de bridge | Administratorul are oricum acces |
| Browser snap care modifică directorul socketului | Fără legături simbolice; socketul snap există numai după instalare | Un browser compromis poate imita aplicația față de propria extensie |
| Jeton furat din profilul browserului | Revocare în Settings; opțional, confirmarea fiecărei parole | Fără confirmare, jetonul dă acces la parole cât timp seiful este deblocat. Pentru carduri dă numai numele, ultimele 4 cifre și expirarea |
| Program ostil al aceluiași utilizator | Aprobare, jeton, limitarea cererilor, blocare automată | **Neacoperit:** poate citi jetonul din profilul browserului sau memoria aplicației și poate opri confirmarea din `config/settings.conf` |
| Calculator nesupravegheat | [Blocare automată](SESSION_LOCK.md) și ștergerea secretelor | Intervalul până la blocare (implicit 10 minute) |
| Mesaje malformate sau prea mari | Parser strict, limite, timp maxim, fuzzing | Defecte necunoscute |
| Actualizare ostilă a extensiei | Cod inclus local, fără resurse externe, permisiuni minime | Compromiterea contului de publicare |

## Măsuri în extensie

- Fără acces permanent la pagini: implicit numai `activeTab`. Accesul la toate paginile
  HTTPS este opțional și servește iconiței și întrebării despre salvare.
- Accesul la cadrele unui procesator este cerut separat, din popup, numai pentru adresele lui,
  și poate fi retras din opțiuni.
- Popup-ul este singurul loc unde se alege un cont. Iconița din pagină doar îl deschide.
- Codul care completează rulează izolat de scripturile paginii. Parola este trimisă numai
  documentului verificat, nu tuturor cadrelor din pagină.
- Câmpurile și adresa sunt reverificate după fiecare eveniment la care pagina poate reacționa.
- Un formular care trimite la altă adresă cere confirmare; unul fără HTTPS este refuzat.
- Întrebarea despre salvare apare numai în popup și arată adresa. Parola tastată nu este
  trimisă popup-ului și nu este scrisă pe disc.
- Jetonul nu este accesibil codului care rulează în pagini.

Detaliile și limitele sunt în [browser_extension/README.md](../browser_extension/README.md).

## Criptografie

Canalul rămâne pe același calculator și este protejat de permisiunile sistemului
de operare. Nu există trafic de rețea de capturat, deci nu se aplică scenariul
„harvest now, decrypt later” și nu este necesar un schimb de chei. Un strat
suplimentar de criptare nu ar opri un program al aceluiași utilizator.

Jetonul de asociere are 256 de biți aleatorii. PQCWallet păstrează numai SHA-256 al
lui, în seiful criptat, ceea ce este suficient pentru o valoare aleatorie, nu și pentru o parolă.

## Concluzie

Extensia reduce riscul de phishing și de reutilizare a parolelor, dar mărește
suprafața de atac. Până la un audit independent, numai pentru conturi cu
importanță mică și un card virtual cu limită mică.
