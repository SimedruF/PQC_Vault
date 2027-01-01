import {describe} from "./messages.js";

const element = (id) => document.getElementById(id);
const show = (text) => { element("status").textContent = text; };

async function ask(message) {
  const reply = await chrome.runtime.sendMessage(message);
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

function setBusy(busy) {
  for (const button of document.querySelectorAll("button")) {
    button.disabled = busy;
  }
}

async function fill(tabId, origin, login, destination) {
  element("confirm").hidden = true;
  setBusy(true);
  show("Filling… PQC Wallet may ask you to approve.");
  const reply = await ask({type: "fill", tabId, origin, entry: login.entry,
                           username: login.username, destination});
  setBusy(false);
  if (reply?.filled) {
    window.close();
  } else if (reply?.destination) {
    show(`Warning: this form sends your login to another address: ${reply.destination}`);
    element("confirm").hidden = false;
    element("confirm").onclick = () => fill(tabId, origin, login, reply.destination);
  }
}

element("options").addEventListener("click", () => {
  chrome.runtime.openOptionsPage();
  window.close();
});

const [tab] = await chrome.tabs.query({active: true, currentWindow: true});
const found = await ask({type: "accounts", tabId: tab.id});
if (found) {
  element("site").textContent = found.origin.slice("https://".length);
  show(found.logins.length === 0 ? "No accounts for this exact address."
       : found.truncated ? "Only the first accounts are shown." : "Choose an account to fill.");
  for (const login of found.logins) {
    const button = document.createElement("button");
    button.className = "account";
    const name = document.createElement("span");
    name.textContent = login.username;
    const title = document.createElement("span");
    title.className = "muted";
    title.textContent = login.title;
    button.append(name, title);
    button.addEventListener("click", () => fill(tab.id, found.origin, login));
    element("accounts").append(button);
  }
  element("accounts").firstElementChild?.focus();
}
