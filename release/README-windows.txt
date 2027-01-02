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

Browser extension (Chrome, Brave, Chromium, Firefox)
----------------------------------------------------

Before you extract the archive, open its Properties and choose "Unblock", if it is shown.

1. Run connect_browser.cmd. It needs no administrator rights. It copies a small program to
   %LOCALAPPDATA%\PQCWallet\browser_bridge and registers it for your browsers.
2. In PQCWallet.exe: Settings, "Allow browsers on this computer to connect", Save Settings.
3. Chrome: chrome://extensions   Brave: brave://extensions
   Turn on "Developer mode", choose "Load unpacked" and the directory
   browser_extension\chromium. Keep that directory: the browser reads it from there.
   Firefox: about:debugging, "This Firefox", "Load Temporary Add-on",
   browser_extension\firefox\manifest.json. It lasts until Firefox closes.
4. Open the extension and choose "Connect". Approve in PQC Wallet only if both show the same
   code.

After an update, close the browsers, run connect_browser.cmd again and choose "Reload" for the
extension. To remove the connection: connect_browser.cmd /uninstall
