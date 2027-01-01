# Blocarea sesiunii

Implementată la 1 ianuarie 2027. Este pasul 2 din planul pentru extensia de browser și
nu schimbă niciun format de fișier.

## Când se blochează

| Cauză | Cum este detectată |
|---|---|
| Manual | butonul „Lock”, meniul File sau Ctrl+L |
| Inactivitate | nicio tastă, niciun clic, nicio mișcare a mouse-ului în fereastra aplicației; implicit 10 minute |
| Blocarea ecranului (Linux) | semnalul D-Bus `ActiveChanged` al desktopului sau `Lock` de la logind |
| Suspendare (Linux) | semnalul `PrepareForSleep` de la logind |
| Suspendare, fără D-Bus | diferența dintre ceasul care include suspendarea și cel care nu o include; blocarea are loc la revenire |

Durata se alege în Settings, între 1 și 120 de minute, și se păstrează în
`settings.conf` ca `autoLockMinutes`. O valoare invalidă devine 10. Blocarea automată nu
poate fi dezactivată.

Pe Linux, aplicația cere logind să amâne suspendarea până când secretele sunt șterse.
Logind limitează această amânare (implicit 5 secunde).

Aplicația minimizată nu desenează nimic, dar verifică în continuare condițiile de
blocare, de patru ori pe secundă.

## Ce se întâmplă la blocare

- `EncryptedDatabase::lock()` șterge parola master și conținutul decriptat. Orice cerere
  ulterioară este refuzată, chiar dacă altă componentă mai păstrează obiectul. Serverul
  pentru extensie trebuie să se bazeze pe această regulă.
- Arhiva deschisă, previzualizările, formularele, dialogurile și textul reținut de Dear
  ImGui sunt șterse. **Textul nesalvat se pierde.**
- Parola copiată din seif este scoasă din clipboard, dacă se mai află acolo.
- Ecranul de autentificare arată motivul și contul. Titlul ferestrei arată
  „Locked” sau „Unlocked”.

`SecureAlloc.cpp` suprascrie fiecare bloc de memorie C++ înainte de eliberare. Astfel sunt
acoperite și copiile temporare lăsate de `std::string` când crește. În build-urile cu
AddressSanitizer rămân operatorii standard, ca verificările lui să funcționeze.

## O singură instanță

Aplicația blochează `.pqcwallet.lock` din directorul din care rulează, adică lângă
`users/` și `archives/`. A doua instanță din același director afișează un mesaj și nu
deschide seiful. Sistemul eliberează blocarea și după o oprire neașteptată; fișierul
rămâne pe disc, gol.

## Teste

- `session_lock`: toate cererile după blocare, căutarea secretelor în memoria
  procesului (Linux, fără ASan), temporizatorul cu ceasuri simulate, instanța unică.
- `system_lock_monitor`: semnale simulate pe o magistrală D-Bus privată.

## Limite

- Memoria scrisă în swap sau în imaginea de hibernare nu este ștearsă. Criptarea discului
  reduce acest risc.
- Managerii de clipboard, de exemplu Klipper din KDE, pot păstra parola copiată în
  istoricul lor, unde aplicația nu o poate șterge.
- Biblioteca GLFW și serverul grafic pot păstra copii ale textului din clipboard.
- Cât timp seiful este deschis, un program al aceluiași utilizator îi poate citi memoria.
- Pe Windows și macOS blocarea ecranului nu este detectată; rămân inactivitatea și
  suspendarea. Aceste variante nu au fost compilate sau testate.
