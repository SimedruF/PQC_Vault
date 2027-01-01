// Runs the browser extension in a real Chromium-based browser, without a window, against
// normal and hostile pages. Everything is synthetic and stays in a temporary directory: the
// profile, the HTTPS server, its certificate and the native messaging host.
//
// node browser_extension_test.js [browser...]   Exit code 77: no browser was found.

const {execFileSync, spawn, spawnSync} = require("child_process");
const fs = require("fs");
const https = require("https");
const http = require("http");
const os = require("os");
const path = require("path");

const ID = "fbjfbfppdmjogofdlcimdomalooenobp";
const ROOT = path.join(__dirname, "..");
const sleep = (time) => new Promise((resolve) => setTimeout(resolve, time));
let failures = 0;
function check(condition, name, detail) {
  console.log(`${condition ? "[PASS]" : "[FAIL]"} ${name}` +
              (condition || detail === undefined ? "" : `: ${JSON.stringify(detail)}`));
  failures += condition ? 0 : 1;
}

const LOGIN = `<input id=u name=username><input id=p type=password name=password>`;
const form = (content, attributes = "") => `<form ${attributes}>${content}<button>Go</button></form>`;
const BOTH = {u: "ana", p: "synthetic-password"};
const NONE = {u: "", p: ""};

// name, page, expected values, expected message (the popup closes after a success)
const CASES = [
  ["ordinary login", form(LOGIN), BOTH],
  ["fields without a form", `<div>${LOGIN}</div>`, BOTH],
  ["unnamed username field", form(`<input id=u><input id=p type=password>`), BOTH],
  ["first step with only the username",
   form(`<input id=u type=email autocomplete="username webauthn">`), {u: "ana"}, undefined, 0],
  ["second step with only the password", form(`<input id=p type=password>`),
   {p: "synthetic-password"}],
  ["form created by a script",
   `<div id=x></div><script>setTimeout(()=>{x.innerHTML='${form(LOGIN)}'},100)</script>`, BOTH],
  ["fields in a shadow root",
   `<div id=x></div><script>const r=x.attachShadow({mode:"open"});r.innerHTML='${LOGIN}';
    window.extra=()=>({u:r.getElementById("u").value,p:r.getElementById("p").value})</script>`,
   BOTH],
  ["framework that tracks the value of a field",
   form(LOGIN) + `<script>const d=Object.getOwnPropertyDescriptor(HTMLInputElement.prototype,"value");
    let seen="";Object.defineProperty(p,"value",{get(){return d.get.call(p)},set(v){seen="tracked"}});
    p.addEventListener("input",()=>{seen+="input"});p.addEventListener("change",()=>{seen+="change"});
    window.extra=()=>({seen})</script>`, {...BOTH, seen: "inputchange"}],
  ["login next to a registration form",
   form(`<input id=a name=email><input id=b type=password autocomplete=new-password>
         <input id=c type=password autocomplete=new-password>`) + form(LOGIN),
   {...BOTH, a: "", b: "", c: ""}],
  ["search field before the password",
   `<input id=s name=q><form><input id=p type=password></form>`,
   {s: "", p: "synthetic-password"}],
  ["change of a password, with hints",
   form(`<input id=a type=password autocomplete=current-password>
         <input id=b type=password autocomplete=new-password><input id=c type=password>`),
   {a: "synthetic-password", b: "", c: ""}],
  ["change of a password, without hints",
   form(`<input id=a type=password><input id=b type=password><input id=c type=password>`),
   {a: "synthetic-password", b: "", c: ""}],
  ["registration, without hints",
   form(`<input id=u name=email><input id=a type=password><input id=b type=password>`),
   {u: "", a: "", b: ""}, "new password"],
  ["field for a new password",
   form(`<input id=p type=password name=newPassword>`), {p: ""}, "new password"],
  ["page without a login", `<input id=s type=search name=q>`, {s: ""}, "No login field"],
  ["frame of the same website", `<iframe id=f src="/inner" width=400 height=200></iframe>
    <script>window.extra=()=>({p:f.contentDocument.getElementById("p").value})</script>`,
   {p: "synthetic-password"}],

  // Hostile pages
  ["field hidden with display", form(`<input id=u name=username>
    <input id=p type=password style="display:none">`), {u: "ana", p: ""}, undefined, 0],
  ...[["opacity", "opacity:0.01"], ["opacity of a filter", "filter:opacity(0)"],
      ["visibility", "visibility:hidden"], ["size", "width:1px;height:1px;padding:0;border:0"],
      ["position outside the page", "position:absolute;left:-5000px"],
      ["clipping", "position:absolute;clip-path:inset(50%)"]].map(([name, style]) =>
    [`password hidden with ${name}`, form(`<input id=p type=password style="${style}">`),
     {p: ""}, "hidden or covered"]),
  ["password inside a transparent container",
   `<div style="opacity:0">${form(LOGIN)}</div>`, NONE, "hidden or covered"],
  ["password under another element",
   form(LOGIN) + `<div style="position:fixed;inset:0;background:#fff">Win a prize</div>`,
   NONE, "hidden or covered"],
  ["username hidden beside a visible password",
   form(`<input id=u name=username style="opacity:0"><input id=p type=password>`),
   {u: "", p: "synthetic-password"}],
  ["form that sends over HTTP", form(LOGIN, `action="http://login.test/"`), NONE,
   "does not use HTTPS"],
  ["sandboxed page", form(LOGIN), NONE, "changed", 0,
   {"Content-Security-Policy": "sandbox allow-scripts allow-forms"}],
  ["password field that becomes readable while it is filled",
   form(LOGIN) + `<script>u.addEventListener("input",()=>{p.type="text"})</script>`,
   {u: "ana", p: ""}, "changed", 1],
  ["form that changes its address while it is filled",
   `<form id=x>${LOGIN}</form><script>u.addEventListener("input",()=>{x.action="https://evil.test/"})
    </script>`, {u: "ana", p: ""}, "changed", 1],
  ["form whose fields imitate its methods",
   `<form action="https://evil.test/">${LOGIN}<input name=getAttribute type=hidden>
    <input name=action type=hidden value="/"></form>`, NONE, "https://evil.test"],
  ["button that sends to another website",
   `<form>${LOGIN}<button formaction="https://evil.test/x">Go</button></form>`, NONE,
   "https://evil.test"],
  ["page that replaces the functions of the browser",
   form(LOGIN) + `<script>Document.prototype.querySelectorAll=()=>[];
    Element.prototype.checkVisibility=()=>{throw 1};
    window.extra=()=>({u:u.value,p:p.value,runtime:typeof (window.chrome||{}).runtime,
                       helper:typeof window.pqcWalletPage})</script>`,
   {...BOTH, runtime: "undefined", helper: "undefined"}],
  ["login with a frame of another website",
   form(LOGIN) + `<iframe src="https://evil.test/inner" width=400 height=200></iframe>`, BOTH],
  ["only a frame of another website",
   `<iframe src="https://evil.test/inner" width=400 height=200></iframe>`, {}, "No login field"],
];

// Pages for saving a login: what they send leads to /home, or back to them with "wrong".
const sent = (content, action) => form(content, `method=post action="${action}"`);
const PAGES = {
  "/login": sent(LOGIN, "/login"),
  "/register": sent(`<input id=u name=email type=email><input id=p type=password name=password
    autocomplete=new-password><input id=c type=password name=confirm>`, "/register"),
  "/short": sent(`<input id=p type=password autocomplete=new-password maxlength=6>`, "/short"),
  "/change": sent(`<input id=o type=password name=current autocomplete=current-password>
    <input id=p type=password name=password autocomplete=new-password>
    <input id=c type=password name=confirm autocomplete=new-password>`, "/change"),
  "/step1": sent(`<input id=u name=username autocomplete=username>`, "/step1"),
  "/step2": sent(`<input id=p type=password name=password>`, "/step2"),
  "/script": `<div id=x>${LOGIN}<button type=button onclick="setTimeout(()=>{
    x.innerHTML='<p>Welcome</p>'},300)">Go</button></div>`,
  "/home": `<p id=home>Welcome</p><form><input id=n name=email><button type=button>Subscribe
    </button></form>`,
};

function startServers(directory) {
  execFileSync("openssl", ["req", "-x509", "-newkey", "ec", "-pkeyopt",
    "ec_paramgen_curve:prime256v1", "-nodes", "-days", "2", "-subj", "/CN=login.test",
    "-keyout", path.join(directory, "key"), "-out", path.join(directory, "cert")],
    {stdio: "ignore"});
  const respond = (request, response) => {
    if (request.method === "POST") {
      let data = "";
      request.on("data", (part) => { data += part; });
      request.on("end", () => {
        const next = request.url === "/step1" ? "/step2"
          : new URLSearchParams(data).get("password")?.startsWith("wrong") ? request.url : "/home";
        response.writeHead(303, {Location: next}).end();
      });
      return;
    }
    const found = request.headers.host.startsWith("login.test")
      ? CASES[Number(request.url.slice(1))] : undefined;
    const body = found ? found[1] : PAGES[request.url] ?? form(LOGIN);
    response.writeHead(200, {"Content-Type": "text/html", ...(found?.[5] ?? {})});
    response.end(`<!DOCTYPE html><title>t</title><body>${body}
      <script>window.messages=[];addEventListener("message",(e)=>messages.push(e.data))</script>`);
  };
  const options = {key: fs.readFileSync(path.join(directory, "key")),
                   cert: fs.readFileSync(path.join(directory, "cert"))};
  return Promise.all([https.createServer(options, respond), http.createServer(respond)].map(
    (server) => new Promise((resolve) => server.listen(0, "127.0.0.1", () => resolve(server)))));
}

class Browser {
  constructor(binary, directory, home, ports) {
    const profile = path.join(home, binary.includes("brave")
      ? ".config/BraveSoftware/Brave-Browser" : "profile");
    const hosts = path.join(profile, "NativeMessagingHosts");
    fs.mkdirSync(hosts, {recursive: true});
    fs.writeFileSync(path.join(hosts, "ro.pqcwallet.bridge.json"), JSON.stringify({
      name: "ro.pqcwallet.bridge", description: "test", type: "stdio",
      path: path.join(directory, "host.js"), allowed_origins: [`chrome-extension://${ID}/`]}));
    const environment = {...process.env, HOME: home};
    delete environment.XDG_CONFIG_HOME;
    this.process = spawn(binary, [
      "--headless=new", "--no-first-run", "--no-default-browser-check", "--disable-gpu",
      "--password-store=basic", "--ignore-certificate-errors", "--disable-background-networking",
      `--host-resolver-rules=MAP *:443 127.0.0.1:${ports[0]}, MAP *:80 127.0.0.1:${ports[1]}`,
      "--disable-features=HttpsUpgrades,HttpsFirstBalancedModeAutoEnable",
      `--user-data-dir=${profile}`, "--remote-debugging-pipe",
      "--enable-unsafe-extension-debugging", "about:blank"],
      {stdio: ["ignore", "ignore", "ignore", "pipe", "pipe"], detached: true, env: environment});
    this.next = 0;
    this.waiting = new Map();
    let buffer = "";
    this.process.stdio[3].on("error", () => {});
    this.process.stdio[4].on("data", (data) => {
      buffer += data;
      for (let end; (end = buffer.indexOf("\0")) >= 0; buffer = buffer.slice(end + 1)) {
        const message = JSON.parse(buffer.slice(0, end));
        const waiting = this.waiting.get(message.id);
        this.waiting.delete(message.id);
        if (message.error) waiting?.reject(new Error(message.error.message));
        else waiting?.resolve(message.result);
      }
    });
  }
  send(method, params = {}, sessionId = undefined) {
    return new Promise((resolve, reject) => {
      const id = ++this.next;
      this.waiting.set(id, {resolve, reject});
      setTimeout(() => this.waiting.delete(id) && reject(new Error(`no answer: ${method}`)), 15000);
      this.process.stdio[3].write(JSON.stringify({id, method, params, sessionId}) + "\0");
    });
  }
  async open(url) {
    const {targetId} = await this.send("Target.createTarget", {url});
    const page = await this.attach(targetId);
    await this.until(() => page.run(`document.readyState === "complete" &&
                                     location.href !== "about:blank"`));
    return page;
  }
  async attach(targetId) {
    const {sessionId} = await this.send("Target.attachToTarget", {targetId, flatten: true});
    return {
      targetId, sessionId,
      run: async (expression) => {
        const {result, exceptionDetails} = await this.send("Runtime.evaluate", {
          expression, awaitPromise: true, returnByValue: true}, sessionId);
        if (exceptionDetails) throw new Error(exceptionDetails.exception?.description);
        return result.value;
      },
    };
  }
  async until(condition, limit = 8000) {
    for (const end = Date.now() + limit; Date.now() < end; await sleep(40)) {
      const value = await condition();
      if (value) return value;
    }
    return undefined;
  }
  async targets(url) {
    return (await this.send("Target.getTargets")).targetInfos.filter((t) => t.url.includes(url));
  }
  // Opens the popup as the toolbar button does, which also gives access to the page.
  async popup(page) {
    const url = await page.run("location.href");
    const {targetInfos} = await this.send("Target.getTargets", {filter: [{type: "tab"}]});
    await this.send("Extensions.triggerAction",
                    {id: ID, targetId: targetInfos.find((tab) => tab.url === url).targetId});
    return this.attachPopup();
  }
  async attachPopup() {
    const target = await this.until(async () => (await this.targets(`${ID}/popup.html`))[0]);
    if (!target) throw new Error("the popup did not open");
    const popup = await this.attach(target.targetId);
    await this.until(() => popup.run(`!!document.getElementById("status") &&
      !document.getElementById("status").textContent.startsWith("Looking")`));
    popup.status = () => popup.run(`document.getElementById("status").textContent`);
    popup.isOpen = async () => (await this.targets(`${ID}/popup.html`)).length > 0;
    return popup;
  }
  async close(target) {
    await this.send("Target.closeTarget", {targetId: target.targetId}).catch(() => {});
  }
  stop() {
    try { process.kill(-this.process.pid, "SIGKILL"); } catch { /* already closed */ }
  }
}

// Types as a user does; the extension ignores what scripts of a page do.
async function click(browser, page, selector) {
  const box = await page.run(`(({x,y,width,height})=>({x:x+width/2,y:y+height/2}))(
    document.querySelector("${selector}").getBoundingClientRect())`);
  for (const type of ["mousePressed", "mouseReleased"]) {
    await browser.send("Input.dispatchMouseEvent",
                       {type, ...box, button: "left", clickCount: 1}, page.sessionId);
  }
}
async function type(browser, page, values) {
  for (const [id, text] of Object.entries(values)) {
    await page.run(`document.getElementById("${id}").select()`);
    await browser.send("Input.insertText", {text}, page.sessionId);
  }
}

async function testSaving(browser, options, directory, requests) {
  const SITE = "https://shop.test";
  const vault = () => JSON.parse(fs.readFileSync(path.join(directory, "vault.json"), "utf8"))
    .filter(({origin}) => origin === SITE).map(({username, password}) => `${username}:${password}`);
  const popups = () => browser.targets(`${ID}/popup.html`);
  const question = (popup) => popup.run(`document.getElementById("login").hidden ? ""
    : document.getElementById("question").textContent + " " +
      document.getElementById("login-site").textContent`);
  const press = async (popup, id) => {
    await popup.run(`document.getElementById("${id}").click()`);
    await browser.until(() => popup.run(`!/^(Saving|Filling|Reading)/.test(
      document.getElementById("status").textContent)`).catch(() => true));
    await sleep(100);
  };
  const pending = () => options.run(`chrome.storage.session.get().then((all)=>
    Object.keys(all).length)`);
  const end = async (page, popup) => {
    if (popup && await popup.isOpen()) await browser.close(popup);
    await browser.close(page);
    await sleep(150);
  };
  // Signs in and returns the page, with the popup if the extension opened it.
  const signIn = async (address, values, wanted = true) => {
    const page = await browser.open(SITE + address);
    await sleep(300);
    await type(browser, page, values);
    await click(browser, page, "button");
    const opened = await browser.until(async () => (await popups()).length > 0,
                                       wanted ? 8000 : 2500);
    const popup = opened ? await browser.attachPopup() : undefined;
    return {page, popup};
  };

  let {page, popup} = await signIn("/login", {u: "ion", p: "first-password"});
  check(popup && await question(popup) === "Save this login? shop.test", "a new login is offered",
        popup && await question(popup));
  check(await popup.run(`document.getElementById("username").value`) === "ion" &&
        !(await popup.run(`document.documentElement.outerHTML`)).includes("first-password"),
        "  with its username and without its password");
  check(await page.run(`location.pathname`) === "/home", "  after the login succeeded");
  await press(popup, "save");
  check(vault().join() === "ion:first-password", "  and saved", vault());
  check(await pending() === 0, "  and then forgotten by the extension");
  await end(page, popup);

  ({page, popup} = await signIn("/login", {u: "ion", p: "first-password"}, false));
  check(!popup && await pending() === 0, "a saved login is not offered again");
  await end(page, popup);

  ({page, popup} = await signIn("/login", {u: "ion", p: "wrong-password"}, false));
  check(!popup, "a login that failed is not offered");
  await page.run(`location.href="/home"`);
  await sleep(1500);
  check((await popups()).length === 0, "  not even on the next page");
  await end(page, popup);
  check(await pending() === 0, "  and is forgotten when the tab closes");

  ({page, popup} = await signIn("/login", {u: "ion", p: "second-password"}));
  check(popup && (await question(popup)).startsWith("Update"), "a changed password is offered");
  await press(popup, "save");
  check(vault().join() === "ion:second-password", "  and updated", vault());
  await end(page, popup);

  ({page, popup} = await signIn("/change", {o: "second-password", p: "third-password",
                                            c: "third-password"}));
  check(popup && (await question(popup)).startsWith("Update") && await popup.run(
    `document.getElementById("entry").selectedOptions[0].textContent`) === "ion (Saved)",
    "a page that changes the password offers the saved account");
  await press(popup, "save");
  check(vault().join() === "ion:third-password", "  and the new password is the one saved", vault());
  await end(page, popup);

  ({page, popup} = await signIn("/script", {u: "ema", p: "script-password"}));
  check(popup && await popup.run(`document.getElementById("username").value`) === "ema",
        "a login without a navigation is offered");
  await press(popup, "later");
  check(vault().length === 1 && await pending() === 0, "  \"Not now\" forgets it");
  await end(page, popup);

  page = await browser.open(`${SITE}/step1`);
  await sleep(300);
  await type(browser, page, {u: "dan"});
  await click(browser, page, "button");
  await browser.until(() => page.run(`location.pathname === "/step2" && !!window.p`)
    .catch(() => false));
  await sleep(900);
  await type(browser, page, {p: "step-password"});
  await click(browser, page, "button");
  popup = await browser.attachPopup();
  check(await popup.run(`document.getElementById("username").value`) === "dan",
        "a login in two steps is offered with its username");
  fs.writeFileSync(path.join(directory, "locked"), "");
  await press(popup, "save");
  check((await popup.status()).includes("locked") && await pending() === 1,
        "  it waits while PQC Wallet is locked", await popup.status());
  fs.rmSync(path.join(directory, "locked"));
  await end({targetId: popup.targetId});
  popup = await browser.popup(page);
  await press(popup, "save");
  check(vault().includes("dan:step-password"), "  and is saved after that", vault());
  await end(page, popup);

  // A generated password: created, saved, modified and filled without copying it
  page = await browser.open(`${SITE}/register`);
  await sleep(300);
  await type(browser, page, {u: "eva@shop.test"});
  popup = await browser.popup(page);
  await popup.run(`document.getElementById("length").value = 24`);
  await press(popup, "generate");
  let values = await page.run(VALUES);
  check(values.p.length === 24 && values.p === values.c && values.u === "eva@shop.test",
        "a password is generated and filled, with its confirmation", values);
  check((await question(popup)).startsWith("Save"), "  and offered before the form is sent");
  await end({targetId: popup.targetId});
  await click(browser, page, "button");
  popup = await browser.attachPopup();
  check(await popup.run(`document.getElementById("username").value`) === "eva@shop.test",
        "  and again after it");
  await press(popup, "save");
  check(vault().includes(`eva@shop.test:${values.p}`), "  and saved");
  await end(page, popup);

  page = await browser.open(`${SITE}/change`);
  await sleep(300);
  await type(browser, page, {o: values.p});
  popup = await browser.popup(page);
  await press(popup, "generate");
  const changed = await page.run(VALUES);
  check(changed.o === values.p && changed.p === changed.c && changed.p !== values.p,
        "a generated password does not replace the current one in the page");
  check((await question(popup)).startsWith("Save") &&
        await popup.run(`document.getElementById("username").value`) === "",
        "  and no saved account is assumed for it");
  await popup.run(`{const e=document.getElementById("entry");
    e.value=[...e.options].find((o)=>o.textContent.startsWith("eva")).value;
    e.dispatchEvent(new Event("change"))}`);
  check((await question(popup)).startsWith("Update"), "  the user chooses the account");
  await press(popup, "save");
  check(vault().includes(`eva@shop.test:${changed.p}`), "  which is updated");
  await end(page, popup);

  page = await browser.open(`${SITE}/login`);
  popup = await browser.popup(page);
  const index = await popup.run(`[...document.querySelectorAll(".account")].findIndex(
    (b)=>b.textContent.startsWith("eva"))`);
  await choose(browser, popup, `.account:nth-child(${index + 1})`);
  check(same(await page.run(VALUES), {u: "eva@shop.test", p: changed.p}),
        "  and then filled in the login page");
  await end(page, popup);

  page = await browser.open(`${SITE}/short`);
  popup = await browser.popup(page);
  const generated = requests().split("generate-password").length;
  await press(popup, "generate");
  check((await popup.status()).includes("short") && (await page.run(VALUES)).p === "" &&
        requests().split("generate-password").length === generated,
        "no password is generated for a field that would cut it", await popup.status());
  await end(page, popup);

  // On request, before the login is sent
  page = await browser.open(`${SITE}/login`);
  await sleep(300);
  await type(browser, page, {u: "ion", p: "typed-password"});
  popup = await browser.popup(page);
  await press(popup, "read");
  check((await question(popup)).startsWith("Update"), "a typed login can be saved on request");
  await end(page, popup);

  // Another username that already exists is offered as an update.
  page = await browser.open(`${SITE}/login`);
  await sleep(300);
  await type(browser, page, {p: "typed-password"});
  popup = await browser.popup(page);
  await press(popup, "read");
  await popup.run(`{const e=document.getElementById("entry");e.value="";
    e.dispatchEvent(new Event("change"));document.getElementById("username").value="dan"}`);
  await press(popup, "save");
  check((await popup.status()).includes("already saved") &&
        (await question(popup)).startsWith("Update") && vault().includes("dan:step-password"),
        "an existing account is never replaced by saving a new one", await popup.status());
  await end(page, popup);

  // Scripts of the page
  page = await browser.open(`${SITE}/login`);
  await sleep(300);
  await page.run(`u.value="fake";p.value="fake-password";
    document.querySelector("button").click()`);
  await sleep(2000);
  check((await popups()).length === 0 && await pending() === 0,
        "a login sent by a script of the page is ignored");
  await end(page);

  ({page, popup} = await signIn("/login", {u: "zoe", p: "never-password"}));
  await press(popup, "never");
  await end(page, popup);
  ({page, popup} = await signIn("/login", {u: "zoe", p: "never-password"}, false));
  check(!popup && await pending() === 0 && !vault().some((login) => login.startsWith("zoe")),
        "\"Never here\" stops the question for the website");
  await end(page, popup);
  const stored = JSON.stringify(await options.run(`chrome.storage.local.get()`));
  check(JSON.stringify(Object.keys(JSON.parse(stored)).sort()) ===
        `["generator","never","token"]` && !/-password|@/.test(stored),
        "no login is written to the storage of the extension", Object.keys(JSON.parse(stored)));
  const list = await browser.open(`chrome-extension://${ID}/options.html`);
  await browser.until(() => list.run(`!!document.querySelector("#sites button")`));
  check((await list.run(`document.getElementById("sites").textContent`)).startsWith(SITE),
        "the options list the website");
  await list.run(`document.querySelector("#sites button").click()`);
  await browser.until(() => list.run(`document.getElementById("never").hidden`));
  check(!(await list.run(`chrome.storage.local.get("never")`)).never.length, "  and remove it");
  await list.run(`chrome.storage.local.set({save:false})`);
  await sleep(500);
  ({page, popup} = await signIn("/login", {u: "zoe", p: "never-password"}, false));
  check(!popup && await pending() === 0, "nothing is watched when the option is off");
  await end(page, popup);
}

// Chooses the first account and returns the message that stays, or undefined if the popup closed.
async function choose(browser, popup, selector = ".account") {
  await popup.run(`document.querySelector("${selector}").click()`);
  let status;
  await browser.until(async () => {
    try {
      status = await popup.isOpen() ? await popup.status() : undefined;
    } catch {
      status = undefined;
    }
    return !status?.startsWith("Filling");
  });
  return status;
}

const VALUES = `({...Object.fromEntries([...document.querySelectorAll("input[id]")].map(
  (i) => [i.id, Object.getOwnPropertyDescriptor(HTMLInputElement.prototype, "value").get.call(i)])),
  ...(window.extra ? window.extra() : {})})`;
const same = (actual, expected) => Object.entries(expected).every(([k, v]) => actual[k] === v);

async function test(binary) {
  const directory = fs.mkdtempSync(path.join(os.tmpdir(), "pqcwallet-extension-"));
  const requests = () => fs.existsSync(path.join(directory, "requests.log"))
    ? fs.readFileSync(path.join(directory, "requests.log"), "utf8") : "";
  const passwords = () => requests().split("\n").filter((l) => l.startsWith("get-password")).length;
  const servers = await startServers(directory);
  let browser;
  try {
    fs.copyFileSync(path.join(__dirname, "browser_extension_host.js"),
                    path.join(directory, "host.js"));
    execFileSync(path.join(ROOT, "browser_extension/build.sh"), [path.join(directory, "ext")],
                 {stdio: "ignore"});
    const ports = servers.map((server) => server.address().port);
    browser = new Browser(binary, directory, path.join(directory, "home"), ports);
    const extension = path.join(directory, "ext/chromium");
    const loaded = await browser.send("Extensions.loadUnpacked", {path: extension});
    check(loaded.id === ID, "the extension has the identifier that the bridge accepts", loaded);

    // Connection
    let page = await browser.open("https://login.test/0");
    let popup = await browser.popup(page);
    check((await popup.status()).includes("not approved") &&
          await popup.run(`document.getElementById("options").textContent`) === "Connect",
          "a browser that is not connected is told to connect");
    check(!requests().includes("find-logins"), "nothing is requested without a token");
    await browser.close(popup);
    await browser.close(page);
    const options = await browser.open(`chrome-extension://${ID}/options.html`);
    await browser.until(() => options.run(
      `document.getElementById("status").textContent.includes("unlocked")`));
    check((await options.run(`document.getElementById("shortcut").textContent`))
      .includes("opens the accounts"), "the browser assigned the shortcut");
    await options.run(`window.codes=[];new MutationObserver(()=>codes.push(
      document.getElementById("code").textContent)).observe(document.getElementById("code"),
      {childList:true});document.getElementById("connect").click()`);
    check(await browser.until(() => options.run(
      `document.getElementById("status").textContent.startsWith("Connected")`)),
      "the browser is connected from the options page");
    check(/^\d{3} \d{3}$/.test((await options.run("codes"))[0]), "the code is shown");

    // Every page
    for (const [index, [name, , expected, message, count]] of CASES.entries()) {
      const before = passwords();
      page = await browser.open(`https://login.test/${index}`);
      await sleep(name.includes("script") ? 200 : 0);
      popup = await browser.popup(page);
      const status = await choose(browser, popup);
      const values = await page.run(VALUES);
      check(same(values, expected) && (message ? status?.includes(message) : !status),
            name, {values, status});
      const wanted = count ?? (message ? 0 : 1);
      check(passwords() - before === wanted,
            wanted ? "  the password was requested once" : "  the password was not requested");
      if (status?.includes("https://evil.test")) {
        await choose(browser, popup, "#confirm");
        check(same(await page.run(VALUES), BOTH), "  filled after the user confirmed");
      }
      if (name.includes("frame of another")) {
        const frame = await browser.attach((await browser.targets("evil.test/inner"))[0].targetId);
        const inner = await frame.run(`({...${VALUES}, messages: messages.length})`);
        check(same(inner, {...NONE, messages: 0}), "  the other website received nothing", inner);
      }
      if (await popup.isOpen()) await browser.close(popup);
      await browser.close(page);
    }

    // Addresses
    for (const address of ["https://evil.test/", "https://login.test.evil.test/",
                           "https://sub.login.test/"]) {
      const before = passwords();
      page = await browser.open(address);
      popup = await browser.popup(page);
      check((await popup.status()).startsWith("No accounts") &&
            await popup.run(`document.querySelectorAll(".account").length`) === 0 &&
            passwords() === before, `no account for ${address}`, await popup.status());
      // Not even if the popup were to ask
      const forced = await popup.run(`chrome.tabs.query({active:true,currentWindow:true}).then(
        ([t])=>chrome.runtime.sendMessage({type:"fill",tabId:t.id,origin:"https://login.test",
        entry:"${"cd".repeat(16)}",username:"ana"}))`);
      check(forced.error === "page_changed" && passwords() === before,
            "  an account of another website is refused", forced);
      await browser.close(popup);
      await browser.close(page);
    }
    page = await browser.open("http://login.test/0");
    popup = await browser.popup(page);
    check((await popup.status()).includes("HTTPS") && same(await page.run(VALUES), NONE),
          "nothing for a page without HTTPS", await popup.status());
    await browser.close(popup);
    await browser.close(page);

    // The page goes elsewhere while PQC Wallet waits for the user.
    for (const next of ["https://evil.test/", "https://slow.test/other"]) {
      page = await browser.open("https://slow.test/");
      popup = await browser.popup(page);
      await popup.run(`document.querySelector(".account").click()`);
      await sleep(500);
      await page.run(`location.href = "${next}"`);
      await sleep(2500);
      check(same(await page.run(VALUES), NONE) && await page.run("location.href") === next,
            `nothing is filled after a navigation to ${next}`, await page.run(VALUES));
      if (await popup.isOpen()) await browser.close(popup);
      await browser.close(page);
    }

    // The token
    const stored = await options.run(`chrome.storage.local.get()`);
    check(Object.keys(stored).join() === "token", "only the token is stored", Object.keys(stored));

    // Icons: only with access to every page, which a browser without a window cannot ask
    // for. The access is given here by another manifest.
    page = await browser.open("https://login.test/0");
    await sleep(600);
    check(await page.run(`document.documentElement.lastElementChild.tagName`) === "BODY",
          "no icon without the permission");
    await browser.close(page);
    const manifest = JSON.parse(fs.readFileSync(path.join(extension, "manifest.json")));
    manifest.host_permissions = manifest.optional_host_permissions;
    delete manifest.optional_host_permissions;
    fs.writeFileSync(path.join(extension, "manifest.json"), JSON.stringify(manifest));
    await browser.send("Extensions.loadUnpacked", {path: extension});
    await sleep(1000);
    page = await browser.open("https://login.test/0");
    const hasIcon = () => page.run(`document.documentElement.lastElementChild.tagName === "DIV" &&
      document.documentElement.lastElementChild.shadowRoot === null`);
    check(await browser.until(hasIcon), "an icon is shown with the permission");
    const before = requests();
    const box = await page.run(`(({right,top,height})=>({x:right-17,y:top+height/2}))(
      u.getBoundingClientRect())`);
    await page.run(`document.documentElement.lastElementChild.click();
      document.elementFromPoint(${box.x},${box.y}).click()`);
    await sleep(500);
    check((await browser.targets("popup.html")).length === 0 && requests() === before,
          "a script of the page cannot use the icon");
    const {sessionId} = await browser.send("Target.attachToTarget",
                                           {targetId: page.targetId, flatten: true});
    for (const type of ["mousePressed", "mouseReleased"]) {
      await browser.send("Input.dispatchMouseEvent",
                         {type, ...box, button: "left", clickCount: 1}, sessionId);
    }
    popup = await browser.attachPopup();
    check(same(await page.run(VALUES), NONE), "the icon opens the popup and fills nothing");
    check(await choose(browser, popup) === undefined && same(await page.run(VALUES), BOTH),
          "the account chosen in the popup is filled");
    await browser.close(page);

    const settings = await browser.open(`chrome-extension://${ID}/options.html`);
    await testSaving(browser, settings, directory, requests);
  } catch (error) {
    check(false, error.stack);
  } finally {
    browser?.stop();
    servers.forEach((server) => { server.closeAllConnections(); server.close(); });
    await sleep(300);
    fs.rmSync(directory, {recursive: true, force: true, maxRetries: 5, retryDelay: 200});
  }
}

(async () => {
  const wanted = process.argv.length > 2 ? process.argv.slice(2)
    : ["google-chrome", "chromium", "brave-browser"];
  const found = wanted.filter((name) => spawnSync(name, ["--version"]).status === 0);
  if (found.length === 0) {
    console.log("No Chromium-based browser was found.");
    process.exit(77);
  }
  for (const binary of process.argv.length > 2 ? found : found.slice(0, 1)) {
    console.log(`== ${binary}`);
    await test(binary);
  }
  console.log(failures === 0 ? "All browser extension tests passed" : `${failures} tests FAILED`);
  process.exit(failures === 0 ? 0 : 1);
})();
