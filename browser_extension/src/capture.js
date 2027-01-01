// Notices that a login was sent, so that the extension can offer to save it. Only reports
// what the user typed in this page; the question is shown by the extension, not here.

(() => {
  const page = globalThis.pqcWalletPage;
  const send = (message) => chrome.runtime.sendMessage(message).catch(() => {});

  // A page that checks the login without loading another one removes the form.
  let watch;
  function settle() {
    clearInterval(watch);
    let left = 30;
    watch = setInterval(() => {
      const asks = page.asksLogin();
      if (!asks) {
        send({type: "settled"});
      }
      if (!asks || --left === 0) {
        clearInterval(watch);
      }
    }, 500);
  }

  function capture(near) {
    const {username, password} = page.readLogin(near);
    if (username || password) {
      send({type: "typed", username, password});
    }
    if (password) {
      settle();
    }
  }

  const BUTTONS = "button, input[type=submit], input[type=button], input[type=image], [role=button]";
  addEventListener("submit", (event) => {
    // Also sent when a script of the page submits, so the user must have just done something.
    if (event.isTrusted && navigator.userActivation.isActive) {
      capture(event.composedPath()[0]);
    }
  }, true);
  addEventListener("click", (event) => {
    const button = event.isTrusted && event.composedPath().find(
      (node) => node instanceof Element && node.matches(BUTTONS));
    if (button) {
      capture(button.form ?? undefined);
    }
  }, true);
  addEventListener("keydown", (event) => {
    const [field] = event.composedPath();
    if (event.isTrusted && event.key === "Enter" && field instanceof HTMLInputElement) {
      capture(field);
    }
  }, true);
  // Remembers password fields that the page later shows as text.
  addEventListener("focusin", (event) => {
    const [field] = event.composedPath();
    if (field instanceof HTMLInputElement) {
      page.isPassword(field);
    }
  }, true);

  // After a login, the next page. Give it time to show its own form, if the login failed.
  setTimeout(() => {
    send({type: page.asksLogin() ? "asks" : "settled"});
  }, 700);
})();
