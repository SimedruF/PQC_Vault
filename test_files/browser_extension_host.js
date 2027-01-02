#!/usr/bin/env node
// Stands in for pqcwallet-bridge and PQC Wallet in browser_extension_test.js. Answers from
// synthetic accounts, kept next to this file, and records every request there.
const fs = require("fs");
const path = require("path");

const TOKEN = "ab".repeat(32);
const ENTRY = "cd".repeat(16);
const CARD = "ef".repeat(16); // A published test number, not a real card
const VAULT = path.join(__dirname, "vault.json");
const vault = fs.existsSync(VAULT) ? JSON.parse(fs.readFileSync(VAULT, "utf8"))
  : ["https://login.test", "https://slow.test"].map((origin) => (
    {origin, username: "ana", password: "synthetic-password", entry: ENTRY, title: "<b>Example</b>"}));
const store = () => fs.writeFileSync(VAULT, JSON.stringify(vault));
const log = (line) => fs.appendFileSync(path.join(__dirname, "requests.log"), line + "\n");

function answer({type, token, origin, entry, browser, code, username, password, title, length,
                 symbols}) {
  if (fs.existsSync(path.join(__dirname, "locked"))) return "locked";
  if (type === "status") return {locked: false};
  if (type === "associate") {
    return browser && /^\d{6}$/.test(code) ? {token: TOKEN} : "bad_request";
  }
  if (token !== TOKEN) return "not_associated";
  const own = vault.filter((login) => login.origin === origin);
  const chosen = own.find((login) => login.entry === entry);
  const existing = own.find((login) => login.username === username);
  switch (type) {
    case "find-logins":
      return {truncated: false,
              logins: own.map(({entry, username, title}) => ({entry, username, title}))};
    case "get-password":
      return chosen ? {username: chosen.username, password: chosen.password} : "origin_mismatch";
    case "check-login":
      return !existing ? {state: "new"}
        : {state: existing.password === password ? "saved" : "changed", entry: existing.entry};
    case "save-login":
      if (existing) return "already_exists";
      if (!username || !password || title !== "") return "bad_request";
      vault.push({origin, username, password, title: "Saved",
                  entry: String(vault.length).padStart(32, "0")});
      store();
      return {entry: vault.at(-1).entry};
    case "update-login":
      if (!chosen) return "origin_mismatch";
      chosen.password = password;
      store();
      return {};
    case "find-cards":
      return {truncated: false, cards: [{entry: CARD, label: "<i>Test</i>", digits: "4242",
                                         expires: "08/2031"}]};
    case "get-card":
      return entry === CARD ? {number: "4242424242424242", holder: "ANA TEST", month: "08",
                               year: "2031"} : "not_found";
    case "generate-password":
      return {password: (symbols ? "G-7!" : "Gen7") +
        require("crypto").randomBytes(64).toString("hex").slice(0, length - 4)};
  }
  return "bad_request";
}

// What a broken or replaced bridge could do
function fail(mode, result) {
  const text = Buffer.from(mode === "garbage" ? "{not json"
    : mode === "huge" ? JSON.stringify({ok: true, padding: "x".repeat(2 * 1024 * 1024)})
    : JSON.stringify({v: 1, id: "00".repeat(16), ok: true, ...result}));
  const size = Buffer.alloc(4);
  size.writeUInt32LE(text.length);
  if (mode === "exit") process.exit(1);
  process.stdout.write(Buffer.concat([size, text]));
}

let input = Buffer.alloc(0);
process.stdin.on("data", (data) => {
  input = Buffer.concat([input, data]);
  if (input.length < 4 || input.length < 4 + input.readUInt32LE(0)) return;
  const request = JSON.parse(input.subarray(4, 4 + input.readUInt32LE(0)));
  input = Buffer.alloc(0);
  log(`${request.type} ${request.origin ?? ""} ${request.processor ?? ""}`.trimEnd());
  const result = answer(request);
  const reply = Buffer.from(JSON.stringify({
    v: 1, id: request.id, ok: typeof result === "object",
    ...(typeof result === "object" ? result : {error: result})}));
  const mode = path.join(__dirname, "mode");
  if (request.type === "get-password" && fs.existsSync(mode)) {
    fail(fs.readFileSync(mode, "utf8"), result);
    return;
  }
  const size = Buffer.alloc(4);
  size.writeUInt32LE(reply.length);
  const slow = request.type === "get-password" && request.origin === "https://slow.test";
  setTimeout(() => process.stdout.write(Buffer.concat([size, reply])), slow ? 1500 : 0);
});
process.stdin.on("end", () => process.exit());
