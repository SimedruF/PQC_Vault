#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include <stdio.h>
#include <iostream>
#include <fstream>
#include <vector>
#include <filesystem>
#include <algorithm>
#include <optional>
#include <GLFW/glfw3.h> // Includes the OpenGL header as each system needs it
#include <chrono>
#include <thread>
#include "LoginWindow.h"
#include "WalletWindow.h"
#include "FirstTimeSetupWindow.h"
#include "PasswordManager.h"
#include "FontManager.h"
#include "Settings.h"
#include "FileDropQueue.h"
#include "AutoLock.h"
#include "BrowserIntegration.h"
#include "InstanceLock.h"
#include "SystemLockMonitor.h"
#include "UiPrivacy.h"

static void glfw_error_callback(int error, const char* description) {
    fprintf(stderr, "GLFW Error %d: %s\n", error, description);
}

static void glfw_file_drop_callback(GLFWwindow* window, int count, const char** paths) {
    double cursorX = 0.0;
    double cursorY = 0.0;
    glfwGetCursorPos(window, &cursorX, &cursorY);
    FileDropQueue::Push(cursorX, cursorY, count, paths);
}

// Shown instead of the login screen when the same data is already open.
static bool DrawAlreadyRunning() {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(Settings::DialogSize(460.0f, 0.0f).x, 0.0f),
                             ImGuiCond_Always);
    bool close = false;
    if (ImGui::Begin("PQC Wallet is already open", nullptr,
                     ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                         ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextWrapped("Another window is using the same vault. Continue there, or close "
                           "it before opening a new one.");
        ImGui::Spacing();
        close = Settings::Instance().Button("Close", Settings::ButtonVariant::Primary, 120.0f);
    }
    ImGui::End();
    return close;
}

int main() {
    // The data directories are relative to the current directory, so is the lock.
    const InstanceLock instanceLock(".pqcwallet.lock");
    const bool alreadyRunning = instanceLock.GetStatus() == InstanceLock::Status::Busy;
    if (instanceLock.GetStatus() == InstanceLock::Status::Unavailable) {
        std::cerr << "Warning: cannot check whether another instance is running" << std::endl;
    }

    // Setup GLFW
    glfwSetErrorCallback(glfw_error_callback);
    if (!glfwInit()) {
        return 1;
    }

    // GL 3.0 + GLSL 130
    const char* glsl_version = "#version 130";
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);

    // The desktop finds the icon through this name (StartupWMClass in the shortcut).
#ifdef GLFW_X11_CLASS_NAME
    glfwWindowHintString(GLFW_X11_CLASS_NAME, "PQCWallet");
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "PQCWallet");
#endif
#ifdef GLFW_WAYLAND_APP_ID
    glfwWindowHintString(GLFW_WAYLAND_APP_ID, "PQCWallet");
#endif

    // Create window with graphics context
    GLFWwindow* window = glfwCreateWindow(800, 600, "PQC Wallet - Post-Quantum Cryptography Wallet", nullptr, nullptr);
    if (window == nullptr) {
        return 1;
    }
    
    glfwMakeContextCurrent(window);
    glfwSwapInterval(1); // Enable vsync

    // Setup Dear ImGui context
    IMGUI_CHECKVERSION();
    UiPrivacy::UseCleansingAllocator();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO(); (void)io;
    
    // Enable docking
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // Keep ViewportsEnable disabled for now
    // io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;

    // Setup Dear ImGui style - Apply theme from settings
    Settings& settings = Settings::Instance();
    settings.ApplyTheme();
    
    // Additional style customization moved to ApplyTheme() method

    // When viewports are enabled we tweak WindowRounding/WindowBg so platform windows can look identical to regular ones.
    ImGuiStyle& style = ImGui::GetStyle();
    if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        style.WindowRounding = 0.0f;
        style.Colors[ImGuiCol_WindowBg].w = 1.0f;
    }

    // Setup Platform/Renderer backends
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init(glsl_version);
    glfwSetDropCallback(window, glfw_file_drop_callback);

    // Initialize Font Manager
    FontManager fontManager;
    if (!fontManager.Initialize()) {
        std::cerr << "Warning: Failed to initialize font manager, using default fonts" << std::endl;
    }
    
    fontManager.SelectPreferredFont();

    // Create windows
    LoginWindow loginWindow;
    WalletWindow walletWindow;
    FirstTimeSetupWindow setupWindow;
    
    // Set font manager for wallet window
    walletWindow.SetFontManager(&fontManager);
    
    // Check if this is first-time setup
    PasswordManager pm;
    bool needsSetup = !pm.HasAnyUsers();
    bool isLoggedIn = false;

    SystemLockMonitor systemMonitor;
    AutoLock autoLock(AutoLock::Now());
    BrowserIntegration browser([] { glfwPostEmptyEvent(); });

    // Every end of a session passes through here, whatever caused it.
    const auto endSession = [&](std::optional<LockReason> reason) {
        isLoggedIn = false;
        browser.SessionEnded();
        UiPrivacy::ForgetSession();
        if (reason) {
            loginWindow.ShowLocked(LockMessage(*reason));
            glfwSetWindowTitle(window, "PQC Wallet - Locked");
        } else {
            glfwSetWindowTitle(window, "PQC Wallet");
        }
    };
    
    // Main loop
    while (!glfwWindowShouldClose(window)) {
        // A minimized window draws nothing, but must still lock on time.
        const bool minimized = glfwGetWindowAttrib(window, GLFW_ICONIFIED) != 0;
        if (minimized) {
            glfwWaitEventsTimeout(0.25);
        } else {
            glfwPollEvents();
        }

        const AutoLock::Clocks now = AutoLock::Now();
        const int idleMinutes = settings.GetAutoLockMinutes();
        const std::optional<LockReason> idleReason = autoLock.Check(now, idleMinutes);
        const std::optional<LockReason> systemReason = systemMonitor.Poll();
        if (const auto reason = systemReason ? systemReason : idleReason) {
            if (isLoggedIn) {
                walletWindow.RequestLock();
                endSession(reason);
                printf("Session locked.\n");
            } else {
                loginWindow.ForgetTypedPassword();
                UiPrivacy::ForgetSession();
            }
        }
        systemMonitor.AllowSuspend();

        // Requests from a browser do not count as activity of the user.
        if (!alreadyRunning) {
            browser.Update(settings, walletWindow.GetDatabase());
            if (browser.TakeLockRequest() && isLoggedIn) {
                walletWindow.RequestLock();
                endSession(LockReason::Manual);
                printf("Session locked.\n");
            }
            if (browser.TakeVaultChange()) {
                walletWindow.RefreshVault();
            }
            if (browser.TakeAttention()) {
                glfwRequestWindowAttention(window);
            }
            walletWindow.SetBrowserStatus(browser.StatusText());
        }

        if (minimized) {
            walletWindow.UpdateInBackground();
            continue;
        }

        // Start the Dear ImGui frame
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();
        if (UiPrivacy::HasUserActivity()) {
            autoLock.RecordActivity(now);
        }
        walletWindow.SetSecondsUntilLock(autoLock.SecondsLeft(now, idleMinutes));
        
        // Check if theme has changed and reapply if needed
        if (settings.HasThemeChanged()) {
            printf("Theme change detected - reapplying theme\n");
            settings.ApplyTheme();
            settings.ClearThemeChanged();
        }

        // Enable docking
        const ImGuiID dockspaceId = ImGui::DockSpaceOverViewport(
            0, ImGui::GetMainViewport(), ImGuiDockNodeFlags_AutoHideTabBar);

        if (alreadyRunning) {
            if (DrawAlreadyRunning()) {
                glfwSetWindowShouldClose(window, GLFW_TRUE);
            }
        } else if (needsSetup) {
            // Show first-time setup
            setupWindow.Draw();
            
            if (setupWindow.IsSetupComplete()) {
                needsSetup = false;
                loginWindow.RefreshUsers();
                printf("First-time setup completed!\n");
            }
        } else if (!isLoggedIn) {
            // Draw login window
            loginWindow.Draw();
            
            // Check for login attempt
            if (loginWindow.IsLoginAttempted()) {
                printf("Login attempt:\n");
                printf("Username: %s\n", loginWindow.GetUsername().c_str());
                
                if (loginWindow.IsLoginSuccessful()) {
                    isLoggedIn = true;
                    walletWindow.SetUserInfo(loginWindow.GetUsername(), loginWindow.GetPassword());
                    glfwSetWindowTitle(window, "PQC Wallet - Unlocked");
                    printf("Login successful!\n");
                    printf("Welcome, %s!\n", loginWindow.GetUsername().c_str());
                } else {
                    printf("Login failed!\n");
                }
                
                loginWindow.ResetLoginAttempt();
                loginWindow.ResetLoginStatus();
            }
        } else {
            // Draw wallet window
            walletWindow.Draw(dockspaceId);
            
            // Check if user wants to logout
            if (walletWindow.ShouldClose()) {
                const bool locked = walletWindow.IsLocked();
                endSession(locked ? std::optional(LockReason::Manual) : std::nullopt);
                printf(locked ? "Session locked.\n" : "User logged out.\n");
            } else {
                browser.DrawApproval(walletWindow.GetDatabase());
            }
        }

        // Rendering
        ImGui::Render();
        int display_w, display_h;
        glfwGetFramebufferSize(window, &display_w, &display_h);
        glViewport(0, 0, display_w, display_h);
        glClearColor(0.05f, 0.05f, 0.05f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        // Update and Render additional Platform Windows
        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            GLFWwindow* backup_current_context = glfwGetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            glfwMakeContextCurrent(backup_current_context);
        }

        glfwSwapBuffers(window);
    }

    // Cleanup
    browser.Stop();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();

    glfwDestroyWindow(window);
    glfwTerminate();

    return 0;
}
