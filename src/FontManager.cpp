#include "FontManager.h"
#include <iostream>
#include <fstream>
#include <filesystem>
#include <algorithm>
#include <cctype>
#include <cstring>

namespace {

// ImGui asserts on data that is not a font (for example, an HTML error page
// saved as .ttf), so check the file signature before handing it over.
bool HasFontSignature(const std::string& path) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) {
        return false;
    }
    std::ifstream file(path, std::ios::binary);
    char signature[4] = {};
    if (!file.read(signature, sizeof(signature))) {
        return false;
    }
    static constexpr char trueType[4] = {0, 1, 0, 0};
    return std::memcmp(signature, trueType, 4) == 0 ||
           std::memcmp(signature, "true", 4) == 0 ||
           std::memcmp(signature, "OTTO", 4) == 0 ||
           std::memcmp(signature, "ttcf", 4) == 0;
}

} // namespace

FontManager::FontManager() : m_currentFontName("Default"), m_isInitialized(false) {
}

FontManager::~FontManager() {
    // ImGui handles font cleanup automatically
}

bool FontManager::Initialize() {
    if (m_isInitialized) {
        return true;
    }
    
    std::cout << "Initializing Font Manager..." << std::endl;
    
    // Load default fonts first
    LoadDefaultFonts();
    
    // Local fonts take precedence over system fonts with the same name
    std::vector<std::string> fontPaths = FindLocalFonts();
    const auto systemFonts = FindSystemFonts();
    fontPaths.insert(fontPaths.end(), systemFonts.begin(), systemFonts.end());
    for (const auto& fontPath : fontPaths) {
        const std::string fontName = std::filesystem::path(fontPath).stem().string();
        if (m_fonts.find(fontName) == m_fonts.end()) {
            LoadFont(fontName, fontPath, DefaultFontSize);
        }
    }
    
    // Build the font atlas
    ImGui::GetIO().Fonts->Build();
    
    m_isInitialized = true;
    
    std::cout << "Font Manager initialized with " << m_fonts.size() << " fonts" << std::endl;
    for (const auto& [name, info] : m_fonts) {
        std::cout << "  - " << name << " (" << info.size << "px)" << std::endl;
    }
    
    return true;
}

bool FontManager::LoadFont(const std::string& name, const std::string& path, float size) {
    // Check if font file exists
    if (!std::filesystem::exists(path)) {
        std::cout << "Font file not found: " << path << std::endl;
        return false;
    }
    
    if (!HasFontSignature(path)) {
        std::cout << "Ignoring invalid font file: " << path << std::endl;
        return false;
    }
    
    // Load the font
    ImFont* font = ImGui::GetIO().Fonts->AddFontFromFileTTF(path.c_str(), size);
    if (!font) {
        std::cout << "Failed to load font: " << path << std::endl;
        return false;
    }
    
    // Store font info
    FontInfo fontInfo;
    fontInfo.font = font;
    fontInfo.path = path;
    fontInfo.size = size;
    fontInfo.isDefault = false;
    
    m_fonts[name] = fontInfo;
    
    std::cout << "Font loaded successfully: " << name << " from " << path << std::endl;
    return true;
}

bool FontManager::SetActiveFont(const std::string& name) {
    auto it = m_fonts.find(name);
    if (it == m_fonts.end()) {
        std::cout << "Font not found: " << name << std::endl;
        return false;
    }
    
    // Set the font as current
    ImGui::GetIO().FontDefault = it->second.font;
    // Fonts are rasterized on demand, so only the base size has to change.
    // ImGui applies this value at the start of the next frame.
    ImGui::GetStyle()._NextFrameFontSizeBase = it->second.size;
    m_currentFontName = name;
    
    std::cout << "Active font set to: " << name << std::endl;
    return true;
}

std::vector<std::string> FontManager::GetAvailableFonts() const {
    std::vector<std::string> fontNames;
    for (const auto& [name, info] : m_fonts) {
        fontNames.push_back(name);
    }
    return fontNames;
}

std::string FontManager::GetCurrentFontName() const {
    return m_currentFontName;
}

float FontManager::GetCurrentFontSize() const {
    auto it = m_fonts.find(m_currentFontName);
    if (it != m_fonts.end()) {
        return it->second.size;
    }
    return 16.0f; // Default size
}

bool FontManager::ChangeFontSize(float newSize) {
    auto it = m_fonts.find(m_currentFontName);
    if (it == m_fonts.end()) {
        return false;
    }
    
    it->second.size = std::clamp(newSize, MinFontSize, MaxFontSize);
    return SetActiveFont(m_currentFontName);
}

bool FontManager::SelectPreferredFont() {
    for (const char* name : {"DejaVuSans", "Roboto-Regular", "Default Large"}) {
        if (m_fonts.find(name) != m_fonts.end()) {
            return SetActiveFont(name);
        }
    }
    return false;
}

void FontManager::ResetToDefault() {
    if (SelectPreferredFont()) {
        ChangeFontSize(DefaultFontSize);
    }
}

std::vector<std::string> FontManager::FindLocalFonts() {
    std::vector<std::string> localFonts;
    std::error_code error;
    std::filesystem::directory_iterator entry("./fonts", error);
    const std::filesystem::directory_iterator end;
    while (!error && entry != end) {
        std::string extension = entry->path().extension().string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (extension == ".ttf" || extension == ".otf") {
            localFonts.push_back(entry->path().string());
        }
        entry.increment(error);
    }
    std::sort(localFonts.begin(), localFonts.end());
    return localFonts;
}

std::vector<std::string> FontManager::FindSystemFonts() {
    std::vector<std::string> systemFonts;
    
    // Linux font paths
    std::vector<std::string> linuxPaths = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf"
    };
    
    // macOS font paths
    std::vector<std::string> macosPaths = {
        "/System/Library/Fonts/Arial.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Times.ttc"
    };
    
    // Windows font paths
    std::vector<std::string> windowsPaths = {
        "C:\\Windows\\Fonts\\arial.ttf",
        "C:\\Windows\\Fonts\\calibri.ttf",
        "C:\\Windows\\Fonts\\segoeui.ttf"
    };
    
    // Check all paths
    std::vector<std::string> allPaths;
    allPaths.insert(allPaths.end(), linuxPaths.begin(), linuxPaths.end());
    allPaths.insert(allPaths.end(), macosPaths.begin(), macosPaths.end());
    allPaths.insert(allPaths.end(), windowsPaths.begin(), windowsPaths.end());
    
    for (const auto& path : allPaths) {
        if (std::filesystem::exists(path)) {
            systemFonts.push_back(path);
        }
    }
    
    return systemFonts;
}

void FontManager::LoadDefaultFonts() {
    // Select the bitmap font explicitly: AddFontDefault() picks by font size, and
    // ImGui asserts if activating a larger font later changes that choice.
    ImFont* defaultFont = ImGui::GetIO().Fonts->AddFontDefaultBitmap();
    
    FontInfo fontInfo;
    fontInfo.font = defaultFont;
    fontInfo.path = "default";
    fontInfo.size = 13.0f; // ImGui default size
    fontInfo.isDefault = true;
    
    m_fonts["Default"] = fontInfo;
    
    // Load larger default font
    ImFontConfig fontConfig;
    fontConfig.SizePixels = 16.0f;
    ImFont* largeFont = ImGui::GetIO().Fonts->AddFontDefaultBitmap(&fontConfig);
    
    FontInfo largeFontInfo;
    largeFontInfo.font = largeFont;
    largeFontInfo.path = "default";
    largeFontInfo.size = 16.0f;
    largeFontInfo.isDefault = true;
    
    m_fonts["Default Large"] = largeFontInfo;
}
