// Decides what goes into a page. The address always comes from the browser, never from the
// page, and PQC Wallet checks it again.

import {WalletError, authorized} from "./native.js";

// Content scripts must not be able to read the token.
chrome.storage.local.setAccessLevel?.({accessLevel: "TRUSTED_CONTEXTS"});

async function tabOrigin(tabId) {
  const {url} = await chrome.tabs.get(tabId);
  const address = URL.canParse(url ?? "") ? new URL(url) : undefined;
  if (address?.protocol !== "https:") {
    throw new WalletError("unsupported_page");
  }
  return address.origin;
}

async function accounts({tabId}) {
  const origin = await tabOrigin(tabId);
  const {logins, truncated} = await authorized("find-logins", {origin});
  return {origin, logins, truncated};
}

async function inject(injection) {
  try {
    return await chrome.scripting.executeScript(injection);
  } catch {
    throw new WalletError("page_unavailable");
  }
}

// The frame that will be filled. Frames learn nothing except the address of the tab.
async function findTarget(tabId, origin) {
  const target = {tabId, allFrames: true};
  await inject({target, files: ["page.js"]});
  const frames = (await inject({
    target, args: [origin], func: (expected) => globalThis.pqcWalletPage?.scan(expected),
  })).sort((a, b) => a.frameId - b.frameId);
  const found = frames.find(({result}) => result?.kind === "password") ??
                frames.find(({result}) => result?.kind === "username");
  if (!found) {
    const reasons = frames.map(({result}) => result?.reason).filter(Boolean);
    throw new WalletError(reasons.find((reason) => reason !== "no_fields" &&
                                                   reason !== "page_changed") ??
                          reasons[0] ?? "page_unavailable");
  }
  return found;
}

async function fill({tabId, origin, entry, username, destination}) {
  if (await tabOrigin(tabId) !== origin) {
    throw new WalletError("page_changed");
  }
  const {frameId, documentId, result: {kind, destination: actual}} =
    await findTarget(tabId, origin);
  if (actual && actual !== destination) {
    return {destination: actual}; // The user decides
  }
  const login = {username};
  if (kind === "password") {
    const reply = await authorized("get-password", {origin, entry});
    login.username = reply.username;
    login.password = reply.password;
  }
  // PQC Wallet may have waited for the user. A document identifier no longer matches after
  // a navigation; where it is missing, fill() itself checks the address.
  if (await tabOrigin(tabId) !== origin) {
    throw new WalletError("page_changed");
  }
  const [filled] = await inject({
    target: documentId ? {tabId, documentIds: [documentId]} : {tabId, frameIds: [frameId]},
    args: [{origin, kind, destination: actual ?? null, ...login}],
    func: (request) => globalThis.pqcWalletPage?.fill(
      {...request, destination: request.destination ?? undefined}),
  });
  if (filled?.result !== "ok") {
    throw new WalletError(filled?.result ?? "page_changed");
  }
  return {filled: kind};
}

// The popup closes when the user goes to PQC Wallet, so a failure is also shown here.
async function mark(tabId, text) {
  await chrome.action.setBadgeText({tabId, text}).catch(() => {});
}

// The icons need access to every HTTPS page, which the user grants in the options.
async function updateIcons() {
  const allowed = await chrome.permissions.contains({origins: ["https://*/*"]});
  const registered = await chrome.scripting.getRegisteredContentScripts({ids: ["icons"]});
  if (allowed && registered.length === 0) {
    await chrome.scripting.registerContentScripts([{
      id: "icons", matches: ["https://*/*"], js: ["page.js", "icon.js"],
      runAt: "document_idle"}]);
  } else if (!allowed && registered.length > 0) {
    await chrome.scripting.unregisterContentScripts({ids: ["icons"]});
  }
}
let iconUpdate = Promise.resolve();
const scheduleIcons = () => {
  iconUpdate = iconUpdate.then(updateIcons).catch((error) => console.error(error.message));
};
chrome.permissions.onAdded.addListener(scheduleIcons);
chrome.permissions.onRemoved.addListener(scheduleIcons);
chrome.runtime.onInstalled.addListener(scheduleIcons);
chrome.runtime.onStartup.addListener(scheduleIcons);

async function handle(message, sender) {
  if (!sender.url?.startsWith(chrome.runtime.getURL(""))) {
    // An icon in a page can only open the popup, where the user chooses.
    if (message?.type === "open" && sender.tab) {
      await chrome.action.openPopup({windowId: sender.tab.windowId});
    }
    return {};
  }
  await mark(message.tabId, "");
  switch (message.type) {
    case "accounts":
      return accounts(message);
    case "fill":
      try {
        return await fill(message);
      } catch (error) {
        await mark(message.tabId, "!");
        throw error;
      }
    default:
      throw new WalletError("internal");
  }
}

chrome.runtime.onMessage.addListener((message, sender, respond) => {
  if (sender.id !== chrome.runtime.id) {
    return false;
  }
  handle(message, sender).then(respond, (error) => respond({error: error.code ?? "internal"}));
  return true;
});
