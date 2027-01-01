#pragma once

// Interface state that lives inside Dear ImGui rather than in our windows.
namespace UiPrivacy {

// Call before ImGui::CreateContext(), so memory released by ImGui is overwritten.
void UseCleansingAllocator();

// Erases text kept for the last edited field, including its undo history, and
// closes every popup. Call when a session ends.
void ForgetSession();

// True if this frame received a key, a click, scrolling or pointer movement.
bool HasUserActivity();

} // namespace UiPrivacy
