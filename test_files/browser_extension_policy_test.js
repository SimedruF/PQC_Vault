// Rules for the source of the extension: few permissions, no remote code, no HTML built
// from text. Needs only Node.js.

const crypto = require("crypto");
const fs = require("fs");
const path = require("path");

const ROOT = path.join(__dirname, "../browser_extension");
let failures = 0;
function check(condition, name, detail) {
  console.log(`${condition ? "[PASS]" : "[FAIL]"} ${name}` +
              (condition || detail === undefined ? "" : `: ${JSON.stringify(detail)}`));
  failures += condition ? 0 : 1;
}
const equal = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const read = (file) => fs.readFileSync(path.join(ROOT, file), "utf8");
const [chromium, firefox] = ["chromium", "firefox"].map(
  (name) => JSON.parse(read(`manifests/${name}.json`)));

for (const [name, manifest] of Object.entries({chromium, firefox})) {
  check(manifest.manifest_version === 3 &&
        equal(manifest.permissions, ["activeTab", "nativeMessaging", "scripting", "storage"]) &&
        equal(manifest.optional_host_permissions, ["https://*/*"]),
        `${name}: only the documented permissions`);
  // Each of these would open the extension to pages or to other extensions.
  const open = ["host_permissions", "content_scripts", "web_accessible_resources",
                "externally_connectable", "update_url", "optional_permissions", "sandbox"]
    .filter((key) => key in manifest);
  check(open.length === 0, `${name}: nothing is open to pages by default`, open);
  check(equal(manifest.content_security_policy, {extension_pages:
    "default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self'; " +
    "form-action 'none'; frame-ancestors 'none'"}), `${name}: strict content policy`);
}
const common = ({key, minimum_chrome_version, background, browser_specific_settings, ...rest}) =>
  rest;
check(equal(common(chromium), common(firefox)), "both manifests agree on everything else");

// The browser starts the bridge only for these identifiers. That of Chromium is made from
// the key: the first 32 hexadecimal digits of its SHA-256, written with the letters a to p.
const chromiumId = crypto.createHash("sha256").update(Buffer.from(chromium.key, "base64"))
  .digest("hex").slice(0, 32).replace(/./g, (digit) => "abcdefghijklmnop"[parseInt(digit, 16)]);
const firefoxId = firefox.browser_specific_settings.gecko.id;
const installer = read("../browser_bridge/install.sh");
check(installer.includes(`"${chromiumId}"`) && installer.includes(`"${firefoxId}"`),
      "the installer for Linux allows only this extension");
const host = (name) => JSON.parse(read(`../browser_bridge/windows/${name}.json`));
const common_host = {name: "ro.pqcwallet.bridge", description: "PQC Wallet bridge",
                     path: "pqcwallet-bridge.exe", type: "stdio"};
check(equal(host("chromium"),
            {...common_host, allowed_origins: [`chrome-extension://${chromiumId}/`]}) &&
      equal(host("firefox"), {...common_host, allowed_extensions: [firefoxId]}),
      "the files for Windows allow only this extension");

const files = fs.readdirSync(path.join(ROOT, "src"));
check(files.every((file) => /\.(js|html|css)$/.test(file)), "only source files", files);
const FORBIDDEN = {
  "HTML or code built from text":
    /\b(innerHTML|outerHTML|insertAdjacentHTML|document\.write|eval|importScripts)\b|new Function/,
  "network access": /\b(fetch|XMLHttpRequest|WebSocket|EventSource|sendBeacon)\b/,
  "a remote address": /\b(src|href|from|import|url)\b\s*[=(]?\s*["'(]*\s*(https?:)?\/\//,
  "a message to the console with data": /console\.(log|info|warn|debug)/,
  "messages from other programs": /onMessageExternal|onConnectExternal/,
  "an inline script or handler": /<script(?![^>]*\bsrc=)|\son[a-z]+=["']/,
};
for (const [name, pattern] of Object.entries(FORBIDDEN)) {
  const found = files.filter((file) => pattern.test(read(`src/${file}`)));
  check(found.length === 0, `no file contains ${name}`, found);
}
// Scripts that run in pages must not use what only the extension may read.
const inPages = ["page.js", "icon.js", "capture.js"];
check(inPages.every((file) => !/storage|connectNative|import /.test(read(`src/${file}`))),
      "scripts in pages do not touch the storage or PQC Wallet");

console.log(failures === 0 ? "All extension policy tests passed" : `${failures} tests FAILED`);
process.exit(failures === 0 ? 0 : 1);
