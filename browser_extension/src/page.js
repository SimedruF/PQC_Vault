// Runs in the page, isolated from its scripts. Finds login and card fields and fills them.
// Nothing here runs by itself: the background calls it after the user chose something in the
// popup; icon.js and capture.js only if the user gave access to every page.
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

  // What a payment form asks for, from its hints reduced to letters and digits.
  const CARD_ROLES = [
    ["number", /(card|cc)(num|no$|nr$)|^pan$|num[ae]r(ul)?(de|pe)?(card|cc)/],
    ["expiry", /mm(yy|aa)(yy|aa)?$|exp(iry|iration|ires|ira|irare|irarii)?(date|data)?$|valid(thru|until|to)/],
    ["month", /^mm$|(exp|valid|card|cc)[a-z]*(month|mm)$|luna(expir|$)/],
    ["year", /^(yy|aa)(yy|aa)?$|(exp|valid|card|cc)[a-z]*(year|yr|yy)$|an(ul)?expir|^anul$/],
    ["holder", /cardholder|holdername|(name|nume)[a-z]*card|(card|cc)(name|owner)|titular|detinator/],
  ];
  const CARD_CODE = /cvv|cvc|(^|card|cc)csc|securitycode|cod(ul)?(de)?securitate|cardverification/;
  const OTHER_CARD = /gift|cadou|loyalty|fidel|voucher|coupon|member|library|idcard|healthcard|phonecard/;
  const CARD_HINTS = {"cc-number": "number", "cc-exp": "expiry", "cc-exp-month": "month",
                      "cc-exp-year": "year", "cc-name": "holder", "cc-csc": "code"};
  const compact = (text) =>
    text.normalize("NFD").toLowerCase().replace(/[^a-z0-9]/g, "");

  // number, expiry, month, year, holder, or code for the security code, which is never filled
  function cardRole(input) {
    for (const [hint, role] of Object.entries(CARD_HINTS)) {
      if (autocomplete(input, hint)) {
        return role;
      }
    }
    const hints = [input.getAttribute("name"), input.id, input.getAttribute("aria-label"),
                   ...[...input.labels ?? []].map((label) => label.textContent),
                   input.getAttribute("placeholder")]
      .filter((text) => text && text.length < 100).map(compact);
    if (hints.some((hint) => OTHER_CARD.test(hint))) {
      return undefined;
    }
    if (hints.some((hint) => CARD_CODE.test(hint))) {
      return "code";
    }
    for (const hint of hints) {
      const found = CARD_ROLES.find(([, pattern]) => pattern.test(hint));
      if (found) {
        return found[0];
      }
    }
    return undefined;
  }

  // Payment forms often hide the security code or the card number like a password. Those
  // are not logins: they must never be saved, or receive the password of an account.
  const isSecret = (input) =>
    input.type === "password" && !["code", "number"].includes(cardRole(input));

  // Fields that were once password fields: a page may show the password as plain text.
  const wasPassword = new WeakSet();
  const isPassword = (input) => {
    if (isSecret(input)) {
      wasPassword.add(input);
    }
    return wasPassword.has(input);
  };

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

  function collect(root, deep, inputs = [], lists = false) {
    for (const element of root.querySelectorAll(deep ? "*" : "input")) {
      if (element instanceof HTMLInputElement ||
          (lists && element instanceof HTMLSelectElement)) {
        inputs.push(element);
      } else if (element.shadowRoot) {
        collect(element.shadowRoot, deep, inputs, lists);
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
      (isSecret(input) || TEXT_TYPES.has(input.type)) &&
      !input.matches(":disabled") && !input.readOnly && isVisible(input));
    const passwords = usable.filter(isSecret);
    const texts = usable.filter((input) => input.type !== "password" &&
                                           input.getAttribute("role") !== "searchbox");
    if (passwords.length === 0) {
      const username = texts.find((input) => autocomplete(input, "username")) ??
                       texts.find(isUsername);
      const hidden = all.some(isSecret);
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

  const isUsable = (input) =>
    !input.matches(":disabled") && !input.readOnly && isVisible(input);
  const scopeOf = (input) => input.form ?? input.getRootNode();
  const isCurrent = (input) =>
    autocomplete(input, "current-password") ||
    (named(input, CURRENT_WORDS) && !named(input, NEW_WORDS));

  // Returns {passwords}: where a generated password belongs, with its confirmation.
  function findNewPasswords() {
    const usable = collect(document, true)
      .filter((input) => isSecret(input) && isUsable(input));
    const groups = [...new Set(usable.map(scopeOf))].map((group) => {
      const own = usable.filter((input) => scopeOf(input) === group);
      const fresh = own.filter((input) => !isCurrent(input));
      return own.length === 3 && fresh.length === 3 ? fresh.slice(1) : fresh;
    }).filter((fresh) => fresh.length === 1 || fresh.length === 2);
    const passwords = groups.find((fresh) => fresh.includes(document.activeElement)) ??
      groups.find((fresh) => fresh.some((input) => autocomplete(input, "new-password"))) ??
      groups.find((fresh) => fresh.length === 2) ?? groups[0];
    return passwords ? {passwords} : {reason: "no_new_password"};
  }

  // Returns the fields of a payment form by role, or {reason}. A number alone is not enough:
  // other forms also ask for the number of some card. In a frame of a payment processor every
  // field may be alone.
  const CARD_TYPES = new Set([...TEXT_TYPES, "number", "password", "month", "select-one"]);
  function findCardFields(alone = false) {
    const all = collect(document, true, [], true)
      .filter((input) => CARD_TYPES.has(input.type))
      .map((input) => ({input, role: cardRole(input)})).filter(({role}) => role);
    const usable = all.filter(({input}) => isUsable(input));
    const forms = [...new Set(usable.map(({input}) => scopeOf(input)))].map((scope) => {
      const fields = {};
      for (const {input, role} of usable) {
        if (scopeOf(input) === scope) {
          fields[role] ??= input;
        }
      }
      return fields;
    }).filter(({number, expiry, month, code}) =>
      alone || (number && (expiry || month || code || autocomplete(number, "cc-number"))));
    return forms.find((fields) => Object.values(fields).includes(document.activeElement)) ??
      forms[0] ??
      {reason: usable.some(({role}) => role === "code" || role === "expiry") &&
               all.some(({role}) => role === "number") ? "not_visible" : "no_card_fields"};
  }

  // What the user typed, near this element or in the first form with a password. Of several
  // passwords, the new one; nothing if that is not clear.
  function readLogin(near) {
    const all = collect(document, true);
    const passwords = all.filter((input) => isPassword(input) && input.value && isVisible(input));
    const scope = near instanceof HTMLFormElement ? near : near && scopeOf(near);
    const own = passwords.filter((input) => scopeOf(input) === (scope ?? scopeOf(passwords[0])));
    const group = own.length > 0 ? scopeOf(own[0]) : scope;
    const texts = all.filter((input) => input.value && !isPassword(input) &&
                                        scopeOf(input) === (group ?? document));
    const visible = texts.filter((input) => TEXT_TYPES.has(input.type) && isVisible(input));
    const username = (own.length > 0 ? chooseUsername(visible, all, own[0], own.length === 1)
                                     : visible.find(isUsername)) ??
      // The second step of a login often keeps the username in a hidden field.
      (own.length > 0 ? texts.find((input) => autocomplete(input, "username") ||
        (isUsername(input) && (input.type === "hidden" || TEXT_TYPES.has(input.type))))
                      : undefined);
    let password;
    const fresh = own.filter((input) => !isCurrent(input));
    if (own.length === 1) {
      [password] = own;
    } else if (fresh.length === 1 ||
               (fresh.length > 1 && fresh.at(-1).value === fresh.at(-2).value)) {
      password = fresh.at(-1);
    }
    return {username: username?.value, password: password?.value};
  }

  // True while the page still asks for a login.
  function asksLogin() {
    return collect(document, true).some((input) =>
      (isPassword(input) || autocomplete(input, "username")) && isUsable(input));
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

  // True in a frame of this address that is placed directly in the page, not in another frame.
  const isFrameOf = (processor) =>
    window.origin === processor && window !== window.top && window.parent === window.top;

  // The addresses of the visible frames of this page, as the page declares them. They only
  // tell which access is worth asking for.
  function frameAddresses(root = document, found = new Set()) {
    for (const element of root.querySelectorAll("*")) {
      if (element instanceof HTMLIFrameElement) {
        if (URL.canParse(element.src) && isVisible(element)) {
          found.add(new URL(element.src).origin);
        }
      } else if (element.shadowRoot) {
        frameAddresses(element.shadowRoot, found);
      }
    }
    return [...found];
  }

  function plan(origin, find = findFields) {
    if (!isExpected(origin)) {
      return {reason: "page_changed"};
    }
    const fields = find();
    const main = fields.passwords?.[0] ?? fields.password ?? fields.username;
    if (!main) {
      return fields;
    }
    if (![fields.username, fields.password, ...fields.passwords ?? []].every(
      (input) => !input || isReachable(input))) {
      return {reason: "not_visible"};
    }
    const {destination, insecure} = destinationOf(main);
    return insecure ? {reason: "insecure_form"}
                    : {...fields, destination, kind: fields.passwords ? "new"
                                                   : fields.password ? "password" : "username"};
  }

  // Like plan(), for a payment form. A field that the user cannot see is left out.
  // With a processor, this is its frame, which may have only some of the fields.
  function planCard(origin, processor) {
    if (processor ? !isFrameOf(processor) : !isExpected(origin)) {
      return {reason: "page_changed"};
    }
    const {reason, code, ...fields} = findCardFields(Boolean(processor));
    if (reason) {
      return {reason};
    }
    const main = fields.number ?? Object.values(fields)[0];
    if (!main) {
      return {kind: "card", code, fields: {}}; // Only the security code
    }
    if (!isReachable(main)) {
      return {reason: "not_visible"};
    }
    const limit = fields.number?.maxLength ?? -1;
    if (limit >= 0 && limit < 12) {
      return {reason: "card_split"};
    }
    const visible = Object.entries(fields).filter(([, input]) => isReachable(input));
    const {destination, insecure} = destinationOf(main);
    return insecure ? {reason: "insecure_form"}
                    : {kind: "card", destination, code, fields: Object.fromEntries(visible)};
  }

  // Only tells whether the page asks for a card; does not scroll it.
  function hasCard(origin) {
    const {number, reason} = isExpected(origin) ? findCardFields() : {reason: "page_changed"};
    return number ? {kind: "card"} : {reason};
  }

  // For a page whose card fields are in frames: the page tells which frames it has, and each
  // frame tells its address and what it asks for. The background decides which one is trusted.
  function hasCardFrame(origin) {
    if (window === window.top) {
      return isExpected(origin) ? {frames: frameAddresses()} : {};
    }
    const {number} = isFrameOf(window.origin) ? findCardFields(true) : {};
    return number ? {address: window.origin, roles: ["number"]} : {};
  }

  function scanCardFrame(origin) {
    if (window === window.top) {
      return hasCardFrame(origin);
    }
    const {kind, destination, fields, reason} = planCard(origin, window.origin);
    return kind ? {address: window.origin, kind, destination, roles: Object.keys(fields)}
                : {address: window.origin, reason};
  }

  function scanCard(origin) {
    const {kind, destination, reason} = planCard(origin);
    return {kind, destination, reason};
  }

  function scan(origin) {
    const {kind, destination, reason} = plan(origin);
    return {kind, destination, reason};
  }

  function scanNew(origin) {
    const {kind, destination, reason, passwords = []} = plan(origin, findNewPasswords);
    const limits = passwords.map((input) => input.maxLength).filter((limit) => limit >= 0);
    return {kind, destination, reason, maxLength: limits.length ? Math.min(...limits) : null,
            username: kind && readLogin(passwords[0]).username};
  }

  const announce = (input) => {
    input.dispatchEvent(new InputEvent("input", {bubbles: true, composed: true}));
    input.dispatchEvent(new Event("change", {bubbles: true}));
  };

  // The option for a month or a year, whatever values the page uses for them.
  function findOption(list, role, {month, year}) {
    const options = [...list.options];
    const wanted = role === "month" ? [Number(month)] : [Number(year), Number(year) % 100];
    const starts = (text) => /^\d+/.test(text.trim()) && wanted.includes(parseInt(text, 10));
    const named = options.find((option) => starts(option.text));
    if (named || role !== "month") {
      return named ?? options.find((option) => starts(option.value));
    }
    // Names of months, maybe after a title such as "Month"
    return options.length === 12 || options.length === 13
      ? options.at(Number(month) - 13) : undefined;
  }

  // The text that a field expects, or undefined if that is not clear.
  function cardText(input, role, card) {
    const {month, year} = card;
    const limit = input.maxLength;
    const hint = compact(input.getAttribute("placeholder") ?? "");
    const short = year?.slice(2);
    if (input.type === "month") {
      return role === "expiry" ? `${year}-${month}` : undefined;
    }
    let text = {number: card.number, holder: card.holder, month}[role];
    if (role === "year") {
      text = limit === 2 || /^(yy|aa)$/.test(hint) ? short : year;
    } else if (role === "expiry") {
      text = limit === 4 ? month + short
        : /(yyyy|aaaa)$/.test(hint) ? `${month}/${year}` : `${month}/${short}`;
    }
    return limit >= 0 && text.length > limit ? undefined : text;
  }

  // What each field needs. A frame receives only the data of its own fields.
  const CARD_DATA = {number: ["number"], expiry: ["month", "year"], month: ["month"],
                     year: ["year"], holder: ["holder"]};

  // Returns "ok", "partial" if the user has to complete the rest, or a reason. As for a
  // login, everything is checked again after each event of the page.
  function fillCard({origin, processor, destination, card}) {
    const found = planCard(origin, processor);
    if (found.kind !== "card" || found.destination !== destination) {
      return found.reason ?? "page_changed";
    }
    if (card.number && !found.fields.number) {
      return "page_changed";
    }
    if (card.number && cardText(found.fields.number, "number", card) === undefined) {
      return "card_split";
    }
    let complete = true;
    let filled = false;
    for (const [role, needed] of Object.entries(CARD_DATA)) {
      const input = found.fields[role];
      if (!input || !needed.every((name) => card[name])) {
        continue;
      }
      const isList = input instanceof HTMLSelectElement;
      const value = isList ? findOption(input, role, card) : cardText(input, role, card);
      if (value === undefined) {
        complete = false;
        continue;
      }
      input.focus({preventScroll: true});
      const target = destinationOf(input);
      if (!isUsable(input) || !isReachable(input) || cardRole(input) !== role ||
          target.insecure || target.destination !== destination) {
        return "page_changed";
      }
      if (isList) {
        value.selected = true;
      } else {
        input.value = value;
      }
      announce(input);
      filled = true;
    }
    if (!filled && complete) {
      return "page_changed"; // The fields found before are gone
    }
    if (found.code?.isConnected) {
      found.code.focus({preventScroll: true}); // The user types it
    }
    return complete ? "ok" : "partial";
  }

  // Runs without interruption, except for the event handlers of the page. They may change
  // anything, so the field is checked again after each of them.
  function fill({origin, kind, destination, username, password}) {
    const found = plan(origin, kind === "new" ? findNewPasswords : findFields);
    if (found.kind !== kind || found.destination !== destination) {
      return found.reason ?? "page_changed";
    }
    const write = (input, type, value) => {
      input.focus({preventScroll: true});
      const target = destinationOf(input);
      if ((type === "password") !== isSecret(input) || input.readOnly ||
          input.matches(":disabled") || !isVisible(input) || !isReachable(input) ||
          target.insecure || target.destination !== destination) {
        return false;
      }
      input.value = value;
      announce(input);
      return true;
    };
    if (found.username && !write(found.username, "text", username)) {
      return "page_changed";
    }
    const passwords = kind === "new" ? found.passwords : kind === "password" ? [found.password]
                                                                             : [];
    if (!passwords.every((input) => write(input, "password", password))) {
      return "page_changed";
    }
    return "ok";
  }

  const readTyped = (origin) =>
    isExpected(origin) ? readLogin(document.activeElement?.form ?? undefined) : {};

  return {findFields, scan, scanNew, hasCard, scanCard, hasCardFrame,
          scanCardFrame, fill, fillCard, readLogin, readTyped, asksLogin, isPassword};
})();
undefined;
