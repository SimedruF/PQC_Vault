// Decides what goes into a page. The address always comes from the browser, never from the
// page, and PQC Wallet checks it again.

import {WalletError, authorized} from "./native.js";
import * as typed from "./typed.js";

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

// Calls a function of page.js in every frame. Frames learn nothing except the address of
// the tab.
async function askFrames(tabId, origin, name) {
  const target = {tabId, allFrames: true};
  await inject({target, files: ["page.js"]});
  const frames = await inject({
    target, args: [name, origin],
    func: (method, expected) => globalThis.pqcWalletPage?.[method](expected),
  });
  return frames.sort((a, b) => a.frameId - b.frameId);
}

// The frame that will be filled
async function findTarget(tabId, origin, name = "scan") {
  const frames = await askFrames(tabId, origin, name);
  const found = frames.find(({result}) => result?.kind && result.kind !== "username") ??
                frames.find(({result}) => result?.kind);
  if (!found) {
    const reasons = frames.map(({result}) => result?.reason).filter(Boolean);
    const usual = ["no_fields", "no_card_fields", "page_changed"];
    throw new WalletError(reasons.find((reason) => !usual.includes(reason)) ??
                          reasons[0] ?? "page_unavailable");
  }
  return found;
}

// The cards are requested only for a page that asks for one.
async function cards({tabId}) {
  const origin = await tabOrigin(tabId);
  await findTarget(tabId, origin, "hasCard");
  const {cards, truncated} = await authorized("find-cards", {origin});
  return {origin, cards, truncated};
}

// PQC Wallet always asks the user before it sends a card.
async function fillCard({tabId, origin, entry, destination}) {
  if (await tabOrigin(tabId) !== origin) {
    throw new WalletError("page_changed");
  }
  const found = await findTarget(tabId, origin, "scanCard");
  const {destination: actual} = found.result;
  if (actual && actual !== destination) {
    return {destination: actual};
  }
  const {number, holder, month, year} = await authorized("get-card", {origin, entry});
  const result = await write(tabId, origin, found, {card: {number, holder, month, year}},
                             "fillCard");
  if (result === "partial") {
    await mark(tabId, "!");
  }
  return {filled: "card", partial: result === "partial"};
}

async function fill({tabId, origin, entry, username, destination}) {
  if (await tabOrigin(tabId) !== origin) {
    throw new WalletError("page_changed");
  }
  const found = await findTarget(tabId, origin);
  const {kind, destination: actual} = found.result;
  if (actual && actual !== destination) {
    return {destination: actual}; // The user decides
  }
  const login = {username};
  if (kind === "password") {
    const reply = await authorized("get-password", {origin, entry});
    login.username = reply.username;
    login.password = reply.password;
  }
  await write(tabId, origin, found, login);
  return {filled: kind};
}

async function write(tabId, origin, {frameId, documentId, result: {kind, destination}}, data,
                     name = "fill") {
  // PQC Wallet may have waited for the user. A document identifier no longer matches after
  // a navigation; where it is missing, fill() itself checks the address.
  if (await tabOrigin(tabId) !== origin) {
    throw new WalletError("page_changed");
  }
  const [filled] = await inject({
    target: documentId ? {tabId, documentIds: [documentId]} : {tabId, frameIds: [frameId]},
    args: [name, {origin, kind, destination: destination ?? null, ...data}],
    func: (method, request) => globalThis.pqcWalletPage?.[method](
      {...request, destination: request.destination ?? undefined}),
  });
  if (filled?.result !== "ok" && filled?.result !== "partial") {
    throw new WalletError(filled?.result ?? "page_changed");
  }
  return filled.result;
}

// Fills a new password from PQC Wallet and keeps it, so that it can be saved.
async function generate({tabId, origin, length, symbols, destination}) {
  if (await tabOrigin(tabId) !== origin) {
    throw new WalletError("page_changed");
  }
  const found = await findTarget(tabId, origin, "scanNew");
  const {destination: actual, maxLength, username} = found.result;
  if (actual && actual !== destination) {
    return {destination: actual};
  }
  const allowed = Math.min(length, maxLength ?? length);
  if (allowed < 8) {
    throw new WalletError("password_length");
  }
  const {password} = await authorized("generate-password", {length: allowed, symbols});
  // Kept first: a password that only the page knows could be lost.
  await typed.keep(tabId, {origin, username, password, ready: true, generated: true});
  await write(tabId, origin, found, {password});
  return {filled: "new"};
}

async function save(message) {
  await typed.save(message.tabId, message);
  return {};
}

// The login that the user typed in the page and asked to save.
async function readTyped({tabId, origin}) {
  if (await tabOrigin(tabId) !== origin) {
    throw new WalletError("page_changed");
  }
  const frames = await askFrames(tabId, origin, "readTyped");
  const login = frames.map(({result}) => result).find((result) => result?.password);
  const kept = login && await typed.keep(tabId, {origin, ...login, ready: true, offered: true});
  if (!kept && !await typed.recall(tabId, origin)) {
    throw new WalletError("nothing_typed");
  }
  return {};
}

// A login was sent and the page no longer asks for it.
async function offer(tab) {
  let state;
  try {
    state = (await typed.describe(tab.id))?.state;
  } catch (error) {
    state = error.code;
  }
  if (!state || state === "saved" || state === "not_associated") {
    await typed.forget(tab.id);
    return;
  }
  await mark(tab.id, "+");
  if (tab.active) {
    // Firefox may allow this only after a click; the mark on the button stays.
    await chrome.action.openPopup({windowId: tab.windowId}).catch(() => {});
  }
}

// Messages of capture.js and icon.js. The address is the one that the browser reports.
async function handlePage(message, {tab, frameId, url, origin}) {
  if (!tab || frameId !== 0 || origin === "null") {
    return;
  }
  if (message.type === "open") {
    // An icon in a page can only open the popup, where the user chooses.
    await chrome.action.openPopup({windowId: tab.windowId});
  } else if (message.type === "typed" && !tab.incognito && url.startsWith("https://")) {
    await typed.capture(tab.id, new URL(url).origin, message);
  } else if (message.type === "asks") {
    await typed.fail(tab.id);
  } else if (message.type === "settled" && await typed.settle(tab.id)) {
    await offer(tab);
  }
}

// The popup closes when the user goes to PQC Wallet, so a failure is also shown here.
async function mark(tabId, text) {
  await chrome.action.setBadgeText({tabId, text}).catch(() => {});
}

// Scripts that run in every HTTPS page. The user grants that access in the options.
const PAGE_SCRIPTS = {icons: ["page.js", "icon.js"], save: ["page.js", "capture.js"]};

async function updateScripts() {
  const allowed = await chrome.permissions.contains({origins: ["https://*/*"]});
  const options = await chrome.storage.local.get(Object.keys(PAGE_SCRIPTS));
  for (const [id, js] of Object.entries(PAGE_SCRIPTS)) {
    const wanted = allowed && options[id] !== false;
    const registered = await chrome.scripting.getRegisteredContentScripts({ids: [id]});
    if (wanted && registered.length === 0) {
      await chrome.scripting.registerContentScripts(
        [{id, matches: ["https://*/*"], js, runAt: "document_idle"}]);
    } else if (!wanted && registered.length > 0) {
      await chrome.scripting.unregisterContentScripts({ids: [id]});
    }
  }
}
let scriptUpdate = Promise.resolve();
const scheduleScripts = () => {
  scriptUpdate = scriptUpdate.then(updateScripts).catch((error) => console.error(error.message));
};
chrome.permissions.onAdded.addListener(scheduleScripts);
chrome.permissions.onRemoved.addListener(scheduleScripts);
chrome.runtime.onInstalled.addListener(scheduleScripts);
chrome.runtime.onStartup.addListener(scheduleScripts);
chrome.storage.local.onChanged.addListener((changes) => {
  if (Object.keys(PAGE_SCRIPTS).some((id) => id in changes)) {
    scheduleScripts();
  }
});
chrome.tabs.onRemoved.addListener((tabId) => typed.forget(tabId));

async function handle(message, sender) {
  if (!sender.url?.startsWith(chrome.runtime.getURL(""))) {
    await handlePage(message, sender);
    return {};
  }
  const {tabId} = message;
  switch (message.type) {
    case "accounts":
      await mark(tabId, "");
      return accounts(message);
    case "cards":
      return cards(message);
    case "login":
      return {login: await typed.describe(tabId)};
    case "read-typed":
      return readTyped(message);
    case "dismiss":
      await typed.dismiss(tabId, message.never);
      return {};
    case "fill":
    case "fill-card":
    case "generate":
    case "save":
      try {
        return await ({fill, "fill-card": fillCard, generate, save}[message.type](message));
      } catch (error) {
        await mark(tabId, "!");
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
