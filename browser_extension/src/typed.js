// Logins typed in a page that may be saved. They wait in the memory of the browser, one for
// each tab, and are never written to the disk or sent back to a page.

import {WalletError, authorized} from "./native.js";

const MINUTE = 60 * 1000;
const keyOf = (tabId) => `login:${tabId}`;
const bytes = (text) => new TextEncoder().encode(text).length;
const isLine = (text, limit) =>
  typeof text === "string" && text !== "" && bytes(text) <= limit && !/[\0-\x1f\x7f]/.test(text);

async function find(tabId) {
  const key = keyOf(tabId);
  const login = (await chrome.storage.session.get(key))[key];
  if (login && Date.now() - login.time > (login.generated ? 60 : 10) * MINUTE) {
    await forget(tabId);
    return undefined;
  }
  return login;
}

export async function forget(tabId) {
  await chrome.storage.session.remove(keyOf(tabId));
}

const store = (tabId, login) => chrome.storage.session.set({[keyOf(tabId)]: login});

// ready: the popup shows the question. offered: it was already opened for it.
// Returns false if there is nothing that could be saved.
export async function keep(tabId, {origin, username, password, ready, generated, offered}) {
  const login = {
    origin, time: Date.now(), ready: Boolean(ready), generated: Boolean(generated),
    offered: Boolean(offered),
    username: isLine(username, 1024) ? username : undefined,
    password: isLine(password, 4096) ? password : undefined,
  };
  if (!login.username && !login.password) {
    return false;
  }
  await store(tabId, login);
  return true;
}

// Called when a form is sent, also for the first step with only the username.
export async function capture(tabId, origin, {username, password}) {
  const {never = []} = await chrome.storage.local.get("never");
  if (never.includes(origin)) {
    return;
  }
  const found = await find(tabId);
  const earlier = found?.origin === origin ? found : undefined;
  if (!password && earlier?.ready) {
    return; // Another form of the page; the question still waits for an answer
  }
  const same = earlier && (!earlier.password || earlier.password === password) ? earlier : {};
  await keep(tabId, {origin, username: username || same.username, password, ready: same.ready,
                     generated: same.generated});
}

// The page no longer asks for a login. True if this just happened after one was sent.
export async function settle(tabId) {
  const login = await find(tabId);
  if (!login?.password || login.offered || login.failed ||
      (!login.generated && Date.now() - login.time > MINUTE)) {
    return false;
  }
  await store(tabId, {...login, ready: true, offered: true});
  return true;
}

// The next page asks again, so the password was probably wrong. It is offered only if the
// user asks for it.
export async function fail(tabId) {
  const login = await find(tabId);
  if (login?.password && !login.ready) {
    await store(tabId, {...login, failed: true});
  }
}

// The user asked to save a login that the page already removed from its fields.
export async function recall(tabId, origin) {
  const login = await find(tabId);
  if (login?.origin !== origin || !login.password) {
    return false;
  }
  await store(tabId, {...login, ready: true, offered: true});
  return true;
}

// What the popup shows, without the password. state: new, changed, choose or saved.
export async function describe(tabId) {
  const login = await find(tabId);
  if (!login?.ready || !login.password) {
    return undefined;
  }
  const {origin, username, password, generated} = login;
  if (!username) {
    // Pages that change a password often do not show the account.
    const {logins} = await authorized("find-logins", {origin});
    return {origin, generated, state: logins.length > 0 ? "choose" : "new", logins};
  }
  const {state, entry} = await authorized("check-login", {origin, username, password});
  return {origin, username, generated, state, entry};
}

// With an entry, replaces its password, which PQC Wallet asks the user to approve.
export async function save(tabId, {username, entry}) {
  const login = await find(tabId);
  if (!login?.password) {
    throw new WalletError("login_expired");
  }
  const {origin, password} = login;
  if (!entry) {
    await store(tabId, {...login, username}); // If it already exists, it can be updated
  }
  await (entry ? authorized("update-login", {origin, entry, password})
               : authorized("save-login", {origin, username, password, title: ""}));
  await forget(tabId);
}

export async function dismiss(tabId, never) {
  const login = await find(tabId);
  await forget(tabId);
  if (never && login) {
    const {never: sites = []} = await chrome.storage.local.get("never");
    await chrome.storage.local.set({never: [...new Set([...sites, login.origin])].sort()});
  }
}
