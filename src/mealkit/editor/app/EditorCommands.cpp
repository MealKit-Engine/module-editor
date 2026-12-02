// Editor command table and command palette (Ctrl+P). Menus, shortcuts, palette, and F1 help all use this one table.
#include "mealkit/editor/app/Editor.h"
#include "mealkit/editor/builds/SharedBuild.h"
#include "mealkit/editor/app/EditorColors.h"
#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/FuzzyMatch.h"
#include "mealkit/editor/ImGuiLayer.h"

#include "mealkit/core/Log.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/platform/Paths.h"

#include <imgui.h>
#include <mkkit/Strings.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <functional>

namespace mealkit::editor {
namespace {

std::string shortcutsPath() { return editorUserDirectory() + MEALKIT_SEP "editor_shortcuts.txt"; }

} // namespace

void Editor::buildCommands() {
    const auto editing = [this] { return m_mode == Mode::Edit; };
    const auto canBuild = [this] { return !m_project.directory.empty() && !m_buildPanel.running(); };
    const auto always = [] { return true; };
    m_commands.translate = &tr;
    m_commands.onQueued = [](const std::string& name, bool ran) {
        if (ran) MEALKIT_INFO("--command %s", name.c_str());
        else MEALKIT_WARN("--command %s: unknown or not available now", name.c_str());
    };
    m_commands.onWarning = [](const std::string& message) { MEALKIT_WARN("%s", message.c_str()); };
    m_commands.set({
        {"Open...", ImGuiMod_Ctrl | ImGuiKey_O, 0, editing, [this] { openSceneDialog(); }},
        {"Save", ImGuiMod_Ctrl | ImGuiKey_S, 0, editing, [this] { saveAll(); }},
        {"Scenes", 0, 0, always, [this] { m_sceneListOpen = !m_sceneListOpen; }},
        {"Open Replay...", 0, 0, [this] { return m_mode == Mode::Edit && m_gameLoaded; },
         [this] { openReplayDialog(); }},
        {"Settings...", 0, 0, always, [this] { m_settingsOpen = !m_settingsOpen; }},
        {"Project Settings...", 0, 0, [this] { return m_mode == Mode::Edit && !m_project.directory.empty(); },
         [this] { openSettingsPage(SettingsPage::Project); }},
        {"Modules", 0, 0, [this] { return !m_project.directory.empty(); }, [this] { m_modulesOpen = !m_modulesOpen; }},
        {"Undo", ImGuiMod_Ctrl | ImGuiKey_Z, 0, [this] { return m_dataFocused && dataCanStep(true); }, [this] { dataStep(true); }},
        {"Redo", ImGuiMod_Ctrl | ImGuiKey_Y, ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z, [this] { return m_dataFocused && dataCanStep(false); },
         [this] { dataStep(false); }},
        {"Play From Here", ImGuiMod_Shift | ImGuiKey_F5, 0,
         [this] { return m_mode == Mode::Edit && m_gameLoaded && m_playPlayers == 1; }, [this] {
             m_playFromHere = true;
             m_playRequest = true;
         }},
        {"Toggle Orthographic", ImGuiKey_Keypad5, 0, editing, [this] { m_ortho = !m_ortho; }},
        {"Play", ImGuiKey_F5, 0, [this] { return m_mode == Mode::Edit && m_gameLoaded; },
         [this] {
             m_playFromHere = false;
             m_playRequest = true;
         }},
        {"Preferences...", 0, 0, always, [this] { openSettingsPage(SettingsPage::Preferences); }},
        {"Keyboard Shortcuts", ImGuiKey_F1, 0, always, [this] { openSettingsPage(SettingsPage::Shortcuts); }},
        {"Command Palette", ImGuiMod_Ctrl | ImGuiKey_P, 0, always, [this] { m_palette.open(); }},
        {"Data", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_4, 0, always, [this] { m_dataOpen = !m_dataOpen; }},
        {"Problems", 0, 0, always, [this] {
             openDebugPage(DebugPage::Log);
             m_problemsShown = true;
         }},
        {"Tests", 0, 0, always, [this] { toggleDebugPage(DebugPage::Tests); }},
        {"Balance", 0, 0, always, [this] { toggleDebugPage(DebugPage::Balance); }},
        {"Run Bot Matches", 0, 0, always, [this] {
             openDebugPage(DebugPage::Balance);
             m_balancePanel.run(m_project);
         }},
        {"Run All Tests", 0, 0, always, [this] {
             openDebugPage(DebugPage::Tests);
             m_testsPanel.runAll(m_project);
         }},
        {"Tuning", 0, 0, always, [this] { toggleDataPage(DataPage::Tuning, 0); }},
        {"Tables", ImGuiMod_Ctrl | ImGuiKey_T, 0, always, [this] { toggleDataPage(DataPage::Table, 0); }},
        {"Sounds", 0, 0, [this] { return m_audio != nullptr; }, [this] { toggleDataPage(DataPage::Sounds, 0); }},
        {"Feedback", 0, 0, always, [this] { toggleDataPage(DataPage::Feedback, 0); }},
        {"Previews", 0, 0, always, [this] { m_previewOpen = !m_previewOpen; }},
        {"UI", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_2, 0, always, [this] { if (m_uiWorkspaceOpen && m_uiPanelOpen) m_uiWorkspaceOpen = false; else openUiPanel(); }},
        {"Look Dev", 0, 0, always, [this] { openPreviewPage(PreviewPage::LookDev); }},
        {"Preview Cutscene", 0, 0, always, [this] { openPreviewPage(PreviewPage::Cutscene); }},
        {"Effects", 0, 0, always, [this] { toggleDataPage(DataPage::Effects, 0); }},
        {"Reset Layout", 0, 0, always, [this] { m_layoutReset = true; }},
        {"Maximize Viewport", 0, 0, [this] { return m_sceneOpen; }, [this] { m_sceneMaximized = !m_sceneMaximized; }},
        {"Open MkUI", 0, 0, [this] { return !m_project.directory.empty(); }, [this] {
             if (!openInDesigner({})) setStatus(tr("MkUI is not installed (see [Settings] > Tools)"), true);
         }},
        {"Build Game Code (Hot Reload)", ImGuiMod_Ctrl | ImGuiKey_R, 0,
         [this, canBuild] { return canBuild() && m_mode == Mode::Edit; }, [this] { startBuild(BuildKind::GameCode); }},
        {"Publish Game Code", 0, 0, canBuild, [this] {
             std::string error;
             if (publishSharedBuild(m_project, error)) setStatus(tr("Game code published to the shared folder"));
             else setStatus(error, true);
         }},
        {"Get Latest Game Code", 0, 0, [this] { return m_mode == Mode::Edit && !m_project.directory.empty(); }, [this] {
             std::string error;
             if (fetchSharedBuild(m_project, &error)) setStatus(tr("Got new game code from the shared folder"));
             else if (!error.empty()) setStatus(error, true);
             else setStatus(tr("Game code is up to date"));
         }},
        // The active build profile (Export when the project has none). Ctrl+B, Ctrl+Shift+B as in Unity's Build Profiles
        {"Build Active Profile", ImGuiMod_Ctrl | ImGuiKey_B, 0, [this, canBuild] { return canBuild() && m_mode == Mode::Edit; },
         [this] { startBuild(BuildKind::Profile); }},
        {"Build and Run", ImGuiMod_Ctrl | ImGuiKey_F5, 0, [this, canBuild] { return canBuild() && m_mode == Mode::Edit; },
         [this] { startBuild(BuildKind::Profile, true); }},
        {"Cancel Build", ImGuiMod_Ctrl | ImGuiKey_Pause, 0, [this] { return m_buildPanel.running(); }, [this] { m_buildPanel.cancel(); }},
        {"Build Profiles...", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_B, 0, [this] { return !m_project.directory.empty(); }, [this] { m_buildSettingsOpen = !m_buildSettingsOpen; }},
        {"Open Release Folder", 0, 0, [this] { return directoryExists(m_project.exportDirectory()); },
         [this] { openInExplorer(m_project.exportDirectory()); }},
        {"Open Project Folder", 0, 0, [this] { return !m_project.directory.empty(); },
         [this] { openInExplorer(m_project.directory); }},
        {"Console", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_5, 0, always, [this] { m_consoleOpen = !m_consoleOpen; if (m_consoleOpen) m_consoleFront = 3; }},
        {"Build Output", 0, 0, always, [this] { m_buildOutputOpen = !m_buildOutputOpen; if (m_buildOutputOpen) m_buildOutputFront = 3; }},
        {"Profiler", 0, 0, always, [this] { m_profilerOpen = !m_profilerOpen; if (m_profilerOpen) m_profilerFront = 3; }},
        {"Simulation State", 0, 0, [this] { return projectHas("sim"); }, [this] { m_simStateOpen = !m_simStateOpen; if (m_simStateOpen) m_simStateFront = 3; }},
        {"Assets", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_3, 0, always, [this] { m_assetsOpen = !m_assetsOpen; }},
        {"Viewport", ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_1, 0, editing, [this] { m_sceneOpen = !m_sceneOpen; }},
        {"Memory", 0, 0, always, [this] { toggleDebugPage(DebugPage::Memory); }},
        {"Sound Monitor", 0, 0, [this] { return m_audio != nullptr; }, [this] { toggleDebugPage(DebugPage::Sound); }},
    });
    // Headings of the shortcuts list, in menu order; a command not named here is a window or page
    const auto section = [this](const char* heading, std::initializer_list<const char*> names) {
        for (const char* name : names)
            if (mkkit::Command* c = m_commands.find(name)) c->section = heading;
    };
    section("File", {"Open...", "Save", "Open Replay...", "Settings...", "Project Settings...", "Preferences...", "Open Project Folder",
                     "Open Release Folder"});
    section("Edit", {"Undo", "Redo", "Command Palette", "Keyboard Shortcuts"});
    section("Play", {"Play", "Play From Here", "Toggle Orthographic", "Maximize Viewport"});
    section("Build", {"Build Game Code (Hot Reload)", "Publish Game Code", "Get Latest Game Code", "Build Active Profile", "Build and Run",
                      "Cancel Build", "Build Profiles...", "Run All Tests", "Run Bot Matches"});
    for (const char* name : {"Undo", "Redo"}) m_commands.find(name)->flags = mkkit::kRepeat;
    m_commands.find("Command Palette")->flags = mkkit::kNotInPalette;
    tagCommandModules();
    m_commands.loadShortcuts(shortcutsPath(),
                             "# MealKit editor shortcuts: <command> = <keys>, empty = no shortcut. Edited in [Settings] > Keyboard Shortcuts");
    m_palette.onRecent = [this] {
        if (m_project.directory.empty()) return;
        std::string text;
        for (const std::string& line : m_palette.recent()) text += line + "\n";
        createDirectories(m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor");
        writeTextFile(m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor" MEALKIT_SEP "palette_recent.txt", text);
    };
}

// Menu item: name, shortcut, and enabled state come from the command table. Checkmark if selected is given
void Editor::commandMenuItem(const char* name, const bool* selected, const char* glyph) {
    MEALKIT_ASSERT(m_commands.find(name)); // names used in menus must be in the command table
    m_commands.menuItem(name, selected && *selected, glyph);
}

void Editor::runShortcuts() {
    const bool ran = m_commands.runShortcuts(m_looking);
    // While a key is being picked for a command, pressing it must not move the camera or deselect either
    if (ran || ImGui::GetIO().WantTextInput || m_looking || m_commands.recording()) return;
    handleBookmarks();
    if (m_mode == Mode::Edit && mkkit::cancelPressed()) {
        m_selected = 0;
        m_multi.clear();
    }
}

// F1 / [Settings] > Keyboard Shortcuts: every command with a key, or that can have one
void Editor::drawShortcutHelp() {
    mkkit::ShortcutList list;
    list.sections = {"File", "Edit", "Play", "Build", "Window"};
    list.row = [](const char* label, const char* tooltip) { return propertyRow(label, tooltip); };
    list.fixedTitle = mkkit::trn("Viewport (fixed)"); // viewport keys that can't be changed
    list.fixed = {{"Fly the camera", "Right drag + WASD/QE"}, {"Pan the camera", "Middle drag"},
                  {"Orbit the camera", "Alt + left drag"},     {"Go to camera bookmark", "1 - 9"},
                  {"Save camera bookmark", "Ctrl + 1 - 9"},    {"Camera speed", "Wheel while flying"},
                  {"Snap while dragging a gizmo", "Ctrl"},     {"Deselect", "Esc"},
                  {"Stop playing", "F5"}};
    mkkit::drawShortcutList(m_commands, list);
}

// Ctrl+P: find commands, objects, scenes, tools, assets, table rows and tuning values by name (Korean/English, gaps and Korean initial consonants allowed)
void Editor::drawCommandPalette() {
    m_palette.draw(m_commands, tr("Type a command, object or scene"), [this](const char* q, const mkkit::Palette::Add& add) {
        if (ImGui::IsWindowAppearing()) m_paletteAssets = allAssetFiles();
        if (m_mode == Mode::Edit) {
            const std::string sceneDir = m_project.directory.empty() ? std::string() : m_project.directory + MEALKIT_SEP "assets" MEALKIT_SEP "scenes";
            if (!sceneDir.empty())
                for (const std::string& f : listFiles(sceneDir, ".scene")) {
                    const std::string path = sceneDir + MEALKIT_SEP + f;
                    add(f, tr("Scene"), [this, path] { openSceneFile(path); }, fuzzyScore(f, q));
                }
        }
        for (const ToolInfo& t : m_tools)
            if (t.problem == ToolInfo::Problem::None) add(t.name, tr("Tools"), [this, &t] { launchTool(t, m_project.directory); }, fuzzyScore(t.name, q));
        if (!q[0]) return; // long lists only once something is typed
        for (const std::string& file : m_paletteAssets)
            add(file, tr("Asset"), [this, file] { revealAsset(file); }, fuzzyScore(file, q));
        for (int d = 0; m_tables && d < m_tables->docCount(); ++d) {
            const std::vector<std::string>& ids = m_tables->docIds(d);
            for (int r = 0; r < static_cast<int>(ids.size()); ++r)
                add(ids[static_cast<size_t>(r)], m_tables->docName(d), [this, d, r] {
                    openDataPage(DataPage::Table, d);
                    m_tables->selectRow(d, r);
                }, fuzzyScore(ids[static_cast<size_t>(r)], q));
        }
        if (const reflect::TypeInfo* tuning = m_tuningPanel.tuning().type)
            for (const reflect::FieldInfo& f : tuning->fields) {
                const std::string name = trData(splitFieldLabel(f.label).name.c_str());
                add(name, tr("Tuning"), [this] { openDataPage(DataPage::Tuning, 0); }, std::max(fuzzyScore(name, q), fuzzyScore(f.name, q)));
            }
    });
}

} // namespace mealkit::editor
