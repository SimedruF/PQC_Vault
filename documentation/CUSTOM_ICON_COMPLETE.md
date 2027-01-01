# Iconița PQC Wallet

Un seif de oțel albastru, cu ușă din metal periat, cifru și roată de alamă, randat 3D.

| Fișier din `assets/` | Folosire |
|---|---|
| `render_icon.py` | sursa: scena Blender |
| `pqcwallet-icon.png` (128 px) | scurtătura de dezvoltare |
| `pqcwallet-icon-256.png` | aplicația instalată cu `install.sh` |
| `pqcwallet-icon-16/32/64/256.png` | extensia de browser |
| `pqcwallet-icon.ico` | scurtătura Windows |

Dimensiunile 16 și 32 folosesc o vedere din față, mai simplă, ca să rămână lizibile.

Refacere după modificarea scenei (necesită Blender și ImageMagick):

```bash
./generate_icon.sh
```

Fereastra se declară cu numele `PQCWallet`, același cu `StartupWMClass` din scurtătură;
astfel, bara de activități arată aceeași iconiță.
