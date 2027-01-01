#pragma once

#include <string>
#include <vector>

#include "CsvImport.h"

// Dialog that imports the passwords exported by a browser: file, preview, result.
class CsvImportDialog {
public:
    ~CsvImportDialog() { Clear(); }

    void Open() {
        Clear();
        open_ = true;
    }
    // Call in every frame. Returns true once after entries were saved.
    bool Draw(EncryptedDatabase& database);
    // Forgets the passwords that were read.
    void Clear();

private:
    enum class Step { File, Preview, Done };

    void DrawFile(const EncryptedDatabase& database);
    bool DrawPreview(EncryptedDatabase& database);
    void DrawDone();
    void DrawRows();

    bool open_ = false;
    Step step_ = Step::File;
    char path_[1024] = "";
    std::string error_;
    std::vector<CsvImport::Row> rows_;
    std::size_t added_ = 0;
    std::size_t replaced_ = 0;
    bool deleted_ = false;
};
