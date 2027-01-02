// Requests to PQC Wallet through pqcwallet-bridge. See documentation/BROWSER_PROTOCOL.md.

const HOST = "ro.pqcwallet.bridge";
// The browser ignores a message that it cannot read, so a broken bridge could stay silent.
// Longer than the limits of PQC Wallet and of the bridge, which normally answer first.
const REPLY_TIMEOUT = 20000;
const QUESTION_TIMEOUT = 100000;
const QUESTIONS = ["associate", "get-password", "get-card", "update-login"]; // The user may be asked

export class WalletError extends Error {
  constructor(code) {
    super(code);
    this.code = code;
  }
}

function randomHex(bytes) {
  return Array.from(crypto.getRandomValues(new Uint8Array(bytes)),
                    (byte) => byte.toString(16).padStart(2, "0")).join("");
}

// Every request has its own connection. Closing it, also because this page was closed,
// withdraws a question that PQC Wallet is still showing.
export function request(type, fields = {}) {
  return new Promise((resolve, reject) => {
    const id = randomHex(16);
    const port = chrome.runtime.connectNative(HOST);
    const timer = setTimeout(() => {
      port.disconnect();
      reject(new WalletError("connection_lost"));
    }, QUESTIONS.includes(type) ? QUESTION_TIMEOUT : REPLY_TIMEOUT);
    port.onMessage.addListener((reply) => {
      clearTimeout(timer);
      port.disconnect();
      if (reply?.ok === true && reply.id === id) {
        resolve(reply);
      } else {
        // Errors of the bridge itself have no id.
        const code = reply?.ok === false && (reply.id ?? id) === id ? reply.error : undefined;
        reject(new WalletError(typeof code === "string" ? code : "internal"));
      }
    });
    port.onDisconnect.addListener(() => {
      clearTimeout(timer);
      const reason = chrome.runtime.lastError?.message ?? port.error?.message ?? "";
      const missing = /not found|no such|forbidden/i.test(reason);
      reject(new WalletError(missing ? "not_installed" : "connection_lost"));
    });
    port.postMessage({v: 1, id, type, ...fields});
  });
}

// The token stays in the browser profile, where content scripts cannot read it.
export async function savedToken() {
  return (await chrome.storage.local.get("token")).token;
}

export async function authorized(type, fields) {
  const token = await savedToken();
  if (!token) {
    throw new WalletError("not_associated");
  }
  return request(type, {token, ...fields});
}
