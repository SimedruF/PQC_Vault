#!/usr/bin/env python3
"""Scanează fișierele publicabile pentru parole, chei, tokenuri și date private.

Utilizare:
  secret_scan.py CALE [CALE ...]   scanează fișiere și directoare
  secret_scan.py --git             scanează fișierele urmărite de Git
  secret_scan.py --git --history   scanează și toate liniile din istoricul Git
  secret_scan.py --self-test       verifică regulile

Valoarea găsită nu este afișată niciodată. O linie legitimă poate fi exceptată
cu marcajul "secret-scan: allow". Coduri: 0 curat, 1 constatări, 2 eroare.
"""

import os
import re
import subprocess
import sys

ALLOW_MARKER = "secret-scan: allow"

TOKEN_RULES = [
    ("cheie privată", re.compile(r"-----BEGIN (?:[A-Z]+ )*PRIVATE KEY-----")),
    ("token GitHub", re.compile(r"\b(?:gh[pousr]_[A-Za-z0-9]{36,}|github_pat_[A-Za-z0-9_]{50,})")),
    ("cheie AWS", re.compile(r"\b(?:AKIA|ASIA)[0-9A-Z]{16}\b")),
    ("cheie Google", re.compile(r"\bAIza[0-9A-Za-z_-]{35}")),
    ("token Slack", re.compile(r"\bxox[abprs]-[0-9A-Za-z-]{20,}")),
    ("cheie API", re.compile(r"\bsk[-_](?:live|ant|proj)[-_][0-9A-Za-z_-]{20,}")),
    ("parolă în URL", re.compile(r"\b[a-z][a-z0-9+.-]*://[^\s/:@<>${}]+:[^\s/@<>${}]{4,}@")),
]

KEYWORD = re.compile(
    r"parol[aăe]|password|passwd|passphrase|\bpwd\b|secret|token|api[_-]?key|credential",
    re.IGNORECASE)
QUOTED = re.compile(r"`([^`\s]{8,128})`|\"([^\"\s]{8,128})\"|'([^'\s]{8,128})'")
ASSIGNED = re.compile(
    r"(?:parol[aăe]|password|passwd|passphrase|pwd|secret|token|api[_-]?key)"
    r"\s*[:=]\s*([^\s\"'`]{8,128})", re.IGNORECASE)
# Nume de fișiere, căi, apeluri și expresii: nu sunt parole.
NOT_A_SECRET = re.compile(
    r"^[\[<$%{(]|\(|\)|::|->|[;{}]|^[\w./\\*-]+\.[A-Za-z]{1,5}$|^\.{0,2}/|^https?://")

FORBIDDEN_NAME = re.compile(
    r"\.(?:enc|pqc|key|pem|p12|pfx|kdbx)$|^\.env(?:\.|$)|^id_(?:rsa|dsa|ecdsa|ed25519)$",
    re.IGNORECASE)
FORBIDDEN_PATH = re.compile(r"^(?:users|archives|extracted)/|^config/settings\.conf$")

# Cod extern și resurse: se caută numai chei și tokenuri, nu și parole.
EXTERNAL = re.compile(r"(?:^|/)(?:third_party|imgui|fonts)/")


def looks_like_password(value):
    """Cel puțin trei clase de caractere, între care o cifră."""
    if NOT_A_SECRET.search(value):
        return False
    classes = [re.search(r"[a-z]", value), re.search(r"[A-Z]", value),
               re.search(r"[^A-Za-z0-9_-]", value)]
    return bool(re.search(r"\d", value)) and sum(map(bool, classes)) >= 2


def scan_line(line, passwords=True):
    if ALLOW_MARKER in line:
        return None
    for name, pattern in TOKEN_RULES:
        if pattern.search(line):
            return name
    keyword = KEYWORD.search(line) if passwords else None
    if keyword:
        for match in QUOTED.finditer(line, keyword.start()):
            if looks_like_password(next(filter(None, match.groups()))):
                return "posibilă parolă"
        for match in ASSIGNED.finditer(line):
            if looks_like_password(match.group(1)):
                return "posibilă parolă"
    return None


def scan_name(path):
    path = path.replace(os.sep, "/")
    if FORBIDDEN_NAME.search(os.path.basename(path)) or FORBIDDEN_PATH.search(path):
        return "fișier privat"
    return None


def scan_file(path, findings):
    rule = scan_name(os.path.relpath(path) if os.path.isabs(path) else path)
    if rule:
        findings.append((path, rule))
    with open(path, "rb") as handle:
        data = handle.read()
    if b"\0" in data[:8192]:
        # În fișierele binare se caută numai tokenuri și chei.
        text = data.decode("latin-1")
        for name, pattern in TOKEN_RULES[:-1]:
            if pattern.search(text):
                findings.append((path, name))
        return
    passwords = not EXTERNAL.search(path)
    for number, line in enumerate(data.decode("utf-8", "replace").splitlines(), 1):
        rule = scan_line(line, passwords)
        if rule:
            findings.append((f"{path}:{number}", rule))


def expand(paths):
    for path in paths:
        if os.path.isdir(path):
            for root, directories, files in os.walk(path):
                directories[:] = sorted(d for d in directories if d != ".git")
                for name in sorted(files):
                    yield os.path.join(root, name)
        elif os.path.isfile(path):
            yield path
        else:
            raise FileNotFoundError(path)


def git(*arguments):
    return subprocess.run(["git", *arguments], check=True, stdout=subprocess.PIPE).stdout


def scan_history(findings):
    log = git("-c", "core.quotePath=false", "log", "--all", "-m", "-p", "--unified=0",
              "--no-color", "--no-ext-diff", "--no-textconv", "--format=%x01%h")
    commit = path = ""
    in_hunk = False
    for line in log.decode("utf-8", "replace").split("\n"):
        if line.startswith("\x01"):
            commit, in_hunk = line[1:], False
        elif line.startswith("diff --git "):
            in_hunk = False
            path = line.rsplit(" b/", 1)[-1]
            rule = scan_name(path)
            if rule:
                findings.append((f"{commit} {path}", rule))
        elif line.startswith("@@"):
            in_hunk = True
        elif in_hunk and line.startswith("+"):
            rule = scan_line(line[1:], not EXTERNAL.search(path))
            if rule:
                findings.append((f"{commit} {path}", rule))


def self_test():
    # Valorile sunt compuse la rulare, ca fișierul să nu se raporteze singur.
    fake = "Exemplu" + "Fals" + "7@42"
    bad = [
        f"Parola din `users/a.enc` este: **`{fake}`**",
        f"Fișierul conține parola `{fake}` criptată",
        f'password = "{fake}"',
        f"DB_PASSWORD={fake}",
        "-----BEGIN " + "PRIVATE KEY-----",
        "-----BEGIN RSA " + "PRIVATE KEY-----",
        "ghp_" + "a1B2" * 9,
        "AKIA" + "A1B2" * 4,
        "https://user:" + "parola12@example.com/x",
    ]
    good = [
        "Parola este: **`[parolă eliminată]`**",
        'record.encrypted_password = "test-password-verifier";',
        "OQS_KEM* kem = OQS_KEM_new(OQS_KEM_alg_kyber_768); // secret",
        "Cheia secretă ML-KEM-768 are 2400 octeți",
        'password: "${DB_PASSWORD_2}"',
        "Parola se află în `documentation/USER_FORMAT_V5.md`",
        f'password = "{fake}"  # {ALLOW_MARKER}',
    ]
    errors = [f"nedetectat: cazul {i}" for i, text in enumerate(bad) if not scan_line(text)]
    errors += [f"alarmă falsă: cazul {i}" for i, text in enumerate(good) if scan_line(text)]
    for name, expected in (("users/a.txt", True), ("x/b.enc", True), ("id_rsa", True),
                           (".env", True), ("src/PasswordManager.cpp", False)):
        if bool(scan_name(name)) != expected:
            errors.append(f"nume evaluat greșit: {name}")
    print("\n".join(errors) if errors else "Auto-test: toate cazurile au trecut.")
    return 1 if errors else 0


def main(arguments):
    options = {a for a in arguments if a.startswith("--")}
    paths = [a for a in arguments if not a.startswith("--")]
    if options == {"--self-test"} and not paths:
        return self_test()
    if options - {"--git", "--history"} or ("--history" in options and "--git" not in options) \
            or bool(paths) == ("--git" in options):
        print(__doc__, file=sys.stderr)
        return 2
    findings = []
    if "--git" in options:
        os.chdir(git("rev-parse", "--show-toplevel").decode().strip())
        paths = [os.fsdecode(p) for p in git("ls-files", "-z").split(b"\0") if p]
        paths = [p for p in paths if os.path.isfile(p)]
    count = 0
    for path in expand(paths):
        scan_file(path, findings)
        count += 1
    if "--history" in options:
        scan_history(findings)
    for location, rule in sorted(set(findings)):
        print(f"{location}: {rule}")
    if findings:
        print("\nPublicare oprită: verifică locurile de mai sus. Un secret deja publicat "
              "trebuie schimbat, nu doar șters.", file=sys.stderr)
        return 1
    print(f"Scanare secrete: {count} fișiere verificate, nicio constatare.")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (OSError, subprocess.CalledProcessError) as error:
        print(f"Eroare la scanare: {error}", file=sys.stderr)
        sys.exit(2)
