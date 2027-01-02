#include "CardsDialog.h"

#include <chrono>
#include <cstdio>

#include "Settings.h"
#include "imgui.h"

namespace {

constexpr const char* POPUP_NAME = "Payment Cards";

void DrawColored(const float (&color)[4], const std::string& text) {
    if (text.empty()) {
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(color[0], color[1], color[2], color[3]));
    ImGui::TextWrapped("%s", text.c_str());
    ImGui::PopStyleColor();
}

// Groups of four digits, as printed on most cards. The caller cleanses the result.
std::string GroupDigits(const std::string& number) {
    std::string text;
    text.reserve(number.size() + number.size() / 4);
    for (std::size_t i = 0; i < number.size(); ++i) {
        if (i != 0 && i % 4 == 0) {
            text += ' ';
        }
        text += number[i];
    }
    return text;
}

// Reads MM/YY or MM/YYYY. The vault checks the values.
bool ReadExpiry(const std::string& text, EncryptedDatabase::Card& card) {
    std::string compact;
    for (const char c : text) {
        if (c != ' ') {
            compact += c;
        }
    }
    const std::size_t slash = compact.find('/');
    if (slash == std::string::npos) {
        return false;
    }
    card.exp_month = compact.substr(0, slash);
    card.exp_year = compact.substr(slash + 1);
    if (card.exp_month.size() == 1) {
        card.exp_month.insert(0, "0");
    }
    if (card.exp_year.size() == 2) {
        card.exp_year.insert(0, "20");
    }
    return true;
}

} // namespace

void CardsDialog::ClearForm() {
    SecureMemory::Cleanse(label_);
    SecureMemory::Cleanse(holder_);
    SecureMemory::Cleanse(number_);
    SecureMemory::Cleanse(expiry_);
    SecureMemory::Cleanse(notes_);
    editing_.clear();
    show_number_ = false;
    error_.clear();
}

void CardsDialog::Clear() {
    ClearForm();
    selected_.clear();
    message_.clear();
    step_ = Step::List;
    open_ = false;
}

void CardsDialog::Draw(EncryptedDatabase& database, const Copy& copy) {
    if (open_) {
        ImGui::OpenPopup(POPUP_NAME);
        open_ = false;
    }
    ImGui::SetNextWindowSize(Settings::DialogSize(560.0f, 500.0f), ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(POPUP_NAME, nullptr,
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        return;
    }
    const auto colors = Settings::Instance().GetThemeColors();
    DrawColored(colors.errorText, error_);
    DrawColored(colors.successText, message_);
    switch (step_) {
        case Step::List: DrawList(database, copy); break;
        case Step::Form: DrawForm(database); break;
        case Step::Delete: DrawDelete(database); break;
    }
    ImGui::EndPopup();
}

void CardsDialog::DrawList(EncryptedDatabase& database, const Copy& copy) {
    const Settings& settings = Settings::Instance();
    const auto cards = database.listCards();
    if (cards.empty()) {
        ImGui::TextWrapped("No cards saved.");
    }
    ImGui::BeginChild("Cards", ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.4f), true);
    for (const auto& card : cards) {
        ImGui::PushID(card.id.c_str());
        // "###" keeps a name that contains "##" visible and the id stable.
        const std::string text = "**** " + card.last_digits + "   " + card.exp_month + "/" +
                                 card.exp_year + "   " + card.label;
        if (ImGui::Selectable("###card", card.id == selected_)) {
            selected_ = card.id;
            show_number_ = false;
            error_.clear();
            message_.clear();
        }
        const ImVec2 position = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText(
            ImVec2(position.x + ImGui::GetStyle().ItemSpacing.x * 0.5f,
                   position.y + ImGui::GetStyle().ItemSpacing.y * 0.5f),
            ImGui::GetColorU32(ImGuiCol_Text), text.c_str());
        ImGui::PopID();
    }
    ImGui::EndChild();

    EncryptedDatabase::Card card;
    const bool found = !selected_.empty() && database.getCard(selected_, card);
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2.0f;
    ImGui::BeginChild("Details", ImVec2(0.0f, -footer));
    if (found) {
        DrawDetails(card, copy);
    } else if (!cards.empty()) {
        ImGui::TextUnformatted("Select a card to view details");
    }
    ImGui::EndChild();

    ImGui::Separator();
    if (settings.Button("Add Card", Settings::ButtonVariant::Primary, 110.0f)) {
        BeginForm(nullptr);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!found);
    if (settings.Button("Edit", Settings::ButtonVariant::Secondary, 90.0f)) {
        BeginForm(&card);
    }
    ImGui::SameLine();
    if (settings.Button("Delete", Settings::ButtonVariant::Secondary, 90.0f)) {
        message_.clear();
        step_ = Step::Delete;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (settings.Button("Close", Settings::ButtonVariant::Secondary, 90.0f)) {
        Clear();
        ImGui::CloseCurrentPopup();
    }
}

void CardsDialog::DrawDetails(const EncryptedDatabase::Card& card, const Copy& copy) {
    const Settings& settings = Settings::Instance();
    ImGui::TextWrapped("%s", card.label.c_str());
    std::string number = show_number_ ? GroupDigits(card.number)
                                      : "**** " + card.number.substr(card.number.size() - 4);
    ImGui::Text("Number: %s", number.c_str());
    SecureMemory::Cleanse(number);
    ImGui::Text("Expires: %s/%s", card.exp_month.c_str(), card.exp_year.c_str());
    if (!card.holder.empty()) {
        ImGui::TextWrapped("Cardholder: %s", card.holder.c_str());
    }
    if (!card.notes.empty()) {
        ImGui::TextWrapped("Notes: %s", card.notes.c_str());
    }
    if (settings.Button(show_number_ ? "Hide Number" : "Show Number",
                        Settings::ButtonVariant::Secondary, 130.0f)) {
        show_number_ = !show_number_;
    }
    ImGui::SameLine();
    if (settings.Button("Copy Number", Settings::ButtonVariant::Secondary, 130.0f)) {
        const bool copied = copy(card.number);
        message_ = copied ? "Number copied; the clipboard is cleared in 30 seconds" : "";
        error_ = copied ? "" : "Failed to copy the number";
    }
}

void CardsDialog::BeginForm(const EncryptedDatabase::Card* card) {
    ClearForm();
    message_.clear();
    show_number_ = card == nullptr; // A saved number stays hidden until asked for
    if (card != nullptr) {
        // Refuse to edit values that do not fit, instead of truncating them on save.
        const auto load = [](auto& buffer, const std::string& value) {
            return value.size() < sizeof(buffer) &&
                   std::snprintf(buffer, sizeof(buffer), "%s", value.c_str()) >= 0;
        };
        if (!load(label_, card->label) || !load(holder_, card->holder) ||
            !load(number_, card->number) || !load(notes_, card->notes) ||
            !load(expiry_, card->exp_month + "/" + card->exp_year)) {
            ClearForm();
            error_ = "This card is too long to edit here";
            return;
        }
        editing_ = card->id;
    }
    step_ = Step::Form;
}

void CardsDialog::DrawForm(EncryptedDatabase& database) {
    const Settings& settings = Settings::Instance();
    ImGui::PushItemWidth(Settings::DialogSize(340.0f, 0.0f).x);
    ImGui::InputTextWithHint("Card name", "Such as Personal card", label_, sizeof(label_));
    ImGui::InputText("Card number", number_, sizeof(number_),
                     show_number_ ? ImGuiInputTextFlags_None : ImGuiInputTextFlags_Password);
    ImGui::Checkbox("Show number", &show_number_);
    ImGui::InputTextWithHint("Expires", "MM/YY", expiry_, sizeof(expiry_));
    ImGui::InputTextWithHint("Cardholder", "Optional, as printed on the card", holder_,
                             sizeof(holder_));
    ImGui::InputTextMultiline("Notes", notes_, sizeof(notes_),
                              ImVec2(0.0f, ImGui::GetTextLineHeight() * 3.0f +
                                               ImGui::GetStyle().FramePadding.y * 2.0f));
    ImGui::PopItemWidth();
    DrawColored(settings.GetThemeColors().warningText,
                "The security code (CVV) is not stored: type it when you pay. Do not write the "
                "CVV or the PIN in the notes.");
    ImGui::Separator();
    if (settings.Button("Save Card", Settings::ButtonVariant::Primary, 120.0f) && Save(database)) {
        ClearForm();
        message_ = "Card saved";
        step_ = Step::List;
    }
    ImGui::SameLine();
    if (settings.Button("Cancel", Settings::ButtonVariant::Secondary, 120.0f)) {
        ClearForm();
        step_ = Step::List;
    }
}

bool CardsDialog::Save(EncryptedDatabase& database) {
    EncryptedDatabase::Card card;
    if (!editing_.empty() && !database.getCard(editing_, card)) {
        error_ = "Failed to load the card";
        return false;
    }
    SecureMemory::Cleanse(card.number);
    card.label = label_;
    card.holder = holder_;
    card.number = number_;
    card.notes = notes_;
    if (!ReadExpiry(expiry_, card)) {
        error_ = "Enter the expiry date as MM/YY";
        return false;
    }
    if (const char* problem = EncryptedDatabase::normalizeCard(card)) {
        error_ = problem;
        return false;
    }
    if (editing_.empty()) {
        if (database.listCards().size() >= EncryptedDatabase::MAX_CARDS) {
            error_ = "The vault already holds the maximum number of cards";
            return false;
        }
        card.created_at = std::to_string(
            std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()));
    }
    if (!(editing_.empty() ? database.addCard(card) : database.updateCard(card))) {
        error_ = "Failed to save the card. The vault was not changed.";
        return false;
    }
    selected_ = card.id;
    return true;
}

void CardsDialog::DrawDelete(EncryptedDatabase& database) {
    const Settings& settings = Settings::Instance();
    EncryptedDatabase::Card card;
    if (!database.getCard(selected_, card)) {
        step_ = Step::List;
        return;
    }
    ImGui::TextWrapped("Delete this card from the vault? This action cannot be undone.");
    ImGui::TextWrapped("%s, **** %s", card.label.c_str(),
                       card.number.substr(card.number.size() - 4).c_str());
    ImGui::Separator();
    if (settings.Button("Delete Forever", Settings::ButtonVariant::Danger, 140.0f)) {
        const bool deleted = database.deleteCard(selected_);
        error_ = deleted ? "" : "Failed to delete the card. The vault was not changed.";
        message_ = deleted ? "Card deleted" : "";
        if (deleted) {
            selected_.clear();
        }
        step_ = Step::List;
    }
    ImGui::SameLine();
    if (settings.Button("Cancel", Settings::ButtonVariant::Secondary, 120.0f)) {
        step_ = Step::List;
    }
}
