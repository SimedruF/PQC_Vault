# pqcwallet-bridge

Programul pornit de browser pentru extensia PQCWallet. Copiază mesajele între browser și
socketul local al aplicației. Nu le interpretează, nu deschide seiful și nu păstrează
nimic. Protocolul este descris în
[BROWSER_PROTOCOL.md](../documentation/BROWSER_PROTOCOL.md).

## Instalare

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

Chromium și Brave instalate ca snap nu pot folosi legătura.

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
care trebuie atunci adăugat în `install.sh`.

**Limită:** cheia fiind publică, oricine poate construi o extensie neîmpachetată cu același
identificator. Protecția rămâne aprobarea browserului în PQCWallet.
