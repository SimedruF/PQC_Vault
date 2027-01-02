// Payment processors whose card fields are in frames of their own website, inside the page of
// a shop. Only these frames can receive a card, and never a password.
//
// An address is added only from the documentation of the processor and after a test there.
// Stripe: docs.stripe.com/security/guide, frame-src, checked on 2 January 2027.
// PayU: secure.payu.ro/docs/secure-fields and developers.payu.com/europe/docs/checkout/secure-form,
// with the addresses that their scripts use for the frames, checked on 2 January 2027.

const PROCESSORS = [
  {name: "Stripe", access: "https://*.js.stripe.com/*",
   origin: /^https:\/\/([a-z0-9-]+\.)?js\.stripe\.com$/},
  {name: "PayU Romania", access: "https://secure.payu.ro/*", origin: /^https:\/\/secure\.payu\.ro$/},
  {name: "PayU Europe", access: "https://secure.payu.com/*", origin: /^https:\/\/secure\.payu\.com$/},
];

export const findProcessor = (address) =>
  PROCESSORS.find(({origin}) => typeof address === "string" && origin.test(address));

// The processors whose frames the user opened to the extension
export async function allowedProcessors() {
  const allowed = await Promise.all(PROCESSORS.map(
    ({access}) => chrome.permissions.contains({origins: [access]})));
  return PROCESSORS.filter((processor, index) => allowed[index]);
}
