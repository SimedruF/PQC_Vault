PQC Wallet for Windows x64
==========================

Experimental software without an independent security audit. Do not keep the only copy of
important data in it.

1. Extract this archive in a directory where you can write, such as Documents\PQCWallet.
2. Start PQCWallet.exe from there. It needs no installation.

The program keeps its data in the directory where it is started (users, archives, config).
Keep that directory private and make backups of it.

The program is not signed, so Windows SmartScreen may warn about it. Compare the SHA-256 of
the downloaded archive with SHA256SUMS.txt from the release page before you start it:

  certutil -hashfile PQCWallet-VERSION-windows-x64.zip SHA256

Not available on Windows yet: the browser extension, filling of passwords and cards in
browsers.
