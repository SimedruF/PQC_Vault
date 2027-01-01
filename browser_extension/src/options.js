import {describe} from "./messages.js";
import {request, savedToken} from "./native.js";

const ICON_ACCESS = {origins: ["https://*/*"]};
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

element("icons").addEventListener("change", async ({target}) => {
  await (target.checked ? chrome.permissions.request(ICON_ACCESS)
                        : chrome.permissions.remove(ICON_ACCESS));
  target.checked = await chrome.permissions.contains(ICON_ACCESS);
});

element("icons").checked = await chrome.permissions.contains(ICON_ACCESS);
const [{shortcut}] = await chrome.commands.getAll();
element("shortcut").textContent = shortcut
  ? `${shortcut} opens the accounts of the page; Enter fills the first one.`
  : "The browser did not assign a shortcut, because it is already used.";
await refresh();
