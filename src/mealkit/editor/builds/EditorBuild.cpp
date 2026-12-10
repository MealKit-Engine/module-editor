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

// Opening a project and building it: game code, engine checks, build windows
namespace mealkit::editor {

// ---------------------------------------------------------------- Project builds

void Editor::setProject(const ProjectInfo& project) {
    m_project = project;
    // Field right-click "Find in Code": the game's headers first, then the engine's (engine types in the inspector)
    setFindInCode([this](const char* typeName, const char* fieldName) {
        FileLine at;
        if (findFieldDeclaration({m_project.directory, m_engineDirectory}, typeName, fieldName, &at)) openInCodeEditor(m_buildPanel.codeEditor(), at.file, at.line);
        else setStatus(trf("Couldn't find where %s.%s is declared", typeName, fieldName), true);
    });
    readProjectModules();
    loadViewState(); // the scene opens before the project
    // 2D project still on a 3D view (first open, or a view saved before view2d was set): face the XY plane around the origin
    if (m_project.settings.view2d && (!m_ortho || m_cameraPitch != 0.0f || m_cameraYaw != 0.0f)) {
        m_ortho = true;
        m_cameraYaw = 0.0f;
        m_cameraPitch = 0.0f;
        m_orthoHalfHeight = 8.0f;
        m_cameraPos = {0.0f, 3.0f, -20.0f};
    }
    loadRecentScenes();
    if (!m_scenePath.empty()) rememberRecentScene(m_scenePath);
    { // recent palette items, per project
        std::string text;
        m_palette.recent().clear();
        if (readTextFile(project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor" MEALKIT_SEP "palette_recent.txt", text)) {
            size_t start = 0;
            for (size_t end = text.find('\n'); end != std::string::npos; start = end + 1, end = text.find('\n', start))
                if (end > start) m_palette.recent().push_back(text.substr(start, end - start));
        }
    }
    // Window layout per project (build\editor\layout.ini). A project opened for the first time gets the default layout.
    // Automated runs (--frames, captures) always start from the default layout and save none, so they never change the user's
    if (m_automated) {
        ImGui::GetIO().IniFilename = nullptr;
        m_layoutReset = true;
    } else if (m_prefs.projectLayout && !project.directory.empty()) {
        const std::string folder = project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor";
        createDirectories(folder);
        if (!m_imgui.setIniPath(folder + MEALKIT_SEP "layout.ini")) m_layoutReset = true;
        m_panelStatePath = folder + MEALKIT_SEP "panels.txt";
        loadPanelState();
    }
    if (m_tables) m_tables->setProjectDirectory(project.directory);
    m_tuningPanel.setProjectDirectory(project.directory);
    if (m_feedbackPanel) m_feedbackPanel->setProjectDirectory(project.directory);
    m_textEditor.closeAll();
    setupTextEditor();
    if (m_uiPanel) {
        m_uiPanel->setOpen([this](const std::string& file) { return openInDesigner(file); });
        m_uiPanel->refresh();
    }
    applyRenderStyle(project.settings);
    live::ServerConfig lc;
    lc.kind = "editor";
    lc.projectDir = project.directory;
    lc.projectName = project.name();
    lc.port = live::kEditorPort;
    m_live.start(lc);
    m_live.addTopic("stats"); // performance numbers in the editor status bar (game::FrameStats::json)
    audio::addLiveService(m_live, [this] { return m_audio; }); // MkAudio: playback in the editor, reload, status
    if (m_uiPanel) m_uiPanel->addLiveService(m_live, [this] { return m_gameUi; }); // MkUI Designer: the play session's screens and view-model values
    addSceneLink(); // MkRender: play/stop/look through the saved scene
    addAgentLink(); // MCP bridge: read state and run the game (read + run only)
    m_tools = findTools(m_toolPaths);
    m_installableTools = notInstalledTools(m_tools);
    m_projectPanel.revert(project);
    // Don't ask for the engine repo itself (no engine)
    const game::ProjectSettings& s = project.settings;
    m_upgradeOffer = !s.engine.empty() && s.engineVersion != kEngineVersion;
    if (m_upgradeOffer)
        MEALKIT_WARN("Project template is from engine %s, this engine is %s - tools\\upgrade_project.ps1 can update it",
                     s.engineVersion.empty() ? "(unknown)" : s.engineVersion.c_str(), kEngineVersion);
    startLayoutCheck();
    startEngineCheck();
}

// Is this editor's own engine build out of date (engine sources changed after its last build)? Asked when a project opens. If it is,
// a game code build would first relink the mealkit.dll this process holds and fail, so game code builds go to the restart prompt instead.
// Compared with the build folder's .ninja_log, which every engine build rewrites (CMake's glob check runs each time), so a rebuild clears it
// even when nothing had to relink. A ninja dry run can't tell: with CONFIGURE_DEPENDS globs it always plans a CMake rerun.
void Editor::startEngineCheck() {
    m_engineStale = false;
    if (m_engineDirectory.empty() || fileExists(m_engineDirectory + MEALKIT_SEP "INSTALLED") || !hasCompiler()) return;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path engine = fs::path(std::u8string(m_engineDirectory.begin(), m_engineDirectory.end()));
    const std::string tree = buildTreeDirectory(m_engineDirectory, editorBuildName());
    const fs::path log = fs::path(std::u8string(tree.begin(), tree.end())) / ".ninja_log";
    if (!fs::exists(log, ec)) return;
    const fs::file_time_type built = fs::last_write_time(log, ec);
    if (ec) return;
    fs::path newest;
    auto consider = [&](const fs::path& p) {
        const fs::file_time_type t = fs::last_write_time(p, ec);
        if (!ec && t > built && newest.empty()) newest = p;
    };
    for (const char* file : {"VERSION", "modules.lock", "CMakeLists.txt"}) consider(engine / file);
    for (const char* folder : {"engine", "modules", "cmake"}) {
        // follow_directory_symlink: a module linked to its checkout (module.ps1 engine local on) is a link on Linux
        constexpr auto options = fs::directory_options::skip_permission_denied | fs::directory_options::follow_directory_symlink;
        for (fs::recursive_directory_iterator it(engine / folder, options, ec), end;
             !ec && it != end && newest.empty(); it.increment(ec)) {
            const fs::path name = it->path().filename();
            if (it->is_directory(ec)) {
                if (name == ".git" || name == "build" || name == "tests") it.disable_recursion_pending();
                continue;
            }
            const fs::path ext = it->path().extension();
            if (ext == ".h" || ext == ".hpp" || ext == ".cpp" || ext == ".inl" || ext == ".hlsl" || ext == ".hlsli" || ext == ".cmake" ||
                name == "CMakeLists.txt" || name == "module.txt")
                consider(it->path());
        }
        ec.clear();
    }
    if (newest.empty()) return;
    const std::u8string changed = newest.u8string();
    MEALKIT_WARN("The engine changed since its editor build (%s): a game code build needs the engine rebuilt first",
                 std::string(changed.begin(), changed.end()).c_str());
    m_engineStale = true;
    m_gameStatus = tr("The engine changed: restart the editor to rebuild it");
    m_engineRestartPrompt = true;
}

// Folder layout check (docs/CODING_MODEL.md "Project folder layout"): the rules live in one place, the engine's mealkit_layoutcheck
// (engine/tools/LayoutCheck.cpp, built next to this editor in <build>/tools), and give the same result as check.ps1/Export. No PowerShell needed
void Editor::startLayoutCheck() {
    if (m_engineDirectory.empty() || m_project.directory.empty() || m_layoutCheck.running()) return;
    const std::string exe = parentDirectory(executableDirectory()) + MEALKIT_SEP "tools" MEALKIT_SEP "mealkit_layoutcheck" + exeSuffix();
    if (!fileExists(exe)) {
        MEALKIT_WARN("Layout check skipped: %s is missing (rebuild the engine)", exe.c_str());
        return;
    }
    m_layoutOutput.clear();
    m_layoutCheck.start("\"" + exe + "\" --engine \"" + m_engineDirectory + "\" --project \"" + m_project.directory + "\"",
                        m_project.directory);
}

void Editor::pollLayoutCheck() {
    if (!m_layoutCheck.running()) return;
    if (m_layoutCheck.poll(m_layoutOutput)) return;
    std::string problems;
    u32 errors = 0, warnings = 0;
    size_t start = 0;
    while (start < m_layoutOutput.size()) {
        size_t end = m_layoutOutput.find('\n', start);
        if (end == std::string::npos) end = m_layoutOutput.size();
        const std::string line = m_layoutOutput.substr(start, end - start);
        start = end + 1;
        const bool error = line.rfind("error:", 0) == 0, warning = line.rfind("warning:", 0) == 0;
        if (!error && !warning) continue;
        errors += error ? 1u : 0u;
        warnings += warning ? 1u : 0u;
        if (error) MEALKIT_ERROR("Layout %s", line.c_str());
        else MEALKIT_WARN("Layout %s", line.c_str());
        problems += line + "\n";
    }
    if (errors)
        showMessage(trf("The project folder layout has %u problem(s). Release builds fail until they are fixed:\n\n%s",
                        static_cast<unsigned>(errors), problems.c_str()));
    else if (warnings)
        setStatus(trf("Project layout: %u warning(s) - see the log (tools\\upgrade_project.ps1 creates missing folders)",
                      static_cast<unsigned>(warnings)));
}

void Editor::setGameCodeStatus(bool loaded, const std::string& text) {
    if (loaded && m_gameLoaded && text != m_gameStatus) setStatus(text); // hot reload
    m_gameLoaded = loaded;
    m_gameStatus = text;
}

bool Editor::takeGameCodeBuilt() {
    const bool built = m_gameCodeBuilt;
    m_gameCodeBuilt = false;
    return built;
}

bool Editor::takeGameCodeBuildFailed() {
    const bool failed = m_gameCodeFailed;
    m_gameCodeFailed = false;
    return failed;
}

// Shipping copies assets and mealkit.project from disk, so unsaved scenes/project settings are saved first
void Editor::startBuild(BuildKind kind, bool run) {
    if (m_buildPanel.running() || m_project.directory.empty()) return;
    if (kind != BuildKind::Upgrade && !hasCompiler()) {
        setStatus(tr("This PC has no C++ compiler: building is for programmers. Use Get Latest Game Code."), true);
        return;
    }
    if ((kind == BuildKind::Export || kind == BuildKind::Profile) && m_projectPanel.dirty() && !m_projectPanel.save(m_project)) return;
    if (kind == BuildKind::GameCode && m_engineStale) { // it would relink the engine this editor holds (startEngineCheck)
        m_engineRestartPrompt = true;
        return;
    }
    if (m_buildPanel.start(kind, m_project, m_engineDirectory, m_time, run) && kind == BuildKind::GameCode) m_staleTimer = 1.5;
}

// Are the project's sources newer than the built game DLL? (checked every 2 s; only source/ and modules/ are looked at)
void Editor::updateCodeStale(f64 dt) {
    m_staleTimer += dt;
    if (m_staleTimer < 2.0 || m_project.directory.empty() || m_buildPanel.running()) return;
    m_staleTimer = 0.0;
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dll = fs::path(m_project.gameDllPath());
    const fs::file_time_type built = fs::exists(dll, ec) ? fs::last_write_time(dll, ec) : fs::file_time_type::min();
    bool stale = false;
    for (const char* folder : {"source", "modules"}) {
        const fs::path root = fs::path(m_project.directory) / folder;
        if (!fs::is_directory(root, ec)) continue;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end && !stale; it.increment(ec)) {
            if (!it->is_regular_file(ec)) continue;
            const std::string ext = it->path().extension().string();
            if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".inl") continue;
            stale = fs::last_write_time(it->path(), ec) > built;
        }
    }
    m_codeStale = stale;
}

void Editor::pollBuild() {
    if (!m_buildPanel.poll(m_project, m_time)) return;
    const BuildKind kind = m_buildPanel.kind();
    if (m_buildPanel.cancelled()) return;
    if (kind == BuildKind::GameCode) m_codeBuildFailed = !m_buildPanel.succeeded();
    if (!m_buildPanel.succeeded()) {
        if (m_buildPanel.engineBuildFailed()) m_engineRestartPrompt = true; // the engine changed under this editor
        if (kind == BuildKind::GameCode) {
            m_gameCodeFailed = true;
            if (!m_gameLoaded) m_gameStatus = tr("Game code build failed - fix it and press Ctrl+R");
        }
    } else if (kind == BuildKind::Upgrade) {
        // The upgrade tool changed mealkit.project's engine/engineVersion: reread only the values the tool manages
        ProjectInfo upgraded;
        if (loadProject(m_project.directory, upgraded)) {
            m_project.settings.engine = upgraded.settings.engine;
            m_project.settings.engineVersion = upgraded.settings.engineVersion;
            m_projectPanel.setToolValues(upgraded.settings);
        }
        MEALKIT_INFO("Project upgraded to engine %s", kEngineVersion);
        startBuild(BuildKind::GameCode); // templates (CMakeLists etc.) changed, so rebuild
    } else if (kind == BuildKind::GameCode) {
        m_gameCodeBuilt = true;
    }
}

// The engine changed while this editor runs: its mealkit.dll is in use, so the build can't relink it. Offer to close, rebuild and reopen
void Editor::drawEngineRestartPrompt() {
    // Stays asked until a button answers it: another modal (the project upgrade offer) may be up, and a popup opened during the
    // first frames is closed again by the startup window focus changes
    if (m_engineRestartPrompt && !ImGui::GetTopMostPopupModal()) ImGui::OpenPopup("##engineRestart");
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("##engineRestart", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) return;
    const f32 width = ImGui::GetFontSize() * 30.0f;
    selectableText("##changed", tr("The engine changed, but this editor is still using the old engine (mealkit.dll), so the engine can't be rebuilt while it is open."), width);
    ImGui::Spacing();
    selectableText("##restart", tr("Restart saves your changes, closes the editor, builds the engine in a console window and opens this project again. The game code is built when it opens."), width, true);
    ImGui::Spacing();
    if (ImGui::Button(tr("Save, Restart and Rebuild"))) {
        m_engineRestartPrompt = false;
        restartAndRebuild();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Later"))) {
        m_engineRestartPrompt = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

bool Editor::restartAndRebuild() {
    const std::string script = m_engineDirectory + MEALKIT_SEP "tools" MEALKIT_SEP "rebuild_editor.ps1";
    if (!fileExists(script)) {
        setStatus(tr("This engine has no tools\\rebuild_editor.ps1: close the editor and rebuild the engine's editor"), true);
        return false;
    }
    saveAll();
    const std::string args = "-NoProfile -ExecutionPolicy Bypass -File \"" + script + "\" -Project \"" + m_project.directory + "\" -WaitPid " +
                             std::to_string(processId());
    if (!launchDetached(powershellProgram(), args, m_engineDirectory)) {
        setStatus(tr("Could not start the engine rebuild"), true);
        return false;
    }
    MEALKIT_INFO("Restarting to rebuild the engine: %s", script.c_str());
    m_quit = true;
    return true;
}

// [Build Profiles] window: builds, and edits of the game's shipping settings (saved to mealkit.project like [Project Settings])
void Editor::drawBuildProfiles() {
    BuildWindowRequest request;
    if (!m_buildPanel.drawSettings(&m_buildSettingsOpen, m_mode == Mode::Edit, m_project, m_time, &request)) return;
    if (request.projectChanged) {
        if (m_projectPanel.dirty()) { // unsaved edits there would be overwritten by either save: ask for those first
            setStatus(tr("Save or revert [Project Settings] first"), true);
        } else {
            ProjectInfo next = m_project;
            next.settings = request.settings;
            if (game::saveProjectFile(next.filePath(), next)) {
                m_project = next;
                m_projectPanel.revert(m_project);
            } else {
                setStatus(trf("Could not save project settings: %s", next.filePath().c_str()), true);
            }
        }
    }
    if (request.openProjectSettings) openProjectSettings();
    if (request.build) startBuild(BuildKind::Profile, request.run);
}

void Editor::drawBuildLog() {
    if (m_buildPanel.takeOpenRequest()) showBuildOutput();
}

} // namespace mealkit::editor
