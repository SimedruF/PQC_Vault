import {describe} from "./messages.js";

const element = (id) => document.getElementById(id);
const show = (text) => { element("status").textContent = text; };
const [tab] = await chrome.tabs.query({active: true, currentWindow: true});

async function ask(type, fields = {}) {
  const reply = await chrome.runtime.sendMessage({type, tabId: tab.id, ...fields});
  if (reply.error) {
    show(describe(reply.error));
    if (reply.error === "not_associated") {
      element("options").textContent = "Connect";
      element("options").className = "primary";
    }
    return undefined;
  }
  return reply;
}

// Runs one action at a time; the popup may also close meanwhile.
async function run(text, type, fields) {
  for (const button of document.querySelectorAll("button")) {
    button.disabled = true;
  }
  show(text);
  const reply = await ask(type, fields);
  for (const button of document.querySelectorAll("button")) {
    button.disabled = false;
  }
  return reply;
}

// Fills a saved or a new password. The user decides if the form sends it elsewhere.
async function write(type, fields) {
  element("confirm").hidden = true;
  const reply = await run("Filling… PQC Wallet may ask you to approve.", type, fields);
  if (reply?.destination) {
    show(`Warning: this form sends your login to another address: ${reply.destination}`);
    element("confirm").hidden = false;
    element("confirm").onclick = () => write(type, {...fields, destination: reply.destination});
  } else if (reply?.filled === "new") {
    show("The new password was filled in the page.");
    await showLogin();
  } else if (reply?.filled) {
    window.close();
  } else if (type === "generate") {
    const text = element("status").textContent;
    await showLogin(); // Generated, even if the page did not take it
    show(text);
  }
}

// The question about a login that was typed or generated in this tab
async function showLogin() {
  const login = (await ask("login"))?.login;
  element("login").hidden = !login || login.state === "saved";
  if (element("login").hidden) {
    return login;
  }
  const site = login.origin.slice("https://".length);
  const choose = login.state === "choose";
  element("login-site").textContent = site;
  element("username").value = login.username ?? "";
  element("username").readOnly = login.state === "changed";
  element("entry").hidden = !choose;
  // The page did not show the account: an existing one is never assumed for a new password.
  element("entry").replaceChildren(...(login.logins ?? []).map(
    ({entry, username, title}) => new Option(`${username} (${title})`, entry)),
    new Option("New account", ""));
  element("entry").value = choose && !login.generated ? login.logins[0].entry : "";
  const showChoice = () => {
    const existing = element("entry").value !== "";
    const update = existing || login.state === "changed";
    element("question").textContent = update ? "Update the saved password?" : "Save this login?";
    element("save").textContent = update ? "Update" : "Save";
    element("username-row").hidden = existing;
    element("username").required = !existing;
    element("login-note").textContent =
      update ? "PQC Wallet will ask you to approve."
      : login.generated ? "Save it before you close this tab, or the password is lost." : "";
  };
  element("entry").onchange = showChoice;
  showChoice();
  element("login").onsubmit = async (event) => {
    event.preventDefault();
    const saved = await run("Saving… PQC Wallet may ask you to approve.", "save", {
      username: element("username").value.trim(),
      entry: element("entry").value || login.entry});
    if (saved) {
      element("login").hidden = true;
      show("Saved in PQC Wallet.");
      setTimeout(() => window.close(), 1200);
    } else {
      const text = element("status").textContent;
      await showLogin();
      show(text);
    }
  };
  for (const [id, never] of [["later", false], ["never", true]]) {
    element(id).onclick = async () => {
      if (await ask("dismiss", {never})) {
        window.close();
      }
    };
  }
  return login;
}

function showAccounts({origin, logins, truncated}) {
  element("site").textContent = origin.slice("https://".length);
  show(logins.length === 0 ? "No accounts for this exact address."
       : truncated ? "Only the first accounts are shown." : "Choose an account to fill.");
  element("accounts").replaceChildren(...logins.map((login) => {
    const button = document.createElement("button");
    button.className = "account";
    const name = document.createElement("span");
    name.textContent = login.username;
    const title = document.createElement("span");
    title.className = "muted";
    title.textContent = login.title;
    button.append(name, title);
    button.addEventListener("click", () => write(
      "fill", {origin, entry: login.entry, username: login.username}));
    return button;
  }));

  element("more").hidden = false;
  element("generate").addEventListener("click", async () => {
    if (!element("length").reportValidity()) {
      return;
    }
    const generator = {length: element("length").valueAsNumber,
                       symbols: element("symbols").checked};
    await chrome.storage.local.set({generator});
    await write("generate", {origin, ...generator});
  });
  element("read").addEventListener("click", async () => {
    if (await run("Reading the page…", "read-typed", {origin})) {
      const login = await showLogin();
      if (login) {
        show(login.state === "saved" ? "This login is already saved." : "");
      }
    }
  });
}

element("options").addEventListener("click", () => {
  chrome.runtime.openOptionsPage();
  window.close();
});

const {generator} = await chrome.storage.local.get("generator");
if (generator) {
  element("length").value = generator.length;
  element("symbols").checked = generator.symbols;
}
const login = await showLogin();
const found = await ask("accounts");
if (found) {
  showAccounts(found);
  if (!login || login.state === "saved") {
    element("accounts").firstElementChild?.focus();
  }
}
