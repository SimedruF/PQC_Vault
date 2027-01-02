#pragma once

#include <functional>
#include <string>

#include "EncryptedDatabase.h"

// Dialog that lists, shows, adds, edits and deletes the payment cards of the vault.
class CardsDialog {
public:
    // Copies a secret to the clipboard and removes it after a delay.
    using Copy = std::function<bool(const std::string& secret)>;

    ~CardsDialog() { Clear(); }

    void Open() {
        Clear();
        open_ = true;
    }
    // Call in every frame.
    void Draw(EncryptedDatabase& database, const Copy& copy);
    // Forgets what was typed or shown.
    void Clear();

private:
    enum class Step { List, Form, Delete };

    void DrawList(EncryptedDatabase& database, const Copy& copy);
    void DrawDetails(const EncryptedDatabase::Card& card, const Copy& copy);
    void DrawForm(EncryptedDatabase& database);
    void DrawDelete(EncryptedDatabase& database);
    void BeginForm(const EncryptedDatabase::Card* card);
    bool Save(EncryptedDatabase& database);
    void ClearForm();

    bool open_ = false;
    Step step_ = Step::List;
    std::string selected_;  // Identifier of a card
    std::string editing_;   // Empty for a new card
    bool show_number_ = false;
    std::string error_;
    std::string message_;
    char label_[128] = "";
    char holder_[128] = "";
    char number_[32] = "";  // 19 digits with separators
    char expiry_[16] = "";
    char notes_[1024] = "";
};
