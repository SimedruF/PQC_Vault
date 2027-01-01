#include "CsvImportDialog.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "ImGuiFileDialogConfig.h"
#include "ImGuiFileDialog.h"
#include "Settings.h"
#include "WebOrigin.h"
#include "imgui.h"

namespace {

using CsvImport::Kind;

constexpr const char* POPUP_NAME = "Import from Browser";
constexpr const char* FILE_DIALOG = "CsvFileDialog";

const char* Describe(Kind kind) {
    switch (kind) {
        case Kind::New: return "New";
        case Kind::Duplicate: return "Already saved";
        case Kind::Conflict: return "Different password";
        case Kind::Repeated: return "Repeated in the file";
        case Kind::Invalid: break;
    }
    return "Cannot be imported";
}

ImVec4 Color(const float (&color)[4]) {
    return ImVec4(color[0], color[1], color[2], color[3]);
}

std::size_t Count(const std::vector<CsvImport::Row>& rows, Kind kind) {
    return static_cast<std::size_t>(std::count_if(
        rows.begin(), rows.end(), [kind](const auto& row) { return row.kind == kind; }));
}

} // namespace

void CsvImportDialog::Clear() {
    rows_.clear(); // Every entry erases its password
    rows_.shrink_to_fit();
    path_[0] = '\0';
    error_.clear();
    step_ = Step::File;
    added_ = replaced_ = 0;
    deleted_ = false;
    open_ = false;
}

bool CsvImportDialog::Draw(EncryptedDatabase& database) {
    if (open_) {
        ImGui::OpenPopup(POPUP_NAME);
        open_ = false;
    }
    ImGui::SetNextWindowSize(Settings::DialogSize(700.0f, step_ == Step::Preview ? 520.0f : 430.0f),
                             ImGuiCond_Always);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(POPUP_NAME, nullptr,
                                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
        return false;
    }
    if (!error_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, Color(Settings::Instance().GetThemeColors().errorText));
        ImGui::TextWrapped("%s", error_.c_str());
        ImGui::PopStyleColor();
        ImGui::Spacing();
    }
    bool saved = false;
    switch (step_) {
        case Step::File: DrawFile(database); break;
        case Step::Preview: saved = DrawPreview(database); break;
        case Step::Done: DrawDone(); break;
    }
    ImGui::EndPopup();
    return saved;
}

void CsvImportDialog::DrawFile(const EncryptedDatabase& database) {
    const Settings& settings = Settings::Instance();
    ImGui::TextWrapped("Export the passwords from the browser as a CSV file, then choose it here. "
                       "Nothing is saved before you confirm.");
    ImGui::BulletText("Chrome: chrome://password-manager/settings");
    ImGui::BulletText("Brave: brave://password-manager/settings");
    ImGui::BulletText("Firefox: about:logins, menu, Export passwords");
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, Color(settings.GetThemeColors().warningText));
    ImGui::TextWrapped("The CSV file contains every password in readable form. Save it on this "
                       "computer only, not in a synchronized folder, and delete it after the "
                       "import.");
    ImGui::PopStyleColor();
    ImGui::Spacing();

    const float browse = Settings::ButtonWidth("Browse", 90.0f);
    ImGui::SetNextItemWidth(-browse - ImGui::GetStyle().ItemSpacing.x);
    ImGui::InputTextWithHint("##path", "Path of the CSV file", path_, sizeof(path_));
    ImGui::SameLine();
    if (settings.Button("Browse", Settings::ButtonVariant::Secondary, browse)) {
        IGFD::FileDialogConfig config;
        const char* home = std::getenv("HOME");
        config.path = home != nullptr ? home : ".";
        config.flags = ImGuiFileDialogFlags_Modal | ImGuiFileDialogFlags_DontShowHiddenFiles;
        ImGuiFileDialog::Instance()->OpenDialog(FILE_DIALOG, "Choose a CSV file", ".csv", config);
    }
    if (ImGuiFileDialog::Instance()->Display(FILE_DIALOG, ImGuiWindowFlags_NoCollapse,
                                             Settings::DialogSize(680.0f, 460.0f))) {
        if (ImGuiFileDialog::Instance()->IsOk()) {
            const std::string chosen = ImGuiFileDialog::Instance()->GetFilePathName();
            if (chosen.size() < sizeof(path_)) {
                std::snprintf(path_, sizeof(path_), "%s", chosen.c_str());
            }
        }
        ImGuiFileDialog::Instance()->Close();
    }

    ImGui::Separator();
    ImGui::BeginDisabled(path_[0] == '\0');
    if (settings.Button("Preview", Settings::ButtonVariant::Primary, 120.0f)) {
        error_.clear();
        if (CsvImport::ReadFile(path_, database, rows_, error_)) {
            step_ = Step::Preview;
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (settings.Button("Cancel", Settings::ButtonVariant::Secondary, 120.0f)) {
        Clear();
        ImGui::CloseCurrentPopup();
    }
}

void CsvImportDialog::DrawRows() {
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 3.0f;
    if (!ImGui::BeginTable("##rows", 4,
                           ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY |
                               ImGuiTableFlags_BordersInnerH,
                           ImVec2(0.0f, -footer))) {
        return;
    }
    ImGui::TableSetupScrollFreeze(0, 1);
    ImGui::TableSetupColumn("##selected", ImGuiTableColumnFlags_WidthFixed);
    ImGui::TableSetupColumn("Website", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Username", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableSetupColumn("Result", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    ImGui::TableHeadersRow();
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(rows_.size()));
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            auto& row = rows_[static_cast<std::size_t>(i)];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::BeginDisabled(!row.canImport());
            ImGui::Checkbox("##row", &row.selected);
            ImGui::EndDisabled();
            const std::string website = row.entry.origins.empty()
                ? row.entry.unconfirmed_address
                : WebOrigin::DisplayHost(row.entry.origins.front());
            for (const std::string& text : {website, row.entry.username,
                                            std::string(Describe(row.kind))}) {
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextUnformatted(text.c_str());
                if (ImGui::IsItemHovered() && !text.empty()) {
                    ImGui::SetTooltip("%s", text.c_str());
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::EndTable();
}

bool CsvImportDialog::DrawPreview(EncryptedDatabase& database) {
    const Settings& settings = Settings::Instance();
    const auto group = [this](Kind kind, const char* format) {
        const std::size_t count = Count(rows_, kind);
        if (count == 0) {
            return;
        }
        bool all = std::all_of(rows_.begin(), rows_.end(), [kind](const auto& row) {
            return row.kind != kind || row.selected;
        });
        char label[96];
        std::snprintf(label, sizeof(label), format, count);
        if (ImGui::Checkbox(label, &all)) {
            for (auto& row : rows_) {
                row.selected = row.kind == kind ? all : row.selected;
            }
        }
    };
    group(Kind::New, "Import all new logins (%zu)");
    group(Kind::Conflict, "Replace the saved passwords that are different (%zu)");
    group(Kind::Repeated, "Import accounts repeated in the file as separate entries (%zu)");
    const std::size_t invalid = Count(rows_, Kind::Invalid);
    ImGui::TextWrapped("Already saved: %zu. Cannot be imported, without a username or password "
                       "or with unsupported text: %zu.", Count(rows_, Kind::Duplicate), invalid);
    const bool addresses = std::any_of(rows_.begin(), rows_.end(), [](const auto& row) {
        return row.kind != Kind::Invalid && row.entry.origins.empty();
    });
    if (addresses) {
        ImGui::TextWrapped("Apps and addresses without https are kept for you to correct; the "
                           "extension does not fill them.");
    }
    DrawRows();

    const auto selected = std::count_if(rows_.begin(), rows_.end(),
                                        [](const auto& row) { return row.selected; });
    bool saved = false;
    char label[64];
    std::snprintf(label, sizeof(label), "Import %td selected###import", selected);
    ImGui::Separator();
    ImGui::BeginDisabled(selected == 0);
    if (settings.Button(label, Settings::ButtonVariant::Primary, 180.0f)) {
        if (CsvImport::Save(database, rows_)) {
            for (const auto& row : rows_) {
                (row.kind == Kind::Conflict ? replaced_ : added_) += row.selected ? 1 : 0;
            }
            rows_.clear();
            error_.clear();
            step_ = Step::Done;
            saved = true;
        } else {
            error_ = "The passwords could not be saved. The vault was not changed.";
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (settings.Button("Cancel", Settings::ButtonVariant::Secondary, 120.0f)) {
        Clear();
        ImGui::CloseCurrentPopup();
    }
    return saved;
}

void CsvImportDialog::DrawDone() {
    const Settings& settings = Settings::Instance();
    ImGui::TextWrapped("Saved in the vault: %zu new, %zu replaced.", added_, replaced_);
    ImGui::Spacing();
    if (deleted_) {
        ImGui::TextWrapped("The CSV file was deleted. Copies may remain in backups or on the "
                           "disk until that space is used again.");
    } else {
        ImGui::PushStyleColor(ImGuiCol_Text, Color(settings.GetThemeColors().warningText));
        ImGui::TextWrapped("The CSV file still contains your passwords in readable form:");
        ImGui::PopStyleColor();
        ImGui::TextWrapped("%s", path_);
        if (settings.Button("Delete the CSV file", Settings::ButtonVariant::Secondary, 180.0f)) {
            std::error_code failure;
            deleted_ = std::filesystem::remove(path_, failure);
            error_ = deleted_ ? "" : "The file could not be deleted. Delete it yourself.";
        }
    }
    ImGui::Spacing();
    ImGui::TextWrapped("Next, turn off saving passwords in the browser, so that it does not ask "
                       "together with the extension:");
    ImGui::BulletText("Chrome and Brave: Password manager, Settings, Offer to save passwords");
    ImGui::BulletText("Firefox: Settings, Privacy & Security, Ask to save passwords");
    ImGui::TextWrapped("After you have checked the import, you can also delete the passwords "
                       "saved there.");
    ImGui::Separator();
    if (settings.Button("Close", Settings::ButtonVariant::Primary, 120.0f)) {
        Clear();
        ImGui::CloseCurrentPopup();
    }
}
