#include "UiPrivacy.h"

#include <cstdlib>
#include <new>

#include "SecureAlloc.h"
#include "SecureMemory.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace {

template <typename T>
void CleanseVector(ImVector<T>& values) {
    SecureMemory::Cleanse(values.Data, static_cast<std::size_t>(values.Capacity) * sizeof(T));
}

} // namespace

void UiPrivacy::UseCleansingAllocator() {
    ImGui::SetAllocatorFunctions(
        [](std::size_t size, void*) { return std::malloc(size); },
        [](void* block, void*) { SecureAlloc::CleanseAndFree(block); });
}

void UiPrivacy::ForgetSession() {
    ImGuiContext& context = *ImGui::GetCurrentContext();

    // Deactivating a field copies its text, so this has to come first.
    ImGui::ClearActiveID();
    // Released blocks are overwritten by the allocator set above.
    context.InputTextState.~ImGuiInputTextState();
    new (&context.InputTextState) ImGuiInputTextState();
    context.InputTextState.Ctx = &context;
    context.InputTextDeactivatedState.ClearFreeMemory();
    CleanseVector(context.TempBuffer);

    // Typed characters that were not processed yet, and the ones already processed.
    CleanseVector(context.InputEventsQueue);
    CleanseVector(context.InputEventsTrail);
    context.InputEventsTrail.resize(0);
    CleanseVector(context.IO.InputQueueCharacters);
    context.IO.ClearEventsQueue();
    context.IO.ClearInputKeys();

    if (context.OpenPopupStack.Size > 0) {
        ImGui::ClosePopupToLevel(0, false);
    }
}

bool UiPrivacy::HasUserActivity() {
    const ImGuiIO& io = ImGui::GetIO();
    if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || io.MouseWheel != 0.0f ||
        io.MouseWheelH != 0.0f || io.InputQueueCharacters.Size > 0) {
        return true;
    }
    for (int key = ImGuiKey_NamedKey_BEGIN; key < ImGuiKey_NamedKey_END; ++key) {
        if (ImGui::IsKeyDown(static_cast<ImGuiKey>(key))) {
            return true;
        }
    }
    return false;
}
