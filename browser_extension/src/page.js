// Runs in the page, isolated from its scripts. Finds login fields and fills them.
// Nothing here runs by itself: the background calls scan() and fill() after the user chose
// an account, and icon.js calls findFields().
//
// The page is not trusted. Form elements expose their fields as properties, so methods of a
// form are never called directly; anything unexpected throws and nothing is filled.

globalThis.pqcWalletPage ??= (() => {
  const TEXT_TYPES = new Set(["text", "email", "tel"]);
  const USERNAME_WORDS = new Set([
    "user", "username", "userid", "login", "loginid", "email", "mail", "identifier", "account",
    "utilizator", "cont"]);
  const OTHER_WORDS = new Set([
    "search", "q", "query", "otp", "code", "captcha", "pin", "token", "coupon", "cod"]);
  const CURRENT_WORDS = new Set(["current", "old", "existing", "actuala", "veche", "curenta"]);
  const NEW_WORDS = new Set([
    "new", "newpassword", "confirm", "confirmation", "confirmpassword", "repeat", "retype",
    "verify", "again", "noua", "confirma", "repeta"]);

  const words = (input) =>
    `${input.getAttribute("name") ?? ""} ${input.id}`
      .replace(/([a-z])([A-Z])/g, "$1 $2").toLowerCase().split(/[^a-z]+/);
  const named = (input, set) => words(input).some((word) => set.has(word));
  const autocomplete = (input, ...values) =>
    (input.getAttribute("autocomplete") ?? "").toLowerCase().split(/\s+/)
      .some((value) => values.includes(value));

  function isVisible(input) {
    if (!input.isConnected || !input.checkVisibility({visibilityProperty: true})) {
      return false;
    }
    const box = input.getBoundingClientRect();
    if (box.width < 20 || box.height < 8) {
      return false;
    }
    let opacity = 1;
    for (let node = input; node; node = node.parentElement ?? node.getRootNode().host) {
      const style = getComputedStyle(node);
      opacity *= Number(style.opacity);
      if (/opacity\(0(\.[01]\d*)?%?\)/.test(style.filter)) {
        return false;
      }
    }
    return opacity > 0.2;
  }

  // Scrolls to the field and checks that it is what the user sees there.
  function isReachable(input) {
    input.scrollIntoView({block: "nearest", inline: "nearest", behavior: "instant"});
    const box = input.getBoundingClientRect();
    const root = input.getRootNode();
    const hits = [0.25, 0.5, 0.75].filter((part) => {
      const hit = root.elementFromPoint(box.left + box.width * part, box.top + box.height / 2);
      return hit && (hit === input || [...input.labels].some((label) => label.contains(hit)));
    });
    return hits.length >= 2;
  }

  function collect(root, deep, inputs = []) {
    for (const element of root.querySelectorAll(deep ? "*" : "input")) {
      if (element instanceof HTMLInputElement) {
        inputs.push(element);
      } else if (element.shadowRoot) {
        collect(element.shadowRoot, deep, inputs);
      }
    }
    return inputs;
  }

  // A form with several password fields usually sets a new one. Only a field that is
  // clearly for the current password is used.
  function choosePassword(passwords) {
    const current = passwords.filter((input) => autocomplete(input, "current-password"));
    if (current.length === 1) {
      return current[0];
    }
    const possible = passwords.filter((input) =>
      !autocomplete(input, "new-password", "one-time-code") && !named(input, NEW_WORDS));
    const old = possible.filter((input) => named(input, CURRENT_WORDS));
    if (old.length === 1) {
      return old[0];
    }
    if (passwords.length === 1 || passwords.length === 3) {
      return possible[0] === passwords[0] ? possible[0] : undefined;
    }
    return possible.length === 1 ? possible[0] : undefined;
  }

  const isUsername = (input) =>
    autocomplete(input, "username", "email") ||
    (named(input, USERNAME_WORDS) && !named(input, OTHER_WORDS));

  function chooseUsername(texts, all, password, onlyPassword) {
    const before = texts.filter((input) => all.indexOf(input) < all.indexOf(password));
    return texts.find((input) => autocomplete(input, "username")) ??
      before.findLast(isUsername) ??
      // A form with one password and an unnamed text field just before it
      (password.form && onlyPassword
        ? before.findLast((input) => !named(input, OTHER_WORDS) &&
                                     !autocomplete(input, "one-time-code"))
        : undefined);
  }

  // Returns {username, password}, {username} on a page that asks only for it, or {reason}.
  function findFields(deep = true) {
    const all = collect(document, deep);
    const usable = all.filter((input) =>
      (input.type === "password" || TEXT_TYPES.has(input.type)) &&
      !input.matches(":disabled") && !input.readOnly && isVisible(input));
    const passwords = usable.filter((input) => input.type === "password");
    const texts = usable.filter((input) => input.type !== "password" &&
                                           input.getAttribute("role") !== "searchbox");
    if (passwords.length === 0) {
      const username = texts.find((input) => autocomplete(input, "username")) ??
                       texts.find(isUsername);
      const hidden = all.some((input) => input.type === "password");
      return username ? {username} : {reason: hidden ? "not_visible" : "no_fields"};
    }

    const scope = (input) => input.form ?? input.getRootNode();
    const logins = [];
    for (const group of new Set(passwords.map(scope))) {
      const own = passwords.filter((input) => scope(input) === group);
      const password = choosePassword(own);
      if (password) {
        const username = chooseUsername(texts.filter((input) => scope(input) === group), all,
                                        password, own.length === 1);
        logins.push({username, password});
      }
    }
    const focused = document.activeElement;
    return logins.find((login) => focused &&
                                  (login.username === focused || login.password === focused)) ??
      logins.find((login) => login.username) ?? logins[0] ?? {reason: "new_password"};
  }

  // Where the form sends the data, if that is not this website. Scripts of the page can
  // still send it anywhere; that cannot be seen from here.
  function destinationOf(input) {
    const form = input.form;
    if (!form) {
      return {};
    }
    const addresses = [Element.prototype.getAttribute.call(form, "action")];
    for (const button of input.getRootNode().querySelectorAll("button, input")) {
      if (button.form === form && button.hasAttribute("formaction")) {
        addresses.push(button.getAttribute("formaction"));
      }
    }
    let destination;
    for (const address of addresses) {
      if (!address?.trim()) {
        continue; // The address of this page
      }
      let url;
      try {
        url = new URL(address, input.baseURI);
      } catch {
        return {insecure: true};
      }
      if (url.protocol === "javascript:") {
        continue;
      }
      if (url.protocol !== "https:") {
        return {insecure: true};
      }
      if (url.origin !== window.origin) {
        destination ??= url.origin;
      }
    }
    return {destination};
  }

  // This document and everything around it must belong to the expected website.
  function isExpected(origin) {
    try {
      for (let view = window; ; view = view.parent) {
        if (view.origin !== origin) {
          return false;
        }
        if (view === view.parent) {
          return true;
        }
      }
    } catch {
      return false; // Inside a frame of another website
    }
  }

  function plan(origin) {
    if (!isExpected(origin)) {
      return {reason: "page_changed"};
    }
    const fields = findFields();
    const main = fields.password ?? fields.username;
    if (!main) {
      return fields;
    }
    if (![fields.username, fields.password].every((input) => !input || isReachable(input))) {
      return {reason: "not_visible"};
    }
    const {destination, insecure} = destinationOf(main);
    return insecure ? {reason: "insecure_form"}
                    : {...fields, destination, kind: fields.password ? "password" : "username"};
  }

  function scan(origin) {
    const {kind, destination, reason} = plan(origin);
    return {kind, destination, reason};
  }

  // Runs without interruption, except for the event handlers of the page. They may change
  // anything, so the field is checked again after each of them.
  function fill({origin, kind, destination, username, password}) {
    const found = plan(origin);
    if (found.kind !== kind || found.destination !== destination) {
      return found.reason ?? "page_changed";
    }
    const write = (input, type, value) => {
      input.focus({preventScroll: true});
      const target = destinationOf(input);
      if ((type === "password") !== (input.type === "password") || input.readOnly ||
          input.matches(":disabled") || !isVisible(input) || !isReachable(input) ||
          target.insecure || target.destination !== destination) {
        return false;
      }
      input.value = value;
      input.dispatchEvent(new InputEvent("input", {bubbles: true, composed: true}));
      input.dispatchEvent(new Event("change", {bubbles: true}));
      return true;
    };
    if (found.username && !write(found.username, "text", username)) {
      return "page_changed";
    }
    if (kind === "password" && !write(found.password, "password", password)) {
      return "page_changed";
    }
    return "ok";
  }

  return {findFields, scan, fill};
})();
undefined;
