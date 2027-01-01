# PQCWallet

PQCWallet is an experimental C++17 desktop application for managing passwords,
encrypted databases, and encrypted file archives. The interface is built with
Dear ImGui, GLFW, and OpenGL. Cryptographic operations use OpenSSL and liboqs.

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
- Encrypted database format version 5 and backup format version 3 use scrypt and
  AES-256-GCM. Older archives and databases are migrated after successful
  authentication; version 1 backups remain restorable. Older application versions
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
- browser extension that fills and saves logins in Chrome, Chromium and Brave (Linux, off by default,
  [browser_extension/README.md](browser_extension/README.md));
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
git clone https://github.com/SimedruF/PQCWallet-Core.git
cd PQCWallet-Core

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

The project is built with CMake and is tested in CI on Windows using Ninja,
vcpkg, OpenSSL, GLFW, and a locally built static liboqs. See the files under
`windows/` and the documents under `documentation/` for the current platform
notes.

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
