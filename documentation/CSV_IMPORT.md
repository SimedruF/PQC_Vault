# Importul parolelor din browser

Implementat la 1 ianuarie 2027. Se face în PQCWallet, nu în extensie: Password vault,
meniul Database, „Import from Browser”.

## Pași

1. Exportă parolele din browser ca fișier CSV:
   - Chrome: `chrome://password-manager/settings`;
   - Brave: `brave://password-manager/settings`;
   - Firefox: `about:logins`, meniul, „Export passwords”.
2. Alege fișierul și apasă „Preview”. Nimic nu este salvat încă.
3. Alege conturile și apasă „Import”.
4. Șterge fișierul CSV și oprește salvarea parolelor în browser.

**Fișierul CSV conține toate parolele în clar.** Nu îl salva într-un director sincronizat.
Ștergerea din aplicație este obișnuită: pot rămâne copii în backup-uri sau pe disc.

## Previzualizare

| Rezultat | Semnificație | Selectat implicit |
|---|---|---|
| New | contul nu există în seif | da |
| Already saved | același cont și aceeași parolă | nu se importă |
| Different password | contul există, cu altă parolă; importul o înlocuiește | nu |
| Repeated in the file | același cont apare în fișier cu altă parolă | nu |
| Cannot be imported | lipsește utilizatorul sau parola, ori textul nu este acceptat | nu se importă |

Parolele nu sunt afișate. Aplicațiile Android și adresele fără HTTPS sunt păstrate ca
adrese neconfirmate: extensia nu le completează până nu le corectezi.

## Reguli

- Coloanele sunt recunoscute după antet. Notele din Chrome și Brave sunt păstrate.
- Maximum 16 MiB și 20 000 de rânduri, UTF-8 valid, ghilimele conform RFC 4180. Un fișier
  incorect este refuzat în întregime.
- Salvarea este o singură scriere atomică: ori toate conturile selectate, ori niciunul.
- Parolele citite sunt șterse din memorie la anulare, după import și la blocare.

Testul `csv_import` acoperă formatele, duplicatele, limitele, fișierele incorecte și
întreruperea scrierii.
