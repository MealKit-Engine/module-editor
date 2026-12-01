#include "mealkit/editor/app/Editor.h"
#include "mealkit/editor/builds/SharedBuild.h"
#include "mealkit/editor/app/EditorColors.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/Memory.h"
#include "mealkit/core/Profile.h"
#include "mealkit/core/Version.h"
#include "mealkit/editor/play/CodeLink.h"
#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/game/InputRecord.h"
#include "mealkit/game/Scenario.h"
#include "mealkit/platform/FileDialog.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/Process.h"
#include "mealkit/platform/System.h"
#include "mealkit/platform/Window.h"
#include "mealkit/render/Environment.h"
#include "mealkit/render/ModelDraw.h"
#include "mealkit/render/SceneLights.h"
#include "mealkit/rhi/GpuCapture.h"
#include "mealkit/render/ModelDraw.h" // asset::ModelCache + its drawing

#include <algorithm>
#include <functional>
#include <cctype>
#include <filesystem>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <imgui.h>
#include <imgui_internal.h>
#include <cstdio>
#include <cstdlib>
#include <set>

// --input: scripted mouse and keyboard for automated runs
namespace mealkit::editor {
namespace {

using scene::Entity;

} // namespace

void Editor::setTestInput(const std::string& script) {
    m_testInput.clear();
    size_t start = 0;
    while (start <= script.size()) {
        const size_t end = std::min(script.find(';', start), script.size());
        std::string step = script.substr(start, end - start);
        while (!step.empty() && step.front() == ' ') step.erase(0, 1);
        if (!step.empty()) m_testInput.push_back(std::move(step));
        start = end + 1;
    }
}

// One step per frame. A mouse move stays for later frames, because the platform layer also reports the real mouse each frame
void Editor::runTestInput() {
    if (m_testInput.empty()) return;
    ImGuiIO& io = ImGui::GetIO();
    io.AddFocusEvent(true);
    if (m_testStep > 0 || m_testX != 0.0f) io.AddMousePosEvent(m_testX, m_testY);
    if (m_testWait > 0) {
        --m_testWait;
        return;
    }
    if (m_testStep >= m_testInput.size()) return;
    const std::string step = m_testInput[m_testStep++];
    const size_t space = step.find(' ');
    const std::string verb = step.substr(0, space), rest = space == std::string::npos ? std::string() : step.substr(space + 1);
    if (verb == "wait") {
        m_testWait = std::atoi(rest.c_str());
    } else if (verb == "move") {
        std::sscanf(rest.c_str(), "%f %f", &m_testX, &m_testY);
        io.AddMousePosEvent(m_testX, m_testY);
    } else if (verb == "down" || verb == "up") {
        io.AddMouseButtonEvent(rest == "right" ? ImGuiMouseButton_Right : ImGuiMouseButton_Left, verb == "down");
    } else if (verb == "key") {
        const bool ctrl = rest.rfind("ctrl+", 0) == 0;
        const std::string name = ctrl ? rest.substr(5) : rest;
        ImGuiKey key = ImGuiKey_None;
        if (name.size() == 1 && name[0] >= 'a' && name[0] <= 'z') key = static_cast<ImGuiKey>(ImGuiKey_A + (name[0] - 'a'));
        else if (name == "enter") key = ImGuiKey_Enter;
        else if (name == "escape") key = ImGuiKey_Escape;
        else if (name == "delete") key = ImGuiKey_Delete;
        else if (name == "f5") key = ImGuiKey_F5;
        // Pressed and released in one frame: ImGui's event queue keeps them apart
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, true);
        io.AddKeyEvent(key, true);
        io.AddKeyEvent(key, false);
        if (ctrl) io.AddKeyEvent(ImGuiMod_Ctrl, false);
    } else if (verb == "type") {
        io.AddInputCharactersUTF8(rest.c_str());
    } else if (verb == "command") {
        queueCommand(rest);
    } else if (verb == "print") {
        const Entity* e = selected();
        std::printf("INPUT selected=%u multi=%zu sceneDirty=%d undo=%zu tuningDirty=%d folder=%s x=%.3f viewport=%.0f,%.0f,%.0f,%.0f fields=", m_selected, m_multi.size(), 0, size_t{0},
                    m_tuningPanel.docDirty(0) ? 1 : 0, e ? e->folder.c_str() : "", e ? static_cast<double>(e->position.x) : 0.0, static_cast<double>(m_viewport.x),
                    static_cast<double>(m_viewport.y), static_cast<double>(m_viewport.width), static_cast<double>(m_viewport.height));
        if (e)
            for (const auto& [key, value] : e->fields) std::printf("%s=%s,", key.c_str(), value.c_str());
        std::printf("\n");
        std::fflush(stdout);
    }
}

} // namespace mealkit::editor
