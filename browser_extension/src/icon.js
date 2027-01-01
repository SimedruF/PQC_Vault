// Shows an icon in the login fields of a page. A click only opens the popup of the
// extension: a page that hides or moves the icon cannot obtain a login with it.

(() => {
  const host = document.createElement("div");
  host.style.cssText = "all: initial; position: fixed; inset: 0; pointer-events: none; " +
                       "z-index: 2147483647;";
  const layer = host.attachShadow({mode: "closed"});
  const SIZE = 18;

  function createIcon() {
    const button = document.createElement("button");
    button.type = "button";
    button.title = "PQC Wallet";
    button.tabIndex = -1;
    button.style.cssText = `position: fixed; width: ${SIZE}px; height: ${SIZE}px; padding: 3px; ` +
      "box-sizing: border-box; border: 0; border-radius: 4px; background: #0fa594; " +
      "cursor: pointer; pointer-events: auto;";
    const image = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    image.setAttribute("viewBox", "0 0 12 12");
    image.style.cssText = "display: block; width: 100%; height: 100%;";
    const lock = document.createElementNS("http://www.w3.org/2000/svg", "path");
    lock.setAttribute("d", "M3.5 5.5V4a2.5 2.5 0 0 1 5 0v1.5M2.5 5.5h7v5h-7z");
    lock.setAttribute("fill", "none");
    lock.setAttribute("stroke", "#fff");
    lock.setAttribute("stroke-width", "1.4");
    image.append(lock);
    button.append(image);
    // Keep the focus, so that the form being used is the one that is filled.
    button.addEventListener("mousedown", (event) => event.preventDefault());
    button.addEventListener("click", (event) => {
      if (event.isTrusted) {
        chrome.runtime.sendMessage({type: "open"}).catch(() => {});
      }
    });
    return button;
  }

  let fields = [];
  function place() {
    while (layer.children.length < fields.length) {
      layer.append(createIcon());
    }
    [...layer.children].forEach((button, index) => {
      const box = fields[index]?.isConnected && fields[index].getBoundingClientRect();
      button.hidden = !box || box.width < 60;
      button.style.display = button.hidden ? "none" : "block";
      if (!button.hidden) {
        // Leave room for the control that shows the password.
        const inset = fields[index].type === "password" ? 34 : 8;
        button.style.left = `${box.right - SIZE - inset}px`;
        button.style.top = `${box.top + (box.height - SIZE) / 2}px`;
      }
    });
  }

  let timer;
  function update() {
    timer = undefined;
    const {username, password} = globalThis.pqcWalletPage.findFields(false);
    fields = [username, password].filter(Boolean);
    if (fields.length > 0 && !host.isConnected) {
      document.documentElement.append(host);
    }
    place();
  }
  const schedule = () => {
    timer ??= setTimeout(update, 300);
  };
  new MutationObserver(schedule).observe(document.documentElement, {
    childList: true, subtree: true, attributes: true,
    attributeFilter: ["class", "style", "type", "hidden", "disabled", "readonly"]});
  addEventListener("scroll", place, {capture: true, passive: true});
  addEventListener("resize", schedule, {passive: true});
  schedule();
})();
