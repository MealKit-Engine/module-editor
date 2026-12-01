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

// Scene files, recent scenes, replays, scenarios and the per-scene view state
namespace mealkit::editor {
namespace {

using scene::Entity;

const FileFilter kSceneFilters[] = {{"MealKit scene (*.scene)", "*.scene"}, {"All files (*.*)", "*.*"}};

const FileFilter kReplayFilters[] = {{"MealKit replay, bug report (*.rec, *.zip)", "*.rec;*.zip"}, {"All files (*.*)", "*.*"}};

} // namespace

void Editor::openSceneFile(const std::string& path) {
    loadScene(path);
}

void Editor::loadRecentScenes() {
    m_recentScenes.clear();
    std::string text;
    if (m_project.directory.empty() || !readTextFile(m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor" MEALKIT_SEP "recent_scenes.txt", text)) return;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty() && fileExists(line)) m_recentScenes.push_back(line);
    }
}

void Editor::rememberRecentScene(const std::string& path) {
    if (m_project.directory.empty() || path.empty()) return;
    std::erase(m_recentScenes, path);
    m_recentScenes.insert(m_recentScenes.begin(), path);
    if (m_recentScenes.size() > 8) m_recentScenes.resize(8);
    std::string text;
    for (const std::string& p : m_recentScenes) text += p + "\n";
    createDirectories(m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor");
    writeTextFile(m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor" MEALKIT_SEP "recent_scenes.txt", text);
}

// [File] > [Scenes]: scenes in assets/scenes. Set the start scene (★, mealkit.project scene); double-click to open
void Editor::drawSceneList() {
    if (!m_sceneListOpen) return;
    ImGui::SetNextWindowSize(ImVec2(360, 360), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(trl("Scenes###Scenes"), &m_sceneListOpen)) {
        ImGui::End();
        return;
    }
    const std::string folder = m_project.directory + MEALKIT_SEP "assets" MEALKIT_SEP "scenes";
    static std::string picked;
    ImGui::BeginDisabled(m_mode != Mode::Edit);
    std::string open;
    for (const std::string& name : listFiles(folder, ".scene")) {
        const std::string path = folder + MEALKIT_SEP + name;
        const std::string relative = "scenes/" + name;
        const bool start = relative == m_project.settings.scene;
        const std::string label = std::string(start ? "★ " : "   ") + name + (path == m_scenePath ? std::string("  ") + tr("(open)") : "");
        if (ImGui::Selectable(label.c_str(), picked == path, ImGuiSelectableFlags_AllowDoubleClick)) {
            picked = path;
            if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) open = path;
        }
    }
    ImGui::Separator();
    ImGui::BeginDisabled(picked.empty() || picked == m_scenePath);
    if (iconButton(icon::kLaunch, tr("Open"))) open = picked;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(picked.empty() || m_project.directory.empty());
    if (iconButton(icon::kStarFilled, tr("Set as Start Scene"))) m_projectPanel.setStartScene(m_project, "scenes/" + fileName(picked));
    ImGui::EndDisabled();
    if (hasSceneTool()) {
        ImGui::SameLine();
        ImGui::BeginDisabled(picked.empty());
        if (iconButton(icon::kLaunch, tr("Open in MkRender"))) openInSceneTool("scenes/" + fileName(picked));
        ImGui::EndDisabled();
    }
    ImGui::TextDisabled("%s", tr("★ marks the scene the game starts with (mealkit.project)"));
    ImGui::EndDisabled();
    ImGui::End();
    if (!open.empty()) openSceneFile(open);
}

// ---------------------------------------------------------------- Edit actions

Entity* Editor::selected() { return m_selected ? m_scene.find(m_selected) : nullptr; }

const reflect::TypeInfo* Editor::entityType(const Entity& e) const { return scene::findType(e.type, m_gameTypes); }

bool Editor::isHidden(const Entity& e) const {
    for (const Entity* p = &e; p; p = p->parent ? m_scene.find(p->parent) : nullptr)
        if (m_hidden.count(p->id)) return true;
    return false;
}

bool Editor::isLocked(const Entity& e) const {
    for (const Entity* p = &e; p; p = p->parent ? m_scene.find(p->parent) : nullptr)
        if (m_locked.count(p->id)) return true;
    return false;
}

std::string Editor::viewStatePath() const {
    if (m_project.directory.empty() || m_scenePath.empty()) return {};
    return m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor" MEALKIT_SEP + fileName(m_scenePath) + ".view";
}

// Two lines "hidden 3 5" / "locked 7" + camera bookmarks "camera <1~9> x y z yaw pitch"
void Editor::loadViewState() {
    m_hidden.clear();
    m_locked.clear();
    for (CameraBookmark& b : m_bookmarks) b = {};
    std::string text;
    const std::string path = viewStatePath();
    if (path.empty() || !readTextFile(path, text)) return;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        int slot = 0;
        CameraBookmark b;
        if (sscanf(line.c_str(), "camera %d %f %f %f %f %f", &slot, &b.position.x, &b.position.y, &b.position.z, &b.yaw,
                   &b.pitch) == 6 &&
            slot >= 1 && slot <= 9) {
            b.set = true;
            m_bookmarks[slot - 1] = b;
            continue;
        }
        auto* set = line.rfind("hidden", 0) == 0 ? &m_hidden : line.rfind("locked", 0) == 0 ? &m_locked : nullptr;
        if (!set) continue;
        const char* c = line.c_str() + 6;
        char* next = nullptr;
        for (u32 id = strtoul(c, &next, 10); next != c; id = strtoul(c, &next, 10)) {
            if (id) set->insert(id);
            c = next;
        }
    }
}

void Editor::saveViewState() const {
    const std::string path = viewStatePath();
    if (path.empty()) return;
    std::string text;
    for (auto [name, set] : {std::pair{"hidden", &m_hidden}, std::pair{"locked", &m_locked}}) {
        std::vector<u32> ids(set->begin(), set->end());
        std::sort(ids.begin(), ids.end());
        text += name;
        for (u32 id : ids) text += " " + std::to_string(id);
        text += "\n";
    }
    for (int i = 0; i < 9; ++i) {
        const CameraBookmark& b = m_bookmarks[i];
        if (!b.set) continue;
        char line[160];
        snprintf(line, sizeof(line), "camera %d %.3f %.3f %.3f %.4f %.4f\n", i + 1, b.position.x, b.position.y,
                 b.position.z, b.yaw, b.pitch);
        text += line;
    }
    createDirectories(m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor");
    writeTextFile(path, text);
}

bool Editor::isMarker(const Entity& e) const {
    const reflect::TypeInfo* type = entityType(e);
    return type && (type->flags & reflect::kObjectMarker);
}

bool Editor::isArea(const Entity& e) const {
    const reflect::TypeInfo* type = entityType(e);
    return type && (type->flags & reflect::kObjectArea);
}

void Editor::openSceneDialog() {
    const std::string path = openFileDialog(m_window->nativeHandle(), m_scenePath, "", kSceneFilters, 2);
    if (path.empty()) return;
    loadScene(path);
}

void Editor::openReplayDialog() {
    // Default folder: this project's user folder replays/ (left after every play, game/InputRecord.h)
    const std::string folder = game::userFolder(m_project.settings) + "/" + game::kReplayFolder;
    const std::string path = openFileDialog(m_window->nativeHandle(), "", folder, kReplayFilters, 2);
    if (!path.empty()) requestReplay(path);
}

// Scenario test from editor play (game/Scenario.h): tests/scenarioN.rec (inputs up to tick) + tests/scenarioN.scenario
// with one == check per top-level state value at that tick.
void Editor::saveScenario(u32 tick) {
    const std::string dir = m_project.directory + "/tests";
    createDirectories(dir);
    std::string name;
    for (u32 i = 1; name.empty(); ++i)
        if (!fileExists(dir + "/scenario" + std::to_string(i) + ".scenario")) name = "scenario" + std::to_string(i);
    // Copy the recording (binary; it's flushed every tick)
    const std::string from = game::replayRecordingPath(game::userFolder(m_project.settings));
    std::FILE* in = openFile(from, "rb");
    std::FILE* out = in ? openFile(dir + "/" + name + ".rec", "wb") : nullptr;
    bool copied = in && out;
    char buffer[65536];
    for (size_t n; copied && (n = std::fread(buffer, 1, sizeof(buffer), in)) > 0;)
        copied = std::fwrite(buffer, 1, n, out) == n;
    if (in) std::fclose(in);
    if (out) std::fclose(out);
    if (!copied) {
        setStatus(trf("Could not save the scenario: %s", from.c_str()), true);
        return;
    }
    std::string text = "# Saved in editor play at tick " + std::to_string(tick) +
                       ". Keep the checks that state the rule and delete the rest.\n"
                       "# Run: <game>_headless --test tests/" + name + ".scenario (--update-expected rewrites the == values)\n";
    text += "inputs " + name + ".rec\n";
    text += "ticks " + std::to_string(tick + 1) + "\n";
    const std::string assets = m_project.directory + "/assets/";
    std::string scenePath = m_scenePath;
    std::replace(scenePath.begin(), scenePath.end(), '\\', '/');
    std::string assetsSlash = assets;
    std::replace(assetsSlash.begin(), assetsSlash.end(), '\\', '/');
    if (scenePath.rfind(assetsSlash, 0) == 0) text += "scene " + scenePath.substr(assetsSlash.size()) + "\n";
    text += game::scenarioChecksText(*m_stateView.type, m_stateView.data, tick);
    const std::string path = dir + "/" + name + ".scenario";
    if (!writeTextFile(path, text)) {
        setStatus(trf("Could not save the scenario: %s", path.c_str()), true);
        return;
    }
    MEALKIT_INFO("Scenario saved: %s", path.c_str());
    setStatus(trf("Scenario saved: tests/%s.scenario", name.c_str()));
}

bool Editor::loadScene(const std::string& path) {
    scene::Scene loaded;
    std::string error;
    if (!scene::load(loaded, path, &error)) {
        MEALKIT_ERROR("Cannot open scene %s: %s", path.c_str(), error.c_str());
        setStatus(trf("Could not open: %s", error.c_str()), true);
        return false;
    }
    m_scene = std::move(loaded);
    m_scenePath = path;
    loadViewState();
    m_sceneTime = fileWriteTime(path);
    rememberRecentScene(path);
    m_selected = 0;
    return true; // the tree and the scene switcher show it; no notice
}

} // namespace mealkit::editor
