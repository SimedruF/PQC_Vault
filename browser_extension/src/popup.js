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
    show(`Warning: this form sends your ${type === "fill-card" ? "card" : "login"} to another address: ${reply.destination}`);
    element("confirm").hidden = false;
    element("confirm").onclick = () => write(type, {...fields, destination: reply.destination});
  } else if (reply?.filled === "new") {
    show("The new password was filled in the page.");
    await showLogin();
  } else if (reply?.partial) {
    show("The card was filled, but not every field. Check the expiry date and complete the rest.");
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

// One line with the name and a smaller one below
function createChoice(text, detail, choose) {
  const button = document.createElement("button");
  button.className = "account";
  const name = document.createElement("span");
  name.textContent = text;
  const more = document.createElement("span");
  more.className = "muted";
  more.textContent = detail;
  button.append(name, more);
  button.addEventListener("click", choose);
  return button;
}

// Without access to the frames of the processor, the browser asks for it. It may close this
// popup; then the user opens it again.
function askAccess({access, name}) {
  show(`The card fields of this page belong to ${name}. Allow PQC Wallet to fill them? ` +
       "If this window closes, open it again.");
  element("show-cards").textContent = `Allow for ${name}`;
  element("show-cards").hidden = false;
  element("show-cards").onclick = async () => {
    if (await chrome.permissions.request({origins: [access]})) {
      await findCards();
    }
  };
}

async function findCards() {
  const reply = await run("Looking for a payment form…", "cards");
  if (reply) {
    showCards(reply);
  }
}

function showCards({origin, cards, processor, ...missing}) {
  if (!cards) {
    askAccess(missing);
    return;
  }
  element("show-cards").hidden = true;
  show(cards.length === 0 ? "This page asks for a card, but none is saved in PQC Wallet."
       : (processor ? `The card fields belong to ${processor.slice("https://".length)}. ` : "") +
         "Choose what to fill. PQC Wallet asks you to approve a card; you type its CVV.");
  element("cards").replaceChildren(...cards.map(({entry, label, digits, expires}) =>
    createChoice(label, `•••• ${digits}, expires ${expires}`,
                 () => write("fill-card", {origin, entry}))));
}

function showAccounts({origin, logins, truncated}) {
  element("site").textContent = origin.slice("https://".length);
  show(logins.length === 0 ? "No accounts for this exact address."
       : truncated ? "Only the first accounts are shown." : "Choose an account to fill.");
  element("accounts").replaceChildren(...logins.map(({entry, username, title}) =>
    createChoice(username, title, () => write("fill", {origin, entry, username}))));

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
  // Without a payment form this is not an error; the button tells the reason.
  const payment = await chrome.runtime.sendMessage({type: "cards", tabId: tab.id});
  if (!payment.error) {
    showCards(payment);
  } else {
    element("show-cards").hidden = false;
    element("show-cards").onclick = findCards;
  }
}
