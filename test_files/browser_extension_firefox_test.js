// Runs the browser extension in Firefox, without a window, against the same pages as
// browser_extension_test.js. Only the browser side is checked: PQC Wallet is replaced by
// synthetic accounts inside the copy that is tested, because Firefox installed as a snap
// starts programs only after the user agrees.
//
// Needs geckodriver, Firefox, openssl and zip. Exit code 77: something is missing.

const {execFileSync, spawn, spawnSync} = require("child_process");
const fs = require("fs");
const http = require("http");
const net = require("net");
const os = require("os");
const path = require("path");
const {BOTH, CARD, CARD_CASES, CASES, EMPTY, FRAME_CASES, NONE, sameFrames, VALUES, same, startServers} = require("./browser_extension_pages.js");

const ROOT = path.join(__dirname, "..");
const sleep = (time) => new Promise((resolve) => setTimeout(resolve, time));
let failures = 0;
function check(condition, name, detail) {
  console.log(`${condition ? "[PASS]" : "[FAIL]"} ${name}` +
              (condition || detail === undefined ? "" : `: ${JSON.stringify(detail)}`));
  failures += condition ? 0 : 1;
}

const WALLET = `
export class WalletError extends Error { constructor(code) { super(code); this.code = code; } }
export const savedToken = async () => "token";
export const request = async () => ({locked: false});
const vault = [{origin: "https://login.test", username: "ana", password: "synthetic-password",
                entry: "0", title: "<b>Example</b>"}];
export async function authorized(type, {origin, processor, username, password, entry, length}) {
  const own = vault.filter((login) => login.origin === origin);
  const chosen = own.find((login) => login.entry === entry);
  const existing = own.find((login) => login.username === username);
  switch (type) {
    case "find-logins": return {logins: own.map(({password, ...login}) => login), truncated: false};
    case "get-password":
      if (!chosen) throw new WalletError("origin_mismatch");
      await chrome.storage.session.set({asked: true});
      return {username: chosen.username, password: chosen.password};
    case "check-login":
      return !existing ? {state: "new"}
        : {state: existing.password === password ? "saved" : "changed", entry: existing.entry};
    case "save-login":
      if (existing) throw new WalletError("already_exists");
      vault.push({origin, username, password, entry: String(vault.length), title: "Saved"});
      return {};
    case "update-login": chosen.password = password; return {};
    case "find-cards":
      return {cards: [{entry: "c", label: "Test", digits: "4242", expires: "08/2031"}]};
    case "get-card":
      await chrome.storage.session.set({asked: true, processor});
      return {number: "4242424242424242", holder: "ANA TEST", month: "08", year: "2031"};
    case "generate-password": return {password: "Gen-" + "7".repeat(length - 4)};
  }
  throw new WalletError("internal");
}`;
// Does in the options page what the popup would do, for a page that only the test opens.
const DRIVER = `
import {describe} from "./messages.js";
const isTested = ({url}) => url?.startsWith("http") && !url.startsWith("https://control.test");
chrome.runtime.onConnect.addListener((port) => port.onMessage.addListener(async (message) => {
  let reply;
  try {
    const {id} = (await chrome.tabs.query({})).find(isTested);
    if (message.type === "stored") {
      reply = {keys: Object.keys(await chrome.storage.local.get()),
               session: Object.keys(await chrome.storage.session.get()),
               processor: (await chrome.storage.session.get("processor")).processor};
      await chrome.storage.session.remove(["asked", "processor"]);
    } else {
      reply = await chrome.runtime.sendMessage({...message, tabId: id});
    }
  } catch (error) {
    reply = {error: error.message};
  }
  port.postMessage(JSON.stringify(reply.error ? {error: describe(reply.error)} : reply));
}));`;
const RELAY = `
const port = chrome.runtime.connect();
port.onMessage.addListener((reply) => { document.title = reply; });
addEventListener("message", ({data}) => port.postMessage(data));`;

function packExtension(directory) {
  execFileSync(path.join(ROOT, "browser_extension/build.sh"), [directory], {stdio: "ignore"});
  const extension = path.join(directory, "firefox");
  const change = (name, edit) => fs.writeFileSync(path.join(extension, name),
    edit(fs.existsSync(path.join(extension, name))
      ? fs.readFileSync(path.join(extension, name), "utf8") : ""));
  change("native.js", () => WALLET);
  change("driver.js", () => DRIVER);
  change("relay.js", () => RELAY);
  change("options.html", (text) =>
    text.replace("</head>", `<script type="module" src="driver.js"></script></head>`));
  change("background.js", (text) =>
    text + `\nchrome.tabs.create({url: chrome.runtime.getURL("options.html"), active: false});\n`);
  change("manifest.json", (text) => {
    const manifest = JSON.parse(text);
    manifest.host_permissions = manifest.optional_host_permissions;
    delete manifest.optional_host_permissions;
    manifest.content_scripts = [{matches: ["https://control.test/*"], js: ["relay.js"]}];
    return JSON.stringify(manifest);
  });
  execFileSync("zip", ["-qr", "../extension.xpi", "."], {cwd: extension});
  return fs.readFileSync(path.join(directory, "extension.xpi")).toString("base64");
}

// Sends every address to the local servers, so that the pages keep their real origins.
function startProxy([secure, plain]) {
  const proxy = http.createServer((request, response) => {
    request.pipe(http.request({host: "127.0.0.1", port: plain, path: new URL(request.url).pathname,
                               method: request.method, headers: request.headers}, (answer) => {
      response.writeHead(answer.statusCode, answer.headers);
      answer.pipe(response);
    }).on("error", () => response.destroy()));
  });
  proxy.on("connect", (request, client, head) => {
    const server = net.connect(secure, "127.0.0.1", () => {
      client.write("HTTP/1.1 200 OK\r\n\r\n");
      server.write(head);
      server.pipe(client).pipe(server);
    });
    server.on("error", () => client.destroy());
    client.on("error", () => server.destroy());
  });
  return new Promise((resolve) => proxy.listen(0, "127.0.0.1", () => resolve(proxy)));
}

class Firefox {
  async start(proxyPort) {
    const reserved = net.createServer();
    await new Promise((resolve) => reserved.listen(0, "127.0.0.1", resolve));
    this.port = reserved.address().port;
    await new Promise((resolve) => reserved.close(resolve));
    this.process = spawn("geckodriver", ["--port", String(this.port)],
                         {detached: true, stdio: "ignore"});
    for (let i = 0; ; ++i) {
      await sleep(200);
      try {
        await this.call("GET", "/status");
        break;
      } catch (error) {
        if (i > 75) throw error;
      }
    }
    const address = `127.0.0.1:${proxyPort}`;
    const session = await this.call("POST", "/session", {capabilities: {alwaysMatch: {
      acceptInsecureCerts: true,
      proxy: {proxyType: "manual", httpProxy: address, sslProxy: address},
      "moz:firefoxOptions": {args: ["-headless"], prefs: {
        "dom.security.https_first": false, "dom.security.https_only_mode": false}},
    }}});
    this.session = `/session/${session.sessionId}`;
    return session.capabilities.browserVersion;
  }
  async call(method, address, body) {
    const response = await fetch(`http://127.0.0.1:${this.port}${address}`, {
      method, headers: {"Content-Type": "application/json"}, body: body && JSON.stringify(body),
      signal: AbortSignal.timeout(30000)});
    const {value} = await response.json();
    if (value?.error) throw new Error(`${address}: ${value.message}`);
    return value;
  }
  post(address, body = {}) { return this.call("POST", this.session + address, body); }
  show(handle) { return this.post("/window", {handle}); }
  run(script) { return this.post("/execute/sync", {script: `return ${script}`, args: []}); }
  async find(selector) {
    return Object.values(await this.post("/element", {using: "css selector", value: selector}))[0];
  }
  async type(values) {
    for (const [id, text] of Object.entries(values)) {
      await this.post(`/element/${await this.find(`#${id}`)}/value`, {text});
    }
  }
  async click(selector) { await this.post(`/element/${await this.find(selector)}/click`); }
  async open(url) {
    await this.show(this.page);
    await this.post("/url", {url});
  }
  // Asks the extension and returns to the tested page.
  async ask(type, fields = {}) {
    await this.show(this.control);
    await this.post("/execute/sync", {script: `document.title = "";
      window.postMessage(arguments[0], "*");`, args: [{type, ...fields}]});
    let title = "";
    for (const end = Date.now() + 8000; !title && Date.now() < end; await sleep(20)) {
      title = await this.call("GET", `${this.session}/title`);
    }
    await this.show(this.page);
    return title ? JSON.parse(title) : {error: "no answer"};
  }
  async stop() {
    if (this.session) await this.call("DELETE", this.session).catch(() => {});
    try { process.kill(-this.process.pid, "SIGKILL"); } catch { /* already closed */ }
  }
}

async function testPages(firefox) {
  const origin = "https://login.test";
  for (const [index, [name, , expected, message, count]] of CASES.entries()) {
    await firefox.open(`${origin}/${index}`);
    await sleep(name.includes("script") ? 200 : 0);
    const {logins = []} = await firefox.ask("accounts");
    const {entry, username} = logins[0] ?? {};
    let reply = await firefox.ask("fill", {origin, entry, username});
    const status = reply.error ?? reply.destination;
    const values = await firefox.run(VALUES);
    check(same(values, expected) && (message ? status?.includes(message) : !status), name,
          {values, status});
    const {session} = await firefox.ask("stored");
    check(session.includes("asked") === ((count ?? (message ? 0 : 1)) === 1),
          "  the password was requested only if it was needed");
    if (reply.destination) {
      reply = await firefox.ask("fill", {origin, entry, username, destination: reply.destination});
      check(same(await firefox.run(VALUES), BOTH), "  filled after the user confirmed", reply);
      await firefox.ask("stored");
    }
    if (name.includes("frame of another")) {
      await firefox.post("/frame", {id: 0});
      check(same(await firefox.run(VALUES), NONE), "  the other website received nothing");
      await firefox.post("/frame", {id: null});
    }
  }
  for (const address of ["https://evil.test/", "https://login.test.evil.test/", "http://login.test/0"]) {
    await firefox.open(address);
    const {logins} = await firefox.ask("accounts");
    const forced = await firefox.ask("fill", {origin, entry: "0", username: "ana"});
    check(!logins?.length && forced.error && same(await firefox.run(VALUES), NONE),
          `nothing for ${address}`, {logins, forced});
  }
}

async function testCards(firefox) {
  const origin = "https://pay.test";
  for (const [index, [name, , expected, message, count]] of CARD_CASES.entries()) {
    await firefox.open(`${origin}/${index}`);
    await sleep(name.includes("script") ? 200 : 0);
    let reply = await firefox.ask("fill-card", {origin, entry: "c"});
    const status = reply.error ?? reply.destination ?? (reply.partial ? "not every field" : undefined);
    const values = await firefox.run(VALUES);
    check(same(values, expected) && (message ? status?.includes(message) : !status), name,
          {values, status});
    const {session} = await firefox.ask("stored");
    check(session.includes("asked") === ((count ?? (message ? 0 : 1)) === 1),
          "  the card was requested only if it was needed");
    if (reply.destination) {
      reply = await firefox.ask("fill-card", {origin, entry: "c", destination: reply.destination});
      check(same(await firefox.run(VALUES), CARD), "  filled after the user confirmed", reply);
      await firefox.ask("stored");
    }
    if (name.includes("form of another website")) {
      await firefox.post("/frame", {id: 0});
      check(same(await firefox.run(VALUES), EMPTY), "  the other website received nothing");
      await firefox.post("/frame", {id: null});
    }
  }
}

async function testFrames(firefox) {
  const origin = "https://frames.test";
  for (const [index, [name, , expected, processor, message]] of FRAME_CASES.entries()) {
    await firefox.open(`${origin}/${index}`);
    await sleep(150);
    const reply = await firefox.ask("fill-card", {origin, entry: "c"});
    const status = reply.error ?? (reply.partial ? "not every field" : undefined);
    const values = await firefox.run(VALUES);
    check(sameFrames(values, expected) && (message ? status?.includes(message) : !status), name,
          {values, status});
    const stored = await firefox.ask("stored");
    check(stored.session.includes("asked") === (processor !== undefined) &&
          (stored.processor ?? "") === (processor ?? ""), "  with the right addresses", stored);
  }
}

async function testSaving(firefox) {
  const origin = "https://shop.test";
  const open = async (address) => {
    await firefox.open(origin + address);
    await sleep(500); // The script that notices logins starts after the page
  };
  const signIn = async (values) => {
    await open("/login");
    await firefox.type(values);
    await firefox.click("button");
    await sleep(1500);
    return (await firefox.ask("login")).login;
  };
  let login = await signIn({u: "ion", p: "first-password"});
  check(login?.state === "new" && login.username === "ion" && login.origin === origin &&
        !JSON.stringify(login).includes("first"), "a new login is offered, without its password",
        login);
  await firefox.ask("save", {username: "ion"});
  check(!await signIn({u: "ion", p: "first-password"}), "a saved login is not offered again");
  check(!await signIn({u: "ion", p: "wrong-password"}), "a login that failed is not offered");
  login = await signIn({u: "ion", p: "second-password"});
  check(login?.state === "changed", "a changed password is offered", login);
  await firefox.ask("save", {username: "ion", entry: login?.entry});

  await open("/register");
  await firefox.type({u: "eva"});
  const reply = await firefox.ask("generate", {origin, length: 20, symbols: true});
  const values = await firefox.run(VALUES);
  check(reply.filled === "new" && values.p.length === 20 && values.p === values.c,
        "a password is generated and filled", {reply, values});
  await firefox.ask("save", {username: "eva"});
  await open("/login");
  const {logins} = await firefox.ask("accounts");
  for (const [username, password] of [["ion", "second-password"], ["eva", values.p]]) {
    const {entry} = logins.find((found) => found.username === username) ?? {};
    await firefox.ask("fill", {origin, entry, username});
    check(same(await firefox.run(VALUES), {u: username, p: password}),
          `the login saved for ${username} is filled`);
  }

  await signIn({u: "zoe", p: "never-password"});
  await firefox.ask("dismiss", {never: true});
  check(!await signIn({u: "zoe", p: "never-password"}), "a website can be excluded");
  const {keys} = await firefox.ask("stored");
  check(keys.join() === "never", "no login is written to the storage of the extension", keys);
}

(async () => {
  const missing = [["geckodriver", "--version"], ["firefox", "--version"], ["zip", "-v"],
                   ["openssl", "version"]]
    .filter(([name, argument]) => spawnSync(name, [argument]).status !== 0).map(([name]) => name);
  if (missing.length > 0) {
    console.log(`Not available: ${missing.join(", ")}`);
    process.exit(77);
  }
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), "pqcwallet-firefox-"));
  const servers = await startServers(directory);
  const proxy = await startProxy(servers.map((server) => server.address().port));
  const firefox = new Firefox();
  try {
    console.log(`== Firefox ${await firefox.start(proxy.address().port)}`);
    firefox.page = await firefox.call("GET", `${firefox.session}/window`);
    await firefox.post("/moz/addon/install",
                       {addon: packExtension(path.join(directory, "ext")), temporary: true});
    await sleep(1500);
    await firefox.show(firefox.page);
    firefox.control = (await firefox.post("/window/new", {type: "tab"})).handle;
    await firefox.show(firefox.control);
    await firefox.post("/url", {url: "https://control.test/"});
    await sleep(500);
    await testPages(firefox);
    await testCards(firefox);
    await testFrames(firefox);
    await testSaving(firefox);
  } catch (error) {
    check(false, error.stack);
  } finally {
    await firefox.stop();
    proxy.closeAllConnections();
    proxy.close();
    servers.forEach((server) => { server.closeAllConnections(); server.close(); });
    await sleep(300);
    fs.rmSync(directory, {recursive: true, force: true, maxRetries: 5, retryDelay: 200});
  }
  console.log(failures === 0 ? "All Firefox extension tests passed" : `${failures} tests FAILED`);
  process.exit(failures === 0 ? 0 : 1);
})();
