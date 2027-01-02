// What a browser may and may not obtain: message parsing, approval, exact websites,
// limits, locking and the log. Only synthetic data is used.

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "AtomicFile.h"
#include "BrowserLog.h"
#include "BrowserProtocol.h"
#include "BrowserService.h"
#include "EncryptedDatabase.h"
#include "PasswordGenerator.h"

using BrowserProtocol::Command;
using BrowserProtocol::Error;
using BrowserProtocol::Request;

namespace {

int failures = 0;

void Check(bool condition, const std::string& name) {
    std::cout << (condition ? "[PASS] " : "[FAIL] ") << name << std::endl;
    failures += condition ? 0 : 1;
}

const std::string ID = "0123456789abcdef0123456789abcdef";
const std::string ORIGIN = "https://login.example.com";
const std::string WRONG_TOKEN(64, 'a');
const std::string ZERO_BYTE = "\\u0000";

std::string Message(const std::string& type, const std::string& fields = "") {
    return R"({"v":1,"id":")" + ID + R"(","type":")" + type + "\"" +
           (fields.empty() ? "" : "," + fields) + "}";
}

std::string Field(const std::string& name, const std::string& value) {
    return "\"" + name + "\":\"" + value + "\"";
}

Error ParseError(const std::string& text) {
    Request request;
    return BrowserProtocol::Parse(text, request);
}

bool IsError(const std::optional<std::string>& reply, const std::string& error) {
    return reply && reply->find("\"error\":\"" + error + "\"") != std::string::npos &&
           reply->find("\"ok\":false") != std::string::npos;
}

bool IsOk(const std::optional<std::string>& reply) {
    return reply && reply->find("\"ok\":true") != std::string::npos &&
           reply->find("\"id\":\"" + ID + "\"") != std::string::npos;
}

std::string Value(const std::string& reply, const std::string& name) {
    const std::string start = "\"" + name + "\":\"";
    const auto begin = reply.find(start);
    if (begin == std::string::npos) return {};
    const auto from = begin + start.size();
    return reply.substr(from, reply.find('"', from) - from);
}

bool Contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

void TestParser() {
    const std::string token = Field("token", WRONG_TOKEN);
    const std::string origin = Field("origin", ORIGIN);
    const std::string entry = Field("entry", ID);

    const std::vector<std::string> valid = {
        Message("status"),
        Message("associate", Field("browser", "Test") + "," + Field("code", "012345")),
        Message("find-logins", token + "," + origin),
        Message("get-password", token + "," + origin + "," + entry),
        Message("check-login", token + "," + origin + "," + Field("username", "ana") + "," +
                                   Field("password", "p")),
        Message("save-login", token + "," + origin + "," + Field("username", "ana") + "," +
                                  Field("password", "p") + "," + Field("title", "")),
        Message("update-login", token + "," + origin + "," + entry + "," +
                                    Field("password", "p")),
        Message("generate-password", token + R"(,"length":20,"symbols":true)"),
        Message("find-cards", token + "," + origin),
        Message("get-card", token + "," + origin + "," + entry),
        Message("get-card", token + "," + origin + "," + entry + "," +
                                Field("processor", "https://js.stripe.com")),
        Message("lock", token),
    };
    for (const auto& text : valid) {
        Check(ParseError(text) == Error::None, "accepted: " + text.substr(47, 40));
        bool refused = true;
        for (std::size_t size = 0; size < text.size(); ++size) {
            refused = refused && ParseError(text.substr(0, size)) == Error::BadRequest;
        }
        Check(refused, "every truncated form is refused");
    }

    const std::vector<std::pair<std::string, std::string>> invalid = {
        {"empty", ""},
        {"not an object", "[1]"},
        {"text only", "\"status\""},
        {"data after the object", Message("status") + "{}"},
        {"comment", "/* x */" + Message("status")},
        {"unknown command", Message("list-all", token)},
        {"unknown field", Message("status", Field("extra", "x"))},
        {"unknown number", Message("status", "\"extra\":1")},
        {"field of another command", Message("status", token)},
        {"missing field", Message("find-logins", token)},
        {"card without an address", Message("get-card", token + "," + entry)},
        {"list of cards without an address", Message("find-cards", token)},
        {"card with an invalid identifier",
         Message("get-card", token + "," + origin + "," + Field("entry", "card_1"))},
        {"card for an empty processor",
         Message("get-card", token + "," + origin + "," + entry + "," + Field("processor", ""))},
        {"password for a processor",
         Message("get-password", token + "," + origin + "," + entry + "," +
                                     Field("processor", "https://js.stripe.com"))},
        {"duplicate field", Message("find-logins", token + "," + origin + "," + origin)},
        {"duplicate with another type", Message("lock", token + ",\"token\":1")},
        {"duplicate type", Message("status", Field("type", "lock"))},
        {"nested object", Message("status", "\"x\":{}")},
        {"array", Message("find-logins", token + ",\"origin\":[\"" + ORIGIN + "\"]")},
        {"null", Message("find-logins", token + ",\"origin\":null")},
        {"wrong type", Message("find-logins", token + ",\"origin\":5")},
        {"short token", Message("lock", Field("token", "abcd"))},
        {"upper case token", Message("lock", Field("token", std::string(64, 'A')))},
        {"code with letters", Message("associate", Field("browser", "T") + "," +
                                                       Field("code", "12a456"))},
        {"browser name with a line break",
         Message("associate", Field("browser", "a\\nb") + "," + Field("code", "123456"))},
        {"long browser name", Message("associate", Field("browser", std::string(65, 'b')) +
                                                       "," + Field("code", "123456"))},
        {"password with a zero byte",
         Message("save-login", token + "," + origin + "," + Field("username", "a") + "," +
                                   Field("password", ZERO_BYTE) + "," + Field("title", ""))},
        {"empty username",
         Message("save-login", token + "," + origin + "," + Field("username", "") + "," +
                                   Field("password", "p") + "," + Field("title", ""))},
        {"long password",
         Message("update-login", token + "," + origin + "," + entry + "," +
                                     Field("password", std::string(4097, 'p')))},
        {"long address", Message("find-logins", token + "," +
                                     Field("origin", "https://" + std::string(300, 'a')))},
        {"invalid UTF-8", Message("find-logins", token + "," + Field("origin", "\xff\xfe"))},
        {"lone surrogate", Message("find-logins", token + "," + Field("origin", "\\ud800"))},
        {"short generated password", Message("generate-password",
                                             token + R"(,"length":7,"symbols":true)")},
        {"long generated password", Message("generate-password",
                                            token + R"(,"length":129,"symbols":true)")},
        {"huge length", Message("generate-password",
                                token + R"(,"length":4294967304,"symbols":true)")},
        {"negative length", Message("generate-password",
                                    token + R"(,"length":-20,"symbols":true)")},
        {"fractional version", R"({"v":1.0,"id":")" + ID + R"(","type":"status"})"},
        {"text version", R"({"v":"1","id":")" + ID + R"(","type":"status"})"},
        {"missing id", R"({"v":1,"type":"status"})"},
        {"invalid id", R"({"v":1,"id":"x","type":"status"})"},
        {"too large", Message("status", Field("x", std::string(70000, 'x')))},
        {"deep nesting", std::string(60000, '[')},
    };
    for (const auto& [name, text] : invalid) {
        Check(ParseError(text) == Error::BadRequest, "refused: " + name);
    }
    Check(ParseError(R"({"v":2,"id":")" + ID + R"(","type":"future","x":"y"})") ==
              Error::UnsupportedVersion, "another version is reported as such");

    Request request;
    BrowserProtocol::Parse(Message("unknown"), request);
    Check(request.id == ID, "an error can be matched with its request");
}

void TestReplies() {
    std::vector<BrowserProtocol::Login> logins(60, {ID, "user", "title"});
    std::string reply = BrowserProtocol::LoginsReply(ID, logins, 50);
    std::size_t count = 0;
    for (auto at = reply.find("\"entry\""); at != std::string::npos;
         at = reply.find("\"entry\"", at + 1)) {
        ++count;
    }
    Check(count == 50 && Contains(reply, "\"truncated\":true"), "at most 50 accounts");

    logins.assign(50, {ID, std::string(1024, '\x01'), std::string(1024, '"')});
    reply = BrowserProtocol::LoginsReply(ID, logins, 50);
    Check(reply.size() <= BrowserProtocol::MAX_MESSAGE_BYTES &&
              Contains(reply, "\"truncated\":true") && Contains(reply, ID),
          "a long list stays within the message limit");
    const std::vector<BrowserProtocol::Card> cards(50, {ID, std::string(4000, '"'), "4242", "08/2031"});
    reply = BrowserProtocol::CardsReply(ID, cards);
    Check(reply.size() <= BrowserProtocol::MAX_MESSAGE_BYTES &&
              Contains(reply, "\"truncated\":true"), "a long list of cards stays within the limit");
    Check(Contains(BrowserProtocol::OkReply(ID, {{"password", "\xff"}}), "\"internal\""),
          "text that is not UTF-8 becomes an error");
    Check(Contains(BrowserProtocol::OkReply(ID, {{"password", "a\"\\\n"}}), R"(a\"\\\n)"),
          "special characters are escaped");
}

void TestService(const std::filesystem::path& directory) {
    EncryptedDatabase database((directory / "vault.pqc").string(), "Synthetic-Master");
    EncryptedDatabase::Entry entry;
    entry.title = "Example";
    entry.username = "ana";
    entry.password = "synthetic-password-1";
    entry.notes = "synthetic-note";
    entry.email = "ana@example.com";
    entry.origins = {ORIGIN};
    EncryptedDatabase::Entry other = entry;
    other.username = "other-user";
    other.origins = {"https://other.example.com"};
    EncryptedDatabase::Entry verifierOnly;
    verifierOnly.title = "Old";
    verifierOnly.username = "old-user";
    verifierOnly.encrypted_password = std::string(64, '0');
    verifierOnly.salt = "salt";
    verifierOnly.origins = {"https://old.example.com"};
    Check(database.initialize() && database.addEntry(entry) && database.addEntry(other) &&
              database.addEntry(verifierOnly), "synthetic vault created");
    EncryptedDatabase::Card card;
    card.label = "Personal";
    card.holder = "SYNTHETIC HOLDER";
    card.number = "4242424242424242"; // Published test number
    card.exp_month = "08";
    card.exp_year = "2031";
    card.notes = "synthetic-card-note";
    card.created_at = "100";
    Check(database.addCard(card), "synthetic card saved");

    std::vector<BrowserService::LogRecord> records;
    BrowserService service([&records](const auto& record) { records.push_back(record); });
    double now = 1000.0;
    // Far enough apart to stay clear of every limit, unless a test wants to reach it.
    const auto ask = [&](const std::string& message) {
        now += 61.0;
        return service.Handle(7, message, &database, now);
    };
    const auto askLocked = [&](const std::string& message) {
        now += 61.0;
        return service.Handle(7, message, nullptr, now);
    };
    const std::string associate =
        Message("associate", Field("browser", "Test browser") + "," + Field("code", "123456"));

    // Without approval
    Check(Contains(ask(Message("status")).value(), "\"locked\":false"), "status: unlocked");
    Check(Contains(askLocked(Message("status")).value(), "\"locked\":true"), "status: locked");
    const std::string wrong = Field("token", WRONG_TOKEN);
    const auto commands = [&](const std::string& token) {
        const std::string site = token + "," + Field("origin", ORIGIN);
        return std::vector<std::string>{
            Message("find-logins", site),
            Message("get-password", site + "," + Field("entry", entry.id)),
            Message("check-login", site + "," + Field("username", "ana") + "," +
                                       Field("password", "p")),
            Message("save-login", site + "," + Field("username", "new") + "," +
                                      Field("password", "p") + "," + Field("title", "")),
            Message("update-login", site + "," + Field("entry", entry.id) + "," +
                                        Field("password", "p")),
            Message("generate-password", token + R"(,"length":20,"symbols":true)"),
            Message("find-cards", site),
            Message("get-card", site + "," + Field("entry", card.id)),
            Message("lock", token)};
    };
    for (const auto& command : commands(wrong)) {
        Check(IsError(ask(command), "not_associated"),
              "without approval: " + command.substr(47, 20));
    }
    Check(!service.HasLockRequest() && database.listEntries().size() == 3,
          "an unknown browser changes nothing");

    // Approval
    Check(IsError(askLocked(associate), "locked"), "no approval while locked");
    Check(!ask(associate) && service.PendingApproval()->code == "123456" &&
              service.PendingApproval()->browser == "Test browser",
          "the user is asked, with the code");
    const unsigned firstQuestion = service.PendingApproval()->number;
    Check(IsError(ask(associate), "rate_limited"), "only one question at a time");
    auto decided = service.Decide(false, &database, now - 30.0);
    Check(decided && decided->connection == 7 && IsError(decided->text, "denied") &&
              database.listBrowsers().empty(), "a denied browser gets no token");
    Check(!service.Decide(true, &database, now), "a question is answered once");

    Check(!ask(associate) && service.PendingApproval()->number != firstQuestion,
          "each question is distinct");
    Check(!service.Expire(&database, now + 59.0), "the question stays for a minute");
    decided = service.Decide(true, &database, now + 60.0);
    Check(decided && IsError(decided->text, "timeout") && database.listBrowsers().empty(),
          "a late approval is not accepted");
    ask(associate);
    decided = service.Expire(nullptr, now);
    Check(decided && IsError(decided->text, "locked") && !service.PendingApproval(),
          "locking withdraws the question");
    ask(associate);
    service.CancelPending();
    Check(!service.Decide(true, &database, now), "a closed browser withdraws the question");

    ask(associate);
    AtomicFile::Testing::FailNextWriteBeforeReplace();
    decided = service.Decide(true, &database, now);
    Check(decided && IsError(decided->text, "internal") && database.listBrowsers().empty() &&
              !Contains(decided->text, "token"), "no token if the approval was not saved");
    ask(associate);
    decided = service.Decide(true, &database, now);
    Check(decided && IsOk(decided->text), "an approved browser receives a token");
    const std::string secret = Value(decided->text, "token");
    const std::string token = Field("token", secret);
    const std::string site = token + "," + Field("origin", ORIGIN);
    Check(secret.size() == 64 && secret != WRONG_TOKEN, "the token has 256 bits");
    ask(associate);
    decided = service.Decide(true, &database, now);
    Check(Value(decided->text, "token") != secret && database.listBrowsers().size() == 2,
          "another approval gives another token");

    // Reading
    std::string reply = ask(Message("find-logins", site)).value();
    Check(IsOk(reply) && Contains(reply, entry.id) && Contains(reply, "\"ana\""),
          "accounts of this website are found");
    Check(!Contains(reply, other.id) && !Contains(reply, "other-user"),
          "accounts of other websites are not listed");
    Check(!Contains(reply, "synthetic-password") && !Contains(reply, "synthetic-note") &&
              !Contains(reply, "ana@example.com"), "the list has no password, note or e-mail");
    for (const char* address :
         {"https://example.com", "https://login.example.com.evil.test",
          "https://login.example.com:8443", "https://sub.login.example.com"}) {
        reply = ask(Message("find-logins", token + "," + Field("origin", address))).value();
        Check(IsOk(reply) && Contains(reply, "\"logins\":[]"),
              std::string("no account for ") + address);
    }
    for (const char* address :
         {"http://login.example.com", "login.example.com", "https://login.example.com/",
          "https://LOGIN.example.com", "https://login.example.com/path", "null",
          "https://user@login.example.com"}) {
        Check(IsError(ask(Message("find-logins", token + "," + Field("origin", address))),
                      "bad_request"), std::string("not an exact origin: ") + address);
    }
    reply = ask(Message("get-password", site + "," + Field("entry", entry.id))).value();
    Check(IsOk(reply) && Value(reply, "password") == "synthetic-password-1" &&
              Value(reply, "username") == "ana" && !Contains(reply, "synthetic-note"),
          "the password of the chosen account is returned");
    Check(IsError(ask(Message("get-password", site + "," + Field("entry", other.id))),
                  "origin_mismatch"), "an entry of another website is refused");
    Check(IsError(ask(Message("get-password", site + "," + Field("entry", ID))), "not_found"),
          "an unknown entry is refused");
    Check(IsError(ask(Message("get-password",
                              token + "," + Field("origin", "https://old.example.com") + "," +
                                  Field("entry", verifierOnly.id))), "no_password"),
          "an older entry without a readable password is reported");

    // Comparing a typed login
    const auto compare = [&](const std::string& address, const std::string& user,
                             const std::string& password) {
        return ask(Message("check-login", token + "," + Field("origin", address) + "," +
                                              Field("username", user) + "," +
                                              Field("password", password))).value();
    };
    Check(Value(compare(ORIGIN, "ana", "synthetic-password-1"), "state") == "saved" &&
              Value(compare(ORIGIN, "maria", "synthetic-password-1"), "state") == "new" &&
              Value(compare(ORIGIN, "other-user", "synthetic-password-1"), "state") == "new",
          "a typed login is compared only with this website");
    reply = compare(ORIGIN, "ana", "typed");
    Check(Value(reply, "state") == "changed" && Value(reply, "entry") == entry.id &&
              !Contains(reply, "synthetic-password"), "a different password is reported, not sent");
    Check(Value(compare("https://old.example.com", "old-user", "typed"), "state") == "changed",
          "an older entry can be completed");

    // Writing
    const auto save = [&](const std::string& user, const std::string& title) {
        return Message("save-login", site + "," + Field("username", user) + "," +
                                         Field("password", "synthetic-password-2") + "," +
                                         Field("title", title));
    };
    service.TakeVaultChange();
    Check(IsError(ask(save("ana", "")), "already_exists") && !service.TakeVaultChange(),
          "an existing account is not overwritten");
    reply = ask(save("maria", "")).value();
    EncryptedDatabase::Entry saved;
    Check(IsOk(reply) && database.getEntry(Value(reply, "entry"), saved) &&
              saved.username == "maria" && saved.password == "synthetic-password-2" &&
              saved.title == "login.example.com" && saved.origins.size() == 1 &&
              saved.origins[0] == ORIGIN && service.TakeVaultChange(),
          "a new account is saved for this website only");

    const std::string update = Message("update-login", site + "," + Field("entry", entry.id) +
                                           "," + Field("password", "synthetic-password-3"));
    const auto current = [&] {
        EncryptedDatabase::Entry stored;
        database.getEntry(entry.id, stored);
        return stored;
    };
    Check(!ask(update) && service.PendingApproval()->subject == "ana" &&
              service.PendingApproval()->origin == ORIGIN &&
              current().password == "synthetic-password-1",
          "replacing a password asks the user first");
    decided = service.Decide(false, &database, now);
    Check(IsError(decided->text, "denied") && current().password == "synthetic-password-1",
          "a denied update changes nothing");
    ask(update);
    decided = service.Decide(true, &database, now);
    Check(IsOk(decided->text) && current().password == "synthetic-password-3" &&
              current().notes == "synthetic-note" && service.TakeVaultChange(),
          "an approved update changes only the password");
    Check(IsError(ask(Message("update-login", site + "," + Field("entry", other.id) + "," +
                                  Field("password", "p"))), "origin_mismatch"),
          "an update for another website is refused without a question");
    ask(update);
    EncryptedDatabase::Entry moved = current();
    moved.origins = {"https://moved.example.com"};
    database.updateEntry(moved);
    decided = service.Decide(true, &database, now);
    Check(IsError(decided->text, "origin_mismatch"),
          "the website is checked again at approval");

    // Confirmation of every password
    service.SetConfirmPasswords(true);
    const std::string otherSite = token + "," + Field("origin", "https://other.example.com");
    const std::string confirmed =
        Message("get-password", otherSite + "," + Field("entry", other.id));
    Check(!ask(confirmed) && service.PendingApproval()->command == Command::GetPassword &&
              service.PendingApproval()->subject == "other-user" &&
              service.PendingApproval()->origin == "https://other.example.com" &&
              service.PendingApproval()->browser == "Test browser",
          "a password waits for the user");
    decided = service.Decide(false, &database, now);
    Check(IsError(decided->text, "denied") && !Contains(decided->text, "synthetic-password"),
          "a denied password is not sent");
    ask(confirmed);
    decided = service.Decide(true, &database, now);
    Check(IsOk(decided->text) && Value(decided->text, "password") == "synthetic-password-1",
          "an approved password is sent");
    ask(confirmed);
    decided = service.Expire(&database, now + 60.0);
    Check(IsError(decided->text, "timeout"), "an unanswered password is not sent");
    ask(confirmed);
    EncryptedDatabase::Entry changed = other;
    changed.username = "renamed";
    database.updateEntry(changed);
    decided = service.Decide(true, &database, now);
    Check(IsError(decided->text, "not_found"), "the account is checked again at approval");
    database.updateEntry(other);
    Check(IsError(ask(Message("get-password", site + "," + Field("entry", other.id))),
                  "origin_mismatch") &&
              IsError(ask(Message("get-password",
                                  token + "," + Field("origin", "https://old.example.com") +
                                      "," + Field("entry", verifierOnly.id))), "no_password") &&
              IsOk(ask(Message("find-logins", otherSite))) && !service.PendingApproval(),
          "no question when there is nothing to send");

    // Cards: always approved by the user, whatever the setting for passwords
    service.SetConfirmPasswords(false);
    reply = ask(Message("find-cards", site)).value();
    Check(IsOk(reply) && Contains(reply, card.id) && Value(reply, "label") == "Personal" &&
              Value(reply, "digits") == "4242" && Value(reply, "expires") == "08/2031" &&
              !Contains(reply, "42424") && !Contains(reply, "HOLDER") && !Contains(reply, "note"),
          "the list of cards has only the name, last digits and expiry date");
    const std::string getCard = Message("get-card", site + "," + Field("entry", card.id));
    Check(!ask(getCard) && service.PendingApproval()->command == Command::GetCard &&
              service.PendingApproval()->subject == "Personal, **** 4242" &&
              service.PendingApproval()->origin == ORIGIN &&
              service.PendingApproval()->browser == "Test browser",
          "a card waits for the user, with the address");
    Check(service.PendingApproval()->processor.empty(), "  and without a processor");
    Check(IsError(ask(getCard), "rate_limited"), "one question at a time for cards too");
    decided = service.Decide(false, &database, now - 61.0);
    Check(IsError(decided->text, "denied") && !Contains(decided->text, "4242"),
          "a denied card is not sent");
    ask(getCard);
    decided = service.Decide(true, &database, now);
    Check(IsOk(decided->text) && Value(decided->text, "number") == card.number &&
              Value(decided->text, "holder") == card.holder &&
              Value(decided->text, "month") == "08" && Value(decided->text, "year") == "2031" &&
              !Contains(decided->text, "note"), "an approved card is sent without its notes");
    Check(!ask(Message("get-card", site + "," + Field("entry", card.id) + "," +
                                       Field("processor", "https://js.stripe.com"))) &&
              service.PendingApproval()->origin == ORIGIN &&
              service.PendingApproval()->processor == "https://js.stripe.com",
          "the question about a frame has both addresses");
    decided = service.Decide(true, &database, now);
    Check(IsOk(decided->text) && Value(decided->text, "number") == card.number,
          "  and an approved card is sent");
    for (const auto& address : std::vector<std::string>{
             "http://js.stripe.com", "https://js.stripe.com/", "https://JS.stripe.com", "stripe",
             ORIGIN}) {
        Check(IsError(ask(Message("get-card", site + "," + Field("entry", card.id) + "," +
                                                  Field("processor", address))), "bad_request") &&
                  !service.PendingApproval(), "no question for the processor " + address);
    }
    ask(getCard);
    decided = service.Expire(&database, now + 60.0);
    Check(IsError(decided->text, "timeout"), "an unanswered card is not sent");
    ask(getCard);
    decided = service.Expire(nullptr, now);
    Check(IsError(decided->text, "locked"), "locking withdraws the question about a card");
    ask(getCard);
    EncryptedDatabase::Card replaced = card;
    replaced.number = "5555555555554444";
    database.updateCard(replaced);
    decided = service.Decide(true, &database, now);
    Check(IsError(decided->text, "not_found") && !Contains(decided->text, "5555"),
          "another card than the one shown is not sent");
    database.updateCard(card);
    Check(IsError(ask(Message("get-card", site + "," + Field("entry", entry.id))), "not_found") &&
              IsError(ask(Message("get-password", site + "," + Field("entry", card.id))),
                      "not_found") &&
              IsError(ask(Message("get-card", token + "," +
                                      Field("origin", "http://login.example.com") + "," +
                                      Field("entry", card.id))), "bad_request") &&
              !service.PendingApproval(), "no question for a wrong card or address");
    service.SetConfirmPasswords(true);

    // Revocation
    std::set<std::string> approvedBefore;
    for (const auto& browser : database.listBrowsers()) approvedBefore.insert(browser.id);
    ask(associate);
    decided = service.Decide(true, &database, now);
    const std::string revokedToken = Field("token", Value(decided->text, "token"));
    const auto isRevoked = [&] {
        bool refused = true;
        for (const auto& command : commands(revokedToken)) {
            refused = refused && IsError(ask(command), "not_associated");
        }
        return refused;
    };
    const auto revokeLast = [&] {
        for (const auto& browser : database.listBrowsers()) {
            if (approvedBefore.count(browser.id) == 0) return database.removeBrowser(browser.id);
        }
        return false;
    };
    ask(Message("get-password", revokedToken + "," +
                                    Field("origin", "https://other.example.com") + "," +
                                    Field("entry", other.id)));
    Check(service.PendingApproval().has_value() && revokeLast(), "a browser is revoked");
    decided = service.Decide(true, &database, now);
    Check(IsError(decided->text, "not_associated") &&
              !Contains(decided->text, "synthetic-password"),
          "revoking also stops a question that is already shown");
    Check(isRevoked() && !service.HasLockRequest(), "a revoked browser receives nothing");
    service.SetConfirmPasswords(false);
    Check(isRevoked(), "a revoked browser receives nothing without confirmation either");
    service.TakeVaultChange();
    Check(IsOk(ask(Message("find-logins", site))), "other browsers stay approved");

    // Generator
    const auto generate = [&](const std::string& options) {
        return Value(ask(Message("generate-password", token + "," + options)).value(),
                     "password");
    };
    const std::string plain = generate(R"("length":128,"symbols":false)");
    Check(plain.size() == 128 &&
              plain.find_first_of("!@#$%^&*") == std::string::npos, "password without symbols");
    std::set<char> seen;
    for (const char c : GeneratePassword(20000)) seen.insert(c);
    Check(seen.size() == 70, "every character can be generated");

    // Limits
    now += 100.0;
    bool allowed = true;
    for (int i = 0; i < 10; ++i) {
        allowed = allowed && IsOk(service.Handle(7, Message("status"), &database, now));
    }
    Check(allowed && IsError(service.Handle(7, Message("status"), &database, now + 0.9),
                             "rate_limited") &&
              IsOk(service.Handle(7, Message("status"), &database, now + 1.1)),
          "ten requests in a second");
    now += 100.0;
    const std::string get = Message("get-password",
        token + "," + Field("origin", "https://other.example.com") + "," +
            Field("entry", other.id));
    for (int i = 0; i < 10; ++i) {
        allowed = allowed && IsOk(service.Handle(7, get, &database, now + i));
    }
    Check(allowed && IsError(service.Handle(7, get, &database, now + 30.0), "rate_limited") &&
              IsOk(service.Handle(7, get, &database, now + 61.0)),
          "ten passwords in a minute");
    const std::string guess = Message("check-login",
        token + "," + Field("origin", "https://other.example.com") + "," +
            Field("username", "other-user") + "," + Field("password", "guess"));
    now += 200.0;
    for (int i = 0; i < 10; ++i) {
        allowed = allowed && IsOk(service.Handle(7, guess, &database, now + i));
    }
    Check(allowed && IsError(service.Handle(7, guess, &database, now + 30.0), "rate_limited"),
          "guessing is limited like reading");
    const auto saveMany = [&](int number) {
        return Message("save-login",
            token + "," + Field("origin", "https://many.example.com") + "," +
                Field("username", "user-" + std::to_string(number)) + "," +
                Field("password", "synthetic-password") + "," + Field("title", ""));
    };
    now += 200.0;
    for (int i = 0; i < 10; ++i) {
        allowed = allowed && IsOk(service.Handle(7, saveMany(i), &database, now + i));
    }
    Check(allowed && IsError(service.Handle(7, saveMany(10), &database, now + 30.0), "rate_limited") &&
              database.findByOrigin("https://many.example.com").size() == 10,
          "ten new accounts in a minute");
    now += 200.0;
    for (int i = 0; i < 5; ++i) {
        service.Handle(7, associate, &database, now + i);
        service.Decide(false, &database, now + i);
    }
    Check(IsError(service.Handle(7, associate, &database, now + 10.0), "rate_limited"),
          "five questions in a minute");

    // Locking
    Check(IsOk(ask(Message("lock", token))) && service.TakeLockRequest() &&
              !service.TakeLockRequest(), "an approved browser can lock the vault");
    for (const auto& command : commands(token)) {
        Check(IsError(askLocked(command), "locked"), "locked: " + command.substr(47, 20));
    }
    database.lock();
    for (const auto& command : commands(token)) {
        Check(IsError(ask(command), "locked"),
              "locked vault still referenced: " + command.substr(47, 20));
    }

    // Accounts
    EncryptedDatabase reopened((directory / "vault.pqc").string(), "Synthetic-Master");
    Check(reopened.initialize(), "vault reopened");
    const auto askReopened = [&](const std::string& message) {
        now += 61.0;
        return service.Handle(7, message, &reopened, now);
    };
    Check(IsOk(askReopened(Message("find-logins", site))), "approval lasts after a restart");
    Check(IsError(askReopened(Message("find-logins",
                                      revokedToken + "," + Field("origin", ORIGIN))),
                  "not_associated"), "revocation lasts after a restart");
    EncryptedDatabase second((directory / "second.pqc").string(), "Synthetic-Master");
    now += 61.0;
    Check(second.initialize() && second.listBrowsers().empty() &&
              IsError(service.Handle(7, Message("find-logins", site), &second, now),
                      "not_associated"),
          "another account does not inherit the approval");

    // Log
    bool clean = !records.empty();
    std::set<std::string> results;
    for (const auto& record : records) {
        results.insert(BrowserProtocol::ErrorName(record.result));
        clean = clean && record.command != Command::Status;
    }
    Check(clean && results.count("ok") == 1 && results.count("denied") == 1 &&
              results.count("not_associated") == 1 && results.count("locked") == 1,
          "accepted and refused requests are logged");

    const auto logFile = directory / "access.log";
    const BrowserLog log(logFile);
    for (const auto& record : records) log.Write(record);
    std::ifstream input(logFile);
    const std::string text((std::istreambuf_iterator<char>(input)), {});
    input.close(); // Windows does not rename an open file
    Check(Contains(text, "Test browser\t" + ORIGIN + "\tget-password\tok"),
          "the log names the browser, website, command and result");
    bool secretFound = false;
    for (const auto& word : {std::string("ana"), std::string("maria"), std::string("other-user"),
                             std::string("synthetic-"), std::string("4242"),
                             std::string("Personal"), secret, entry.id, card.id}) {
        secretFound = secretFound || Contains(text, word);
    }
    Check(!secretFound, "the log has no usernames, passwords, cards, tokens or identifiers");
#ifndef _WIN32
    Check((std::filesystem::status(logFile).permissions() & std::filesystem::perms(0777)) ==
              std::filesystem::perms(0600), "the log is private");
#endif
    std::filesystem::resize_file(logFile, BrowserLog::MAX_BYTES);
    log.Write(records.front());
    Check(std::filesystem::file_size(logFile) < 1000 &&
              std::filesystem::exists(logFile.string() + ".1"), "the log has a maximum size");
}

} // namespace

int main() {
    const auto directory = std::filesystem::temp_directory_path() /
        ("pqcwallet-browser-service-" +
         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    TestParser();
    TestReplies();
    TestService(directory);
    std::filesystem::remove_all(directory);
    std::cout << (failures == 0 ? "All browser service tests passed" : "Some tests FAILED")
              << std::endl;
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
