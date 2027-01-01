#pragma once
#include "imgui.h"
#include <string>
#include <vector>
#include <map>

class FontManager {
public:
    static constexpr float DefaultFontSize = 16.0f;
    static constexpr float MinFontSize = 12.0f;
    static constexpr float MaxFontSize = 24.0f;

    FontManager();
    ~FontManager();

    // Initialize the font system
    bool Initialize();

    // Load a specific font
    bool LoadFont(const std::string& name, const std::string& path, float size = 16.0f);

    // Set the current active font
    bool SetActiveFont(const std::string& name);

    // Get available fonts
    std::vector<std::string> GetAvailableFonts() const;

    // Get current font name
    std::string GetCurrentFontName() const;

    // Get current font size
    float GetCurrentFontSize() const;

    // Change font size for current font
    bool ChangeFontSize(float newSize);

    // Select the preferred interface font, when it is available
    bool SelectPreferredFont();

    // Reset to the preferred font at its default size
    void ResetToDefault();

    // Check if font system is ready
    bool IsReady() const { return m_isInitialized; }

private:
    struct FontInfo {
        ImFont* font;
        std::string path;
        float size;
        bool isDefault;
    };

    std::map<std::string, FontInfo> m_fonts;
    std::string m_currentFontName;
    bool m_isInitialized;

    // Try to find system fonts
    std::vector<std::string> FindSystemFonts();

    // Find font files placed by the user in the fonts/ directory
    std::vector<std::string> FindLocalFonts();

    // Load default fonts
    void LoadDefaultFonts();
};
