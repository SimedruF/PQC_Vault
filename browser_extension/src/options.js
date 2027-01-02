import {describe} from "./messages.js";
import {request, savedToken} from "./native.js";
import {allowedProcessors} from "./processors.js";

const PAGE_ACCESS = {origins: ["https://*/*"]};
const element = (id) => document.getElementById(id);
const show = (text) => { element("status").textContent = text; };

async function browserName() {
  if (chrome.runtime.getBrowserInfo) {
    return (await chrome.runtime.getBrowserInfo()).name;
  }
  if (await navigator.brave?.isBrave()) {
    return "Brave";
  }
  const brands = navigator.userAgentData?.brands.map(({brand}) => brand) ?? [];
  return ["Google Chrome", "Chromium"].find((name) => brands.includes(name)) ?? "Browser";
}

// Six digits without a preference for small values
function randomCode() {
  const value = new Uint32Array(1);
  do {
    crypto.getRandomValues(value);
  } while (value[0] >= 4294000000);
  return String(value[0] % 1000000).padStart(6, "0");
}

async function refresh() {
  try {
    const {locked} = await request("status");
    const saved = await savedToken();
    show(locked ? describe("locked")
         : saved ? "PQC Wallet is unlocked. This browser was connected before; connect again only " +
                   "if it is no longer approved."
         : "PQC Wallet is unlocked. Connect this browser to use it.");
  } catch (error) {
    show(describe(error.code));
  }
}

element("connect").addEventListener("click", async () => {
  const code = randomCode();
  element("connect").disabled = true;
  element("code").textContent = `${code.slice(0, 3)} ${code.slice(3)}`;
  element("pairing").hidden = false;
  show("Waiting for your approval in PQC Wallet…");
  try {
    const {token} = await request("associate", {browser: await browserName(), code});
    await chrome.storage.local.set({token});
    show("Connected. You can close this page.");
  } catch (error) {
    show(describe(error.code));
  }
  element("pairing").hidden = true;
  element("connect").disabled = false;
});

// Both features use the same access, which is given back when neither is wanted.
const FEATURES = ["icons", "save"];

async function showFeatures() {
  const allowed = await chrome.permissions.contains(PAGE_ACCESS);
  const saved = await chrome.storage.local.get(FEATURES);
  for (const id of FEATURES) {
    element(id).checked = allowed && saved[id] !== false;
  }
}

for (const id of FEATURES) {
  element(id).addEventListener("change", async () => {
    const wanted = Object.fromEntries(FEATURES.map((name) => [name, element(name).checked]));
    if (element(id).checked) {
      await chrome.permissions.request(PAGE_ACCESS); // First, while the click still counts
    }
    await chrome.storage.local.set(wanted);
    if (!Object.values(wanted).includes(true)) {
      await chrome.permissions.remove(PAGE_ACCESS);
    }
    await showFeatures();
    await showProcessors();
  });
}

// Access to the frames of payment processors, given from the popup
async function showProcessors() {
  const all = await chrome.permissions.contains(PAGE_ACCESS);
  const allowed = all ? [] : await allowedProcessors();
  element("processors").hidden = allowed.length === 0;
  element("frames").replaceChildren(...allowed.map(({name, access}) => {
    const item = document.createElement("li");
    const button = document.createElement("button");
    button.textContent = "Remove";
    button.addEventListener("click", async () => {
      await chrome.permissions.remove({origins: [access]});
      await showProcessors();
    });
    item.append(name, " ", button);
    return item;
  }));
}

async function showNever() {
  const {never = []} = await chrome.storage.local.get("never");
  element("never").hidden = never.length === 0;
  element("sites").replaceChildren(...never.map((origin) => {
    const item = document.createElement("li");
    const button = document.createElement("button");
    button.textContent = "Remove";
    button.addEventListener("click", async () => {
      await chrome.storage.local.set({never: never.filter((other) => other !== origin)});
      await showNever();
    });
    item.append(origin, " ", button);
    return item;
  }));
}

await showFeatures();
await showProcessors();
await showNever();
const [{shortcut}] = await chrome.commands.getAll();
element("shortcut").textContent = shortcut
  ? `${shortcut} opens the accounts of the page; Enter fills the first one.`
  : "The browser did not assign a shortcut, because it is already used.";
await refresh();
