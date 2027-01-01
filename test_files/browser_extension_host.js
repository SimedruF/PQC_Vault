#!/usr/bin/env node
// Stands in for pqcwallet-bridge and PQC Wallet in browser_extension_test.js. Answers from
// synthetic accounts and records every request next to this file.
const fs = require("fs");
const path = require("path");

const TOKEN = "ab".repeat(32);
const ENTRY = "cd".repeat(16);
const SITES = {"https://login.test": "ana", "https://slow.test": "ana"};
const log = (line) => fs.appendFileSync(path.join(__dirname, "requests.log"), line + "\n");

function answer({type, token, origin, entry, browser, code}) {
  if (type === "status") return {locked: false};
  if (type === "associate") {
    return browser && /^\d{6}$/.test(code) ? {token: TOKEN} : "bad_request";
  }
  if (token !== TOKEN) return "not_associated";
  const username = SITES[origin];
  if (type === "find-logins") {
    return {truncated: false,
            logins: username ? [{entry: ENTRY, username, title: "<b>Example</b>"}] : []};
  }
  if (type === "get-password") {
    return username && entry === ENTRY ? {username, password: "synthetic-password"}
                                       : "origin_mismatch";
  }
  return "bad_request";
}

let input = Buffer.alloc(0);
process.stdin.on("data", (data) => {
  input = Buffer.concat([input, data]);
  if (input.length < 4 || input.length < 4 + input.readUInt32LE(0)) return;
  const request = JSON.parse(input.subarray(4, 4 + input.readUInt32LE(0)));
  input = Buffer.alloc(0);
  log(`${request.type} ${request.origin ?? ""}`);
  const result = answer(request);
  const reply = Buffer.from(JSON.stringify({
    v: 1, id: request.id, ok: typeof result === "object",
    ...(typeof result === "object" ? result : {error: result})}));
  const size = Buffer.alloc(4);
  size.writeUInt32LE(reply.length);
  const slow = request.type === "get-password" && request.origin === "https://slow.test";
  setTimeout(() => process.stdout.write(Buffer.concat([size, reply])), slow ? 1500 : 0);
});
process.stdin.on("end", () => process.exit());
