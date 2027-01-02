PQC Wallet for Linux x64
========================

Experimental software without an independent security audit. Do not keep the only copy of
important data in it.

Needs Ubuntu 22.04, Debian 12 or newer, with these packages:

  sudo apt-get install libglfw3 libssl3 libzstd1 libdbus-1-3 libopengl0 libgl1

(on Ubuntu 24.04 and newer, libssl3 is called libssl3t64)

Install for the current user, without administrator rights:

  ./install.sh --from programs

Then start "PQC Wallet" from the menu. Without installing, start programs/PQCWallet from the
directory where it should keep its data.

Browser extension: load programs/browser_extension/chromium from chrome://extensions, and do
not delete this directory while the browser uses it. Guide and risks:
documentation/BROWSER_GUIDE.md

  ./install.sh --uninstall    removes the programs, never the data
