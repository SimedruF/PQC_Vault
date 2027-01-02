# PQCWallet

PQCWallet is an experimental C++17 desktop application for managing passwords,
encrypted databases, and encrypted file archives. The interface is built with
Dear ImGui, GLFW, and OpenGL. Cryptographic operations use OpenSSL and liboqs.

**Download:** programs for Linux and Windows x64, the browser extension and the test programs
are on the [releases page](https://github.com/SimedruF/PQC_Vault/releases).

> [!WARNING]
> This project has not received an independent security audit. Treat it as
> experimental software and do not use it as the only copy of critical data.

## Current security design

- New user records use ML-KEM-768, scrypt (`N=131072`, `r=8`, `p=1`),
  HKDF-SHA256, and AES-256-GCM with independent 96-bit nonces.
- The portable user format is currently version 6. Authenticated legacy formats
  are migrated to the current ML-KEM format after a successful login.
- Archive format version 4 uses scrypt and AES-256-GCM with authenticated,
  versioned metadata. Files can be compressed with Zstandard before encryption, which
  lets the archive size hint at their contents; every archive has its own setting.
- Encrypted database format version 6 and backup format version 4 use scrypt and
  AES-256-GCM. Version 6 adds payment cards; their security code (CVV) is never stored. Older archives and databases are migrated after successful
  authentication; older backups remain restorable. Older application versions
  cannot read the new formats.
- Sensitive writes use atomic replacement and transactional file batches where
  applicable. Path and container validation are covered by dedicated tests.
- Sensitive buffers use explicit cleanup helpers where the implementation can
  control their lifetime.

ML-KEM protects the KEM portion of the user credential format. It does not make
weak master passwords safe, and it does not replace the symmetric encryption
used for archives and databases.

## Features

- multi-user login and first-time setup;
- password manager with encrypted persistence;
- encrypted database backup and restore;
- payment cards in the encrypted database, without their security code;
- browser extension that fills and saves logins, and fills cards, in Chrome, Chromium and Brave,
  and temporarily in Firefox (Linux only, off by default,
  [browser_extension/README.md](browser_extension/README.md));
- cards also in the payment frames of Stripe and PayU; every card needs an approval in the
  application, which shows the address of the shop and of the payment processor;
- `pqcwallet-bridge`, the native messaging program for that extension
  ([browser_bridge/README.md](browser_bridge/README.md));
- automatic lock after inactivity, with the screen, and before a suspend;
- authenticated encrypted archives;
- archive creation, extraction, and drag-and-drop input;
- compression chosen for each archive: off, fast (default), or maximum;
- configurable themes and local fonts;
- Linux and Windows build coverage;
- security tests, ASan/UBSan presets, and a bounded libFuzzer target.

## Screenshots

All names, addresses and files below are synthetic.

| Encrypted archives | Files in an archive |
|---|---|
| ![List of encrypted archives](documentation/images/archives.png) | ![Files in an archive, with preview, extract and remove](documentation/images/archive-files.png) |
| **Password vault** | **Password generator** |
| ![Password vault with a selected login](documentation/images/password-vault.png) | ![New login with a generated password](documentation/images/password-generator.png) |
| **Approving a browser** | **Filling a login** |
| ![Request to connect a browser, with a code to compare](documentation/images/browser-approval.png) | ![Extension listing the account saved for the current site](documentation/images/browser-fill.png) |
| **Payment cards** | **Approving a card** |
| ![Saved card, shown by its last four digits](documentation/images/cards.png) | ![Request for a card, with the addresses of the shop and of the payment frame](documentation/images/card-approval.png) |
| **Choosing a card in the browser** | **After the approval, without the CVV** |
| ![Extension offering a card on a page with Stripe fields](documentation/images/card-popup.png) | ![Number and expiry date filled, security code left empty](documentation/images/card-filled.png) |
| **Windows version** (started with Wine) | |
| ![Main window of the Windows version](documentation/images/windows.png) | |

## Dependencies

Required:

- CMake 3.16 or newer (3.21 or newer for the included presets);
- a C++17 compiler;
- OpenSSL;
- Zstandard (libzstd) 1.4 or newer;
- GLFW and OpenGL development packages;
- optional on Linux: libdbus, to lock with the screen and before a suspend;
- liboqs with ML-KEM-768 enabled.

The synchronized repository contains the Dear ImGui and ImGuiFileDialog sources
used by the application. `liboqs` remains an external dependency and is not
copied by the synchronization script.

On Ubuntu or Debian, install the system dependencies with:

```bash
sudo apt-get update
sudo apt-get install -y \
  build-essential cmake ninja-build git \
  libssl-dev libglfw3-dev libgl1-mesa-dev libdbus-1-dev libzstd-dev
```

## Build on Linux

Clone the project and build liboqs inside the project directory:

```bash
git clone https://github.com/SimedruF/PQC_Vault.git
cd PQC_Vault

git clone --branch 0.17.0 --depth 1 \
  https://github.com/open-quantum-safe/liboqs.git liboqs
cmake -S liboqs -B liboqs/build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DOQS_BUILD_ONLY_LIB=ON \
  -DBUILD_SHARED_LIBS=OFF
cmake --build liboqs/build --parallel 2
```

Use the pinned liboqs release rather than `main`, which carries development
versions. Kyber-768 must stay enabled: it is needed to migrate V1-V3 user files.
On Linux, CMake prefers the project copy in `liboqs/build` over one installed
under `/usr/local`. An existing build directory keeps its cached path; after
changing liboqs, reconfigure with `-UOQS_LIBRARY -UOQS_INCLUDE_DIR` and check
the `Found liboqs` line.

The current sources were tested with liboqs 0.17.0 and Dear ImGui 1.93.2 WIP
(docking branch, commit `b8287e786`). Run the full test suite before changing
either version.

Configure, compile, and test PQCWallet:

```bash
cmake -S . -B build/release -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_TESTING=ON
cmake --build build/release --parallel
ctest --test-dir build/release --output-on-failure
```

Run the application from the project directory:

```bash
./build/release/PQCWallet
```

## Install on Linux

```bash
./install.sh              # build and install for the current user
./install.sh --status     # show what is installed and where the data is
./install.sh --uninstall  # remove the programs, never the data
```

This installs the application, the bridge for browsers and a menu entry, without
administrator rights. It uses `build/release` and refuses a liboqs version other than
0.17.0. The application keeps its data in the directory where it is started: the menu
entry keeps the one already in use, or `~/.local/share/pqcwallet` for a new
installation. Use and risks of the browser extension:
[documentation/BROWSER_GUIDE.md](documentation/BROWSER_GUIDE.md).

## Sanitizer builds

The included CMake presets enable AddressSanitizer and
UndefinedBehaviorSanitizer:

```bash
cmake --preset linux-sanitized-debug
cmake --build --preset linux-sanitized-debug
ctest --preset linux-sanitized-debug
```

The fuzz target requires Clang/libFuzzer:

```bash
cmake --preset linux-fuzz
cmake --build --preset linux-fuzz
./build/linux-fuzz/format_parser_fuzz fuzz/corpus -runs=20000
```

## Windows

Extract the archive from the releases page where you can write and start `PQCWallet.exe`; it
needs no installation or other libraries. The program is not signed, so SmartScreen may warn:
compare its SHA-256 with `SHA256SUMS.txt` first.

For the browser extension, run `connect_browser.cmd` from the same directory (no administrator
rights), then load `browser_extension\chromium` in Chrome or Brave. This has been tested only
with Wine, not yet with a browser on Windows.

The released program is built on Linux with MinGW-w64:

```bash
sudo apt-get install -y g++-mingw-w64-x86-64-posix cmake ninja-build make perl curl git
./release/build_windows.sh   # result: build/windows-mingw/app/PQCWallet.exe
```

CI also has a build with Visual Studio, vcpkg and Ninja. The files under `windows/` are
helper scripts for that toolchain.

## Releases

A tag such as `v0.5.0` starts `.github/workflows/release.yml`. It builds both systems, runs
the tests (the Windows ones on Windows), and publishes only if all of them pass. Each release
has:

| File | Contents |
|---|---|
| `PQCWallet-VERSION-linux-x64.tar.gz` | application, browser bridge, extension, installer |
| `PQCWallet-VERSION-windows-x64.zip` | `PQCWallet.exe`, browser bridge, extension, `connect_browser.cmd` |
| `PQCWallet-VERSION-browser-extension.zip` | the extension alone, for Chromium-based browsers and Firefox |
| `PQCWallet-VERSION-tests-*` | the test programs and their results |
| `SHA256SUMS.txt` | checksums of the files above |

The checksums detect a damaged download. They are not a signature.

## Repository layout

```text
src/                         Application sources
test_files/                  Security and regression tests
fuzz/                        Format-parser fuzz target and seed corpus
imgui/                       ImGui files required by GLFW/OpenGL3
third_party/ImGuiFileDialog/ File-dialog dependency
assets/                      Application icons
fonts/                       Optional bundled fonts
documentation/               Design, format, and security notes
browser_bridge/              Installation of the native messaging program
browser_extension/           Browser extension and its manifests
windows/                     Windows helper scripts
release/                     Builds and packages of the releases
git_setup/                   Repository synchronization tools
```

## Runtime data

The application can create sensitive data in directories such as `users/`,
`archives/`, `extracted/`, and `config/`. These files must not be committed.
The repository ignore rules cover the known runtime formats, but always inspect
the staged diff before publishing.

Keep independent backups of encrypted data. A forgotten master password or a
damaged authenticated container cannot be recovered by the application.

## Synchronizing `PQCWallet-Core`

Development takes place in the local PQCWallet workspace and the public Git
repository is maintained separately. From the development workspace, preview
the synchronization first:

```bash
cd /home/simedruf/Projects/PQCWallet
./git_setup/sync_core_repo.sh
```

Review the itemized changes, then apply them:

```bash
./git_setup/sync_core_repo.sh --apply
```

Before copying, the script runs `git_setup/secret_scan.py` and stops if it finds
passwords, keys, tokens, or private data files. CI runs the same scan over the
files and the Git history. It is a safety net, not a replacement for review.

The script synchronizes the explicit public-file manifest, removes obsolete
files only inside managed directories, and refuses to apply over a dirty target
repository. It does not create commits or push to GitHub.

Review and publish from the target repository:

```bash
cd ~/PQCWallet-Core
git status --short --branch
git diff --check
git diff

git add -A
git diff --cached --check
git diff --cached

git commit -m "Update PQCWallet sources"
git push origin master
```

Never skip the staged-diff review when cryptographic code or file formats have
changed.
