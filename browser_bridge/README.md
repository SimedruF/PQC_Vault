# pqcwallet-bridge

Programul pornit de browser pentru extensia PQCWallet. Copiază mesajele între browser și
socketul local al aplicației (pe Windows, un named pipe). Nu le interpretează, nu deschide seiful și nu păstrează
nimic. Protocolul este descris în
[BROWSER_PROTOCOL.md](../documentation/BROWSER_PROTOCOL.md).

## Instalare pe Linux

`./install.sh` din rădăcina proiectului face și acest pas. Separat:

```bash
cmake --build build --target pqcwallet-bridge
./browser_bridge/install.sh              # instalează pentru utilizatorul curent
./browser_bridge/install.sh --status     # arată starea
./browser_bridge/install.sh --uninstall  # elimină tot ce a instalat
```

Programul este copiat în `~/.local/lib/pqcwallet/`, ca ștergerea directorului `build/`
să nu întrerupă legătura. Repetă instalarea după actualizarea proiectului.

Manifestul `ro.pqcwallet.bridge.json` este scris numai pentru browserele găsite:

| Browser | Director |
|---|---|
| Chrome | `~/.config/google-chrome/NativeMessagingHosts/` |
| Chromium | `~/.config/chromium/NativeMessagingHosts/` |
| Brave | `~/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts/` |
| Firefox, și ca snap | `~/.mozilla/native-messaging-hosts/` |
| Chromium snap | `~/snap/chromium/common/chromium/NativeMessagingHosts/` |
| Brave snap | `~/snap/brave/current/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts/` |

Chromium și Brave snap primesc propria copie a programului, în
`~/snap/<browser>/common/pqcwallet/`. După prima instalare, repornește PQCWallet, ca să
deschidă socketul de acolo. Detalii:
[BROWSER_PROTOCOL.md](../documentation/BROWSER_PROTOCOL.md#browsere-instalate-ca-snap).

## Instalare pe Windows

Arhiva de release conține `connect_browser.cmd`, `browser_bridge\pqcwallet-bridge.exe` și
manifestele din `windows/`. Scriptul nu cere drepturi de administrator:

```bat
connect_browser.cmd              instalează sau actualizează
connect_browser.cmd /status      arată starea
connect_browser.cmd /uninstall   elimină tot ce a instalat
```

Copiază fișierele în `%LOCALAPPDATA%\PQCWallet\browser_bridge` și scrie calea manifestului în
`HKCU\Software\<browser>\NativeMessagingHosts\ro.pqcwallet.bridge`:

| Browser | `<browser>` |
|---|---|
| Chrome, Brave | `Google\Chrome` (Brave citește cheia Chrome) |
| Chromium | `Chromium` |
| Firefox | `Mozilla` |

## Identificatorul extensiei

Browserul pornește programul numai pentru extensiile din manifest:

- Chrome, Chromium, Brave: `fbjfbfppdmjogofdlcimdomalooenobp`
- Firefox: `extension@pqcwallet.local`

Identificatorul Chromium rezultă din cheia publică de mai jos, care este câmpul `key`
din manifestul [extensiei](../browser_extension/README.md):

```text
MIIBIjANBgkqhkiG9w0BAQEFAAOCAQ8AMIIBCgKCAQEApEaufD8Evygb4K6QPKtbb2js+g9EVvuIdhtdanOMcPOyfSpJ8quEumkiKFqL/QLCck+Rl1Yva/PbP0HZiDrsXjSmdNAc2SLBRUV+3rgZ4eGGaEkEq4ubCP/nwLqhK8nJ4AtkPW2T1QcMDaEr2cF1pqtztddy+yvPIRNqvZaA+zGEq397xz+k7BsMvEL5EGG0TaMcoyEyzBFZRQkfveWDPtnxHBuKUr+OmBkcU7wsLo2ha8x6sz/zPJLOsrZezvOPJ597J5rdvGvUvmcAZTFe/C/4QM2Ay1UUUrrEk+lrQUjotw+WL970l2rnsKGZVKGTe9/V5pSr31JS3HE5HYpVHQIDAQAB
```

Cheia privată nu a fost păstrată. Ea este necesară numai pentru un pachet `.crx` propriu,
nu și pentru o extensie neîmpachetată. Chrome Web Store ar atribui alt identificator,
care trebuie atunci adăugat în `install.sh` și în `windows/chromium.json`.

**Limită:** cheia fiind publică, oricine poate construi o extensie neîmpachetată cu același
identificator. Protecția rămâne aprobarea browserului în PQCWallet.
