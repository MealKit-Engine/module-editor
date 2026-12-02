#include <mkkit/Style.h>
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
#include "mealkit/editor/app/EditorShared.h"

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

// Default layout, menu bar, status bar, notices and progress
namespace mealkit::editor {
namespace {

// Windows docked as tabs in the bottom row (default layout)
const ImVec4 kPlayColor(0.42f, 0.24f, 0.08f, 1.0f); // menu bar during play

} // namespace

// ---------------------------------------------------------------- UI

// Predefined layouts: the scene view; a column on the right with [Data] (tall field lists) and [Previews] as the tab behind it;
// a bottom row split into [Assets] (wide: folders | files | preview) on the left and [Debug] on the right, so the log stays in sight while browsing.
// Play shrinks the bottom row and brings [State] to front; lookdev puts a large [Lookdev] window at the top right with [Data] under it.
void Editor::setupDefaultLayout(u32 dockId, LayoutPreset preset) {
    m_sceneOpen = true;
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::DockBuilderRemoveNode(dockId);
    ImGui::DockBuilderAddNode(dockId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dockId, viewport->WorkSize);
    ImGuiID center = dockId;
    m_previewOpen = true;
    const f32 rightShare = preset == LayoutPreset::LookDev ? 0.42f : preset == LayoutPreset::Data ? 0.5f : 0.30f;
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, rightShare, nullptr, &center);
    const f32 bottomShare = preset == LayoutPreset::Play ? 0.18f : preset == LayoutPreset::Build ? 0.5f : preset == LayoutPreset::Sound ? 0.4f : preset == LayoutPreset::Data ? 0.2f : 0.26f;
    ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, bottomShare, nullptr, &center);
    const ImGuiID bottomRight = ImGui::DockBuilderSplitNode(bottom, ImGuiDir_Right, 0.4f, nullptr, &bottom);
    ImGui::DockBuilderDockWindow(kUiWindow, center); // a tab behind the viewport
    ImGui::DockBuilderDockWindow(kSceneWindow, center);
    m_sceneFrontFrames = 2;
    if (preset == LayoutPreset::LookDev) {
        const ImGuiID rightBottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.45f, nullptr, &right);
        ImGui::DockBuilderDockWindow("Previews###Previews", right);
        right = rightBottom;
        openPreviewPage(PreviewPage::LookDev);
    } else {
        ImGui::DockBuilderDockWindow("Previews###Previews", right);
    }
    ImGui::DockBuilderDockWindow("Data###Data", right); // docked last: the front tab of the right column
    ImGui::DockBuilderDockWindow("Assets###Assets", bottom);
    // Debug windows are tabs of the bottom right strip, open or not, so one opened later lands there
    for (const char* name : {"Build Output###BuildOutput", "Profiler###Profiler", "Memory###Memory", "Sound Monitor###SoundMonitor",
                             "Simulation State###SimState", "Tests###Tests", "Balance###Balance", "Console###Console"})
        ImGui::DockBuilderDockWindow(name, bottomRight);
    ImGui::DockBuilderFinish(dockId);
    m_consoleOpen = true;
    m_consoleFront = 3;
    if (preset == LayoutPreset::Play && projectHas("sim")) openDebugPage(DebugPage::State);
    if (preset == LayoutPreset::Ui) openUiPanel(); // the UI window in front of the viewport, [Data] beside it for the strings and tuning
    if (preset == LayoutPreset::Sound && m_audio && projectHas("audio")) { // sound monitor beside a tall [Assets] (previews), the sounds page in [Data]
        m_soundMonitorOpen = true;
        m_soundMonitorFront = 3;
        openDataPage(DataPage::Sounds, 0);
    }
    if (preset == LayoutPreset::Data) openDataPage(DataPage::Tuning, 0); // [Data] gets half of the width
    if (preset == LayoutPreset::Build) { // build output and console big at the bottom, the settings window floating
        ImGui::DockBuilderDockWindow("Console###Console", bottom);
        ImGui::DockBuilderDockWindow("Build Output###BuildOutput", bottom);
        m_consoleOpen = m_buildOutputOpen = true;
        m_buildOutputFront = 3;
        m_buildSettingsOpen = true;
    }
}

void Editor::drawMenuBar() {
    const bool editing = m_mode == Mode::Edit;
    if (!editing) ImGui::PushStyleColor(ImGuiCol_MenuBarBg, kPlayColor); // so it's clear you're in play
    const bool open = ImGui::BeginMainMenuBar();
    if (!editing) ImGui::PopStyleColor();
    if (!open) return;

    // Enabled during play too: each item decides for itself
    if (ImGui::BeginMenu(tr("Project"))) {
        commandMenuItem("Settings..."); // a floating dialog: project settings, preferences, tools and shortcuts are its pages
        ImGui::Separator();
        // Back to the project list: MealKit Manager. The editor stays open
        if (ImGui::MenuItem(tr("Project Manager"))) {
            const std::string manager = editorUserDirectory() + MEALKIT_SEP "manager" MEALKIT_SEP "MealKitManager" + exeSuffix();
            if (!fileExists(manager)) setStatus(tr("MealKit Manager is not installed"), true);
            else if (!launchDetached(manager, "--engine \"" + m_engineDirectory + "\"", m_engineDirectory))
                setStatus(tr("Could not start MealKit Manager"), true);
        }
        commandMenuItem("Open Project Folder");
        commandMenuItem("Open Release Folder");
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Exit"))) m_quit = true;
        ImGui::EndMenu();
    }
    if (projectHas("scene") && ImGui::BeginMenu(tr("Scene"), editing)) {
        commandMenuItem("Open...");
        if (ImGui::BeginMenu(tr("Recent Scenes"), !m_recentScenes.empty())) {
            std::string chosen;
            for (const std::string& path : m_recentScenes)
                if (ImGui::MenuItem(fileName(path).c_str(), nullptr, path == m_scenePath)) chosen = path;
            ImGui::EndMenu();
            if (!chosen.empty() && chosen != m_scenePath) openSceneFile(chosen);
        }
        ImGui::Separator();
        if (hasSceneTool() && ImGui::MenuItem(tr("Open in MkRender"), nullptr, false, !m_scenePath.empty())) {
            const std::string assets = m_project.directory + MEALKIT_SEP "assets" MEALKIT_SEP;
            openInSceneTool(m_scenePath.rfind(assets, 0) == 0 ? m_scenePath.substr(assets.size()) : m_scenePath);
        }
        ImGui::Separator();
        commandMenuItem("Open Replay...");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Edit"), editing)) {
        commandMenuItem("Undo");
        commandMenuItem("Redo");
        ImGui::EndMenu();
    }
    // Every dockable window is here and only here; the other menus hold actions (and dialogs such as Settings and Build Profiles)
    if (ImGui::BeginMenu(tr("Window"))) {
        // Layouts first: one pick gives a whole set of windows. Then windows by what they are for
        if (ImGui::BeginMenu(tr("Layout"))) {
            const char* names[] = {tr("Edit"), tr("Play"), tr("Look Dev"), tr("Build"), tr("UI"), tr("Sounds"), tr("Data")};
            for (int i = 0; i < 7; ++i)
                if (ImGui::MenuItem(names[i], nullptr, static_cast<int>(m_layoutPreset) == i)) {
                    m_layoutPreset = static_cast<LayoutPreset>(i);
                    m_layoutReset = true;
                }
            ImGui::Separator();
            commandMenuItem("Reset Layout");
            // Layouts the user saved (per user, in the editor's folder)
            const std::string saved = editorUserDirectory() + MEALKIT_SEP "layouts";
            const std::vector<std::string> layouts = listFiles(saved, ".ini");
            if (!layouts.empty()) ImGui::Separator();
            for (const std::string& f : layouts)
                if (ImGui::MenuItem(f.substr(0, f.size() - 4).c_str())) m_layoutLoad = saved + MEALKIT_SEP + f;
            ImGui::Separator();
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
            ImGui::InputTextWithHint("##layoutName", tr("Layout name"), m_layoutName, sizeof(m_layoutName));
            ImGui::SameLine();
            ImGui::BeginDisabled(!data::validRowId(m_layoutName));
            if (ImGui::SmallButton(tr("Save"))) {
                createDirectories(saved);
                ImGui::SaveIniSettingsToDisk((saved + MEALKIT_SEP + m_layoutName + ".ini").c_str());
                m_layoutName[0] = 0;
            }
            ImGui::EndDisabled();
            ImGui::EndMenu();
        }
        ImGui::SeparatorText(tr("Work"));
        commandMenuItem("Viewport", &m_sceneOpen, icon::kCube);
        if (projectHas("ui")) commandMenuItem("UI", &m_uiWorkspaceOpen, icon::kPreview);
        if (projectHas("scene")) commandMenuItem("Scenes", &m_sceneListOpen, icon::kTree);
        ImGui::SeparatorText(tr("Content"));
        commandMenuItem("Assets", &m_assetsOpen, icon::kFolder);
        commandMenuItem("Data", &m_dataOpen, icon::kData); // tuning, tables, feedback and sounds are its pages (their commands stay in the palette)
        commandMenuItem("Previews", &m_previewOpen, icon::kPreview); // look dev and cutscenes are its pages
        commandMenuItem("Modules", &m_modulesOpen, "\xEE\xA2\xBD"); // puzzle piece, as in the window title; engine and source modules of the project, and the registry
        ImGui::SeparatorText(tr("Diagnostics"));
        commandMenuItem("Console", &m_consoleOpen, icon::kLog);
        commandMenuItem("Build Output", &m_buildOutputOpen, icon::kBuild);
        commandMenuItem("Profiler", &m_profilerOpen, icon::kPerformance);
        // Rarely open in the same session: one level down (the palette still finds them by name)
        if (ImGui::BeginMenu(tr("More Diagnostics"))) {
            commandMenuItem("Memory", &m_memoryOpen, icon::kPerformance);
            if (m_audio && projectHas("audio")) commandMenuItem("Sound Monitor", &m_soundMonitorOpen, icon::kSound);
            if (projectHas("sim")) commandMenuItem("Simulation State", &m_simStateOpen, icon::kState);
            commandMenuItem("Tests", &m_testsOpen, icon::kTests);
            commandMenuItem("Balance", &m_balanceOpen, icon::kBalance);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        commandMenuItem("Maximize Viewport", &m_sceneMaximized);
        commandMenuItem("Command Palette");
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu(tr("Build"), !m_project.directory.empty())) {
        // Game code (hot reload) is the everyday loop; profiles make the game players get (Unity Build Profiles, Godot Export)
        commandMenuItem("Build Game Code (Hot Reload)");
        ImGui::Separator();
        ImGui::TextDisabled("%s", trf("Active profile: %s", m_buildPanel.activeTitle().c_str()).c_str());
        commandMenuItem("Build Active Profile");
        commandMenuItem("Build and Run");
        commandMenuItem("Cancel Build");
        ImGui::Separator();
        commandMenuItem("Build Profiles...", &m_buildSettingsOpen);
        commandMenuItem("Open Release Folder");
        ImGui::EndMenu();
    }
    // Tool suite (editor/Tools.h): opens MealKit tools from separate repos with this project
    if ((!m_tools.empty() || !m_installableTools.empty()) && !m_project.directory.empty() && ImGui::BeginMenu(tr("Tools"))) { // installing and rescanning are in [Settings]
        for (const ToolInfo& t : m_tools) {
            const std::string label = t.version.empty() ? t.name : t.name + "  " + t.version;
            if (ImGui::MenuItem(label.c_str(), nullptr, false, t.problem == ToolInfo::Problem::None))
                launchTool(t, m_project.directory);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                if (t.problem == ToolInfo::Problem::Protocol)
                    ImGui::SetTooltip("%s", trf("Needs tool protocol %u, this editor has %u", t.protocol, live::kProtocol).c_str());
                else if (t.problem == ToolInfo::Problem::MissingExe)
                    ImGui::SetTooltip("%s", trf("Program not found: %s", t.exe.c_str()).c_str());
                else ImGui::SetTooltip("%s", t.folder.c_str());
            }
        }
        // Not installed yet: MealKit Manager installs tools (its Tools page)
        if (!m_installableTools.empty()) {
            if (!m_tools.empty()) ImGui::Separator();
            for (const mkcontract::AvailableTool& a : m_installableTools) {
                ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                const bool clicked = ImGui::MenuItem(trf("%s (install in MealKit Manager...)", a.name.c_str()).c_str());
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered() && !a.summary.empty()) ImGui::SetTooltip("%s", a.summary.c_str());
                if (clicked && !openManagerTools()) setStatus(tr("Could not start MealKit Manager"), true);
            }
        }
        ImGui::EndMenu();
    }


    // No game module: nothing to play, so no play button, scene switcher or player options
    if (!projectHas("game")) {
        ImGui::EndMainMenuBar();
        return;
    }
    const f32 width = ImGui::GetFrameHeight() * 2.2f;
    ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX() + 8.0f, (ImGui::GetWindowWidth() - width) * 0.5f));
    // docs/TOOL_DESIGN.md 3.2: no colored fills. Editing: a neutral pill with a positive-green play glyph;
    // playing is the active state, so the accent fills the button behind the stop glyph
    const ImGuiStyle& style = ImGui::GetStyle();
    // Buttons are flat at rest in the suite style, but the play button is the one round, boxed button
    const ImVec4 fill = editing ? style.Colors[ImGuiCol_FrameBg] : mkkit::accent();
    const ImVec4 hover = editing ? style.Colors[ImGuiCol_FrameBgHovered] : mkkit::accentHover();
    ImGui::PushStyleColor(ImGuiCol_Button, fill);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hover);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFrameHeight() * 0.5f); // pill
    ImGui::BeginDisabled(editing && !m_gameLoaded); // can't play without the game DLL
    if (ImGui::Button("##playStop", ImVec2(width, 0.0f))) {
        if (editing) m_playRequest = true;
        else m_stopRequest = true;
    }
    drawGlyph(ImGui::GetWindowDrawList(), editing ? icon::kPlay : icon::kStop, ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetFontSize() * 0.82f,
              editing ? ImGui::GetColorU32(ImVec4(0x2D / 255.0f, 0xB5 / 255.0f, 0x74 / 255.0f, 1.0f)) : ImGui::GetColorU32(ImGuiCol_Text));
    ImGui::EndDisabled();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled | ImGuiHoveredFlags_DelayShort))
        ImGui::SetTooltip("%s", editing && !m_gameLoaded ? m_gameStatus.c_str() : editing ? tr("Play (F5)") : tr("Stop (F5)"));

    // The bar's controls sit directly on it until hovered. Switching scenes is in the Scene menu and the status bar's scene name
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));

    // Play options (only before play, so the play controls have the room): player count, with several more join windows open
    if (editing) {
        const char* counts[] = {tr("Solo"), tr("2 players"), tr("3 players"), tr("4 players")};
        const int players = static_cast<int>(m_playPlayers) - 1;
        const std::string countLabel = std::string(icon::kPeople) + "  " + counts[players];
        ImGui::SetNextItemWidth(ImGui::CalcTextSize(counts[1]).x + ImGui::GetFrameHeight() * 2.6f);
        if (beginCombo("##playOptions", countLabel.c_str(), ImGuiComboFlags_HeightLargest)) {
            for (int i = 0; i < 4; ++i)
                if (ImGui::Selectable(counts[i], i == players)) m_playPlayers = static_cast<u32>(i + 1);
            ImGui::Separator();
            ImGui::BeginDisabled(m_playPlayers == 1);
            checkbox(tr("Bots in player windows"), &m_playClientBots);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(m_playPlayers != 1);
            if (checkbox(tr("Start at the first screen"), &m_prefs.playMenus)) savePreferences(m_prefs);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal | ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("%s", tr("Solo play of a game with menus starts at its title and menus, like the game's exe"));
            commandMenuItem("Play From Here");
            ImGui::Separator();
            checkbox(tr("Shadow check"), &m_shadowCheck);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
                ImGui::SetTooltip("%s", tr("Runs a second simulation with the same inputs during play and compares every tick.\n"
                                        "On a mismatch it stops and shows the first diverging tick and state fields (2x simulation CPU)"));
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
            ImGui::SetTooltip("%s", tr("With several players the editor hosts and opens more player windows (current scene and tuning, same PC)"));
        ImGui::PopStyleColor();
    } else {
        ImGui::PopStyleColor();
        drawPlayControls();
    }
    ImGui::EndMainMenuBar();
}

void Editor::drawStatusBar() {
    const ImGuiWindowFlags flags =
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_MenuBar;
    if (ImGui::BeginViewportSideBar("##StatusBar", ImGui::GetMainViewport(), ImGuiDir_Down, ImGui::GetFrameHeight(),
                                    flags)) {
        if (ImGui::BeginMenuBar()) {
            // Everything left of the fps counter is clipped before it: a long build status or hint in a narrow window ran under the number
            const char* fps = "0000 fps";
            const f32 fpsX = ImGui::GetWindowWidth() - ImGui::CalcTextSize(fps).x - 16.0f;
            ImGui::PushClipRect(ImGui::GetWindowPos(), ImVec2(ImGui::GetWindowPos().x + fpsX - ImGui::GetFontSize() * 0.5f, ImGui::GetWindowPos().y + ImGui::GetWindowHeight()), true);
            // Space between groups instead of divider characters
            const auto gap = [] { ImGui::Dummy(ImVec2(ImGui::GetFontSize() * 0.75f, 0.0f)); };
            // The open scene; clicking it while editing lists the project's scenes to switch to
            {
                const std::string name = m_scenePath.empty() ? tr("Untitled") : fileName(m_scenePath);
                ImGui::TextDisabled("%s", name.c_str());
                if (m_mode == Mode::Edit && !m_project.directory.empty()) {
                    if (ImGui::IsItemHovered()) {
                        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        ImGui::SetTooltip("%s", tr("Open another scene"));
                    }
                    if (ImGui::IsItemClicked()) ImGui::OpenPopup("##sceneSwitch");
                    if (ImGui::BeginPopup("##sceneSwitch")) {
                        const std::string folder = m_project.directory + MEALKIT_SEP "assets" MEALKIT_SEP "scenes";
                        for (const std::string& f : listFiles(folder, ".scene"))
                            if (ImGui::Selectable(f.c_str(), f == name) && f != name) openSceneFile(folder + MEALKIT_SEP + f);
                        ImGui::EndPopup();
                    }
                }
                gap();
            }
            ImGui::TextDisabled(tr("%zu objects"), m_scene.entities.size());
            gap();
            collectProgress();
            if (drawProgressSummary()) {
                gap();
            } else if (!m_gameStatus.empty()) {
                if (m_gameLoaded) ImGui::TextDisabled("%s", m_gameStatus.c_str());
                else ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.45f, 1.0f), "%s", m_gameStatus.c_str());
                gap();
            }
            drawUnsavedStatus();
            if (m_mode == Mode::Play) ImGui::TextUnformatted(m_playStatus.c_str());
            else if (!shownHint().empty()) ImGui::TextDisabled("%s", shownHint().c_str()); // hovered item's tooltip, first line
            else if (m_sceneHovered) // only when it applies; messages show as notices over the viewport (drawNotices)
                ImGui::TextDisabled(
                    "%s", tr("Camera: right drag + WASD/QE, wheel for speed | Select: click | Hold Ctrl on gizmo: snap"));
            ImGui::PopClipRect();
            // Bell: messages that already left the viewport, newest first (the number is the ones not looked at yet)
            {
                const size_t unread = m_noticeHistory.size() - std::min(m_noticeRead, m_noticeHistory.size());
                const std::string label = unread ? std::string(icon::kFlag) + " " + std::to_string(unread) : std::string(icon::kFlag);
                ImGui::SetCursorPosX(fpsX - ImGui::CalcTextSize(label.c_str()).x - ImGui::GetFontSize() * 1.5f);
                ImGui::TextColored(unread ? ImVec4(0.95f, 0.80f, 0.35f, 1.0f) : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled), "%s", label.c_str());
                if (ImGui::IsItemHovered()) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    ImGui::SetTooltip("%s", tr("Earlier messages"));
                }
                if (ImGui::IsItemClicked()) {
                    ImGui::OpenPopup("##noticeHistory");
                    m_noticeRead = m_noticeHistory.size();
                }
                if (ImGui::BeginPopup("##noticeHistory")) {
                    if (m_noticeHistory.empty()) ImGui::TextDisabled("%s", tr("No messages"));
                    for (size_t i = m_noticeHistory.size(); i-- > 0;) ImGui::TextUnformatted(m_noticeHistory[i].c_str());
                    ImGui::EndPopup();
                }
            }
            ImGui::SetCursorPosX(fpsX);
            // Red when over budget; clicking opens the [Performance] window
            const ImVec4 fpsColor = m_perfPanel.overBudget() ? color::kDanger
                                                             : ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled);
            ImGui::TextColored(fpsColor, "%.0f fps", m_perf.sample().fps);
            if (ImGui::IsItemClicked()) openDebugPage(DebugPage::Performance);
            ImGui::EndMenuBar();
        }
    }
    ImGui::End();
}

void Editor::setStatus(const std::string& text, bool failed, NoticeOpen open) {
    m_noticeHistory.push_back(text);
    if (m_noticeHistory.size() > 30) {
        m_noticeHistory.erase(m_noticeHistory.begin());
        if (m_noticeRead > 0) --m_noticeRead;
    }
    // A failure's notice opens where to read more
    std::function<void()> action;
    if (failed && open != NoticeOpen::None)
        action = [this, open] {
            if (open == NoticeOpen::BuildLog) showBuildOutput();
            else openDebugPage(DebugPage::Log);
        };
    m_notices.add(text, failed, std::move(action));
}

static std::string clockText(f64 seconds) {
    const int total = static_cast<int>(seconds);
    char text[24];
    std::snprintf(text, sizeof(text), "%d:%02d", total / 60, total % 60);
    return text;
}

// Long tasks in one list. The build has its own clock and step counter; the others are shown with the time since they were first seen
void Editor::collectProgress() {
    m_progress.clear();
    if (m_buildPanel.running()) {
        ProgressTask task;
        task.name = m_buildPanel.title();
        task.step = m_buildPanel.step();
        task.steps = m_buildPanel.steps();
        task.started = m_buildPanel.startTime();
        task.cancelable = true;
        task.hasOutput = true;
        m_progress.push_back(std::move(task));
    }
    const auto other = [&](bool running, const std::string& name) {
        if (!running) return;
        f64 started = m_time;
        for (const auto& [seen, time] : m_taskSeen)
            if (seen == name) started = time;
        ProgressTask task;
        task.name = name;
        task.started = started;
        m_progress.push_back(std::move(task));
    };
    other(m_testsPanel.running(), tr("Tests"));
    other(m_balancePanel.running(), tr("Balance"));
    other(m_modulesPanel.busy(), m_modulesPanel.label().empty() ? std::string(tr("Modules")) : m_modulesPanel.label());
    std::vector<std::pair<std::string, f64>> seen;
    for (const ProgressTask& task : m_progress) seen.emplace_back(task.name, task.started);
    m_taskSeen = std::move(seen);
}

// Status bar: "Game code build 47/212 0:31" (several: "3 tasks"); a click lists them with progress bar, [Cancel] and [Output]
bool Editor::drawProgressSummary() {
    if (m_progress.empty()) return false;
    const ProgressTask& first = m_progress.front();
    std::string text = m_progress.size() > 1 ? trf("%zu tasks", m_progress.size()) : first.name;
    if (m_progress.size() == 1 && first.steps > 0) text += "  " + std::to_string(first.step) + "/" + std::to_string(first.steps);
    if (m_progress.size() == 1) text += "  " + clockText(m_time - first.started);
    ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.35f, 1.0f), "%s", text.c_str());
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (ImGui::IsItemClicked()) ImGui::OpenPopup("##progress");
    if (ImGui::BeginPopup("##progress")) {
        for (size_t i = 0; i < m_progress.size(); ++i) {
            const ProgressTask& task = m_progress[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::TextUnformatted(task.name.c_str());
            ImGui::SameLine();
            ImGui::TextDisabled("%s", clockText(m_time - task.started).c_str());
            const f32 fraction = task.steps > 0 ? static_cast<f32>(task.step) / static_cast<f32>(task.steps) : -static_cast<f32>(m_time);
            ImGui::ProgressBar(fraction, ImVec2(ImGui::GetFontSize() * 14.0f, 0.0f), task.steps > 0 ? (std::to_string(task.step) + "/" + std::to_string(task.steps)).c_str() : "");
            if (task.hasOutput) {
                ImGui::SameLine();
                if (iconButton(icon::kLog, tr("Show output"))) {
                    showBuildOutput();
                    ImGui::CloseCurrentPopup();
                }
            }
            if (task.cancelable) {
                ImGui::SameLine();
                if (iconButton(icon::kClose, tr("Cancel"))) m_buildPanel.cancel();
            }
            ImGui::PopID();
        }
        ImGui::EndPopup();
    }
    return true;
}

// Notification at the bottom right of the viewport: success disappears after 4 seconds, failure stays until closed. Shows progress while building
void Editor::drawNotices() {
    std::function<void()> progress;
    if (m_buildPanel.running())
        progress = [this] {
            mkkit::spinner();
            ImGui::SameLine();
            m_buildPanel.drawStatus(m_time);
        };
    m_notices.drawToast(ImVec2(m_viewport.x + m_viewport.width - 12.0f, m_viewport.y + m_viewport.height - 12.0f), true, progress);
}

} // namespace mealkit::editor
