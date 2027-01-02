const MESSAGES = {
  not_installed: "The connection to PQC Wallet is not installed. Run browser_bridge/install.sh, " +
    "or connect_browser.cmd on Windows.",
  not_running: "PQC Wallet is not running, or browsers are not allowed in its Settings.",
  locked: "PQC Wallet is locked. Unlock it and try again.",
  not_associated: "This browser is not approved in PQC Wallet.",
  denied: "Denied in PQC Wallet.",
  timeout: "PQC Wallet was not answered in time.",
  rate_limited: "Too many requests, or another question is open in PQC Wallet.",
  connection_lost: "The connection to PQC Wallet was lost.",
  not_found: "This account or card no longer exists.",
  origin_mismatch: "This account belongs to another website.",
  no_password: "PQC Wallet has no readable password for this account.",
  unsupported_page: "Only pages opened over HTTPS can be filled.",
  no_fields: "No login field was found on this page.",
  not_visible: "The field is hidden or covered, so nothing was filled.",
  no_card_fields: "No card field was found. If the shop shows it in a frame of a payment " +
    "processor that is not supported, use Copy Number in PQC Wallet.",
  card_unclear: "This page has several card forms. Keep only one open and try again.",
  card_split: "This form splits or shortens the card number, so nothing was filled.",
  new_password: "This form asks for a new password, so nothing was filled.",
  already_exists: "This account is already saved with another password.",
  no_new_password: "No field for a new password was found on this page.",
  password_length: "This page accepts only short passwords, so none was generated.",
  nothing_typed: "No typed password was found on this page.",
  login_expired: "This login was not saved in time. Type it again.",
  insecure_form: "This form does not use HTTPS, so nothing was filled.",
  page_changed: "The page changed in the meantime. Nothing more was filled.",
  page_unavailable: "This page cannot be filled.",
};

export function describe(code) {
  return MESSAGES[code] ?? "PQC Wallet could not complete the request.";
}
