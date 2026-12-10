#pragma once

#include <mkkit/Commands.h>
#include <mkkit/Palette.h>
#include <mkkit/Status.h>

#include "mealkit/asset/Cutscene.h"
#include "mealkit/audio/Audio.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/render/ModelDraw.h" // asset::ModelCache + its drawing
#include "mealkit/camera/Brain.h"
#include "mealkit/core/Composition.h"
#include "mealkit/editor/builds/BuildPanel.h"
#include "mealkit/editor/panels/TestsPanel.h"
#include "mealkit/editor/panels/BalancePanel.h"
#include "mealkit/editor/panels/LogPanel.h"
#include "mealkit/editor/panels/PerfPanel.h"
#include "mealkit/editor/app/Preferences.h"
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Panel.h"
#include "mealkit/editor/project/Project.h"
#include "mealkit/editor/project/ModulesPanel.h"
#include "mealkit/editor/project/ProjectSettingsPanel.h"
#include "mealkit/editor/panels/TuningPanel.h"
#include "mealkit/editor/project/Tools.h"
#include "mealkit/editor/assets/TextEditorPanel.h"
#include "mealkit/game/FrameStats.h"
#include "mealkit/game/RenderStyle.h"
#include "mealkit/game/SimDebug.h"
#include "mealkit/platform/Image.h"
#include "mealkit/render/DrawList.h"
#include "mealkit/render/Renderer.h"
#include "mealkit/render/Sprites.h"
#include "mealkit/scene/Scene.h"

#include "mealkit/editor/assets/AssetThumbnails.h"

#include <functional>
#include <memory>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace mealkit {
class Window;
}

// Scene editing screen of the general-purpose editor (MealKitEditor).
// Handles scene editing (scene tree, inspector, gizmo, undo, save), switching to play mode, and project builds (game code, shipping).
// Contains no game logic: pressing play makes the app run scene() with the game DLL's GameInstance.
namespace mealkit::editor {

enum class Mode { Edit, Play };

// Path relative to root ('/' separated) if the file is inside the root folder, empty string if outside
std::string relativeTo(const std::string& root, const std::string& path);
enum class LayoutPreset { Edit, Play, LookDev, Build, Ui, Sound, Data }; // [Window] > [Layout]

class Editor {
public:
    bool init(Window& window, render::Renderer& renderer, const std::string& scenePath, asset::ModelCache& models);
    void shutdown();
    // Open project: [Build] menu, window title.
    void setProject(const ProjectInfo& project);
    void setEngineDirectory(const std::string& directory) { m_engineDirectory = directory; }
    // Token for the Penpot import server (before setProject, for automated tests. Random if empty)
    void setToolPaths(const std::vector<std::string>& folders) { m_toolPaths = folders; } // --tool-path
    // Same as pressing [Upgrade] (for automated tests)
    void requestUpgrade() {
        m_upgradeRequested = true;
        m_upgradeOffer = false;
    }
    const ProjectInfo& project() const { return m_project; }
    // Runs the project's build.bat in the background (ignored if already building).
    void startBuild(BuildKind kind, bool run = false); // run: start the built game when it succeeds (Build and Run)
    bool building() const { return m_buildPanel.running(); }
    // true once if the game code build finished successfully (the app reloads the DLL)
    bool takeGameCodeBuilt();
    bool takeGameCodeBuildFailed(); // true once if the game code build failed
    // Game DLL status: play button enablement and status bar text
    void setGameCodeStatus(bool loaded, const std::string& text);
    // Object kinds declared by the game DLL (reset to nullptr before unloading the DLL)
    void setGameTypes(const scene::TypeList* types) { m_gameTypes = types; }
    // Game tuning type (nullptr before unloading the DLL). Values being edited are kept as text and put back into the new type.
    void setTuningType(const reflect::TypeInfo* type) { m_tuningPanel.setTuningType(type); }
    // When play starts: writes unsaved tuning values to a temp file and returns the path (empty string if no type = default file)
    std::string writePlayTuning() { return m_tuningPanel.writePlayTuning(); }
    // true once if tuning changed (when playing solo, the app applies it to the game immediately)
    bool takeTuningChanged() { return m_tuningPanel.takeTuningChanged(); }
    const void* tuningData() const { return m_tuningPanel.tuning().data; }
    // View tuning (GameModule::viewTuningType, assets/view.tuning): edits show immediately in the running game (even with multiple players).
    void setViewTuningType(const reflect::TypeInfo* type) { m_tuningPanel.setViewTuningType(type); }
    reflect::View viewTuning() const { return m_tuningPanel.viewTuning(); }
    // Copy of view tuning read by join windows (written when multiplayer play starts, rewritten when values change)
    std::string writePlayViewTuning() { return m_tuningPanel.writePlayViewTuning(); }
    bool takeViewTuningChanged() { return m_tuningPanel.takeViewTuningChanged(); }
    static constexpr const char* kPlayViewTuningFile = TuningPanel::kPlayViewTuningFile;
    // Project settings type added by the game (GameModule::projectSettingsType, nullptr before unloading the DLL). Values are kept as text.
    void setProjectSettingsType(const reflect::TypeInfo* type) { m_projectPanel.setGameType(type); }
    // Opens the [Project Settings] window (for automated tests)
    void openProjectSettings() { openSettingsPage(SettingsPage::Project); m_settingsFrontFrames = 30; }
    // Systems of the game DLL (MEALKIT_SYSTEM) for the [Data] Composition page (nullptr before unloading the DLL)
    // Why a match would be refused its composition (empty: it wouldn't). Play doesn't start then.
    std::string compositionRefusal() {
        readComposition();
        return m_composition.errors.empty() ? std::string() : m_composition.errors.front();
    }
    void setSystems(const std::vector<systems::Info>* list) {
        m_systems = list;
        m_composition.dirty = true;
    }
    // Names for pick=list:<name> fields: "flow.when", "flow.run" (of the systems game.compose uses), "flow.from"
    std::vector<std::string> pickList(const std::string& name) const;
    void openComposition() { openDataPage(DataPage::Composition, 0); m_dataFrontFrames = 30; } // --composition (automated capture)
    // Definition data tables registered by the game ([Tables] panel, nullptr before unloading the DLL. Values are kept as text)
    void setTables(const reflect::TableList* tables) {
        m_tableList = tables;
        m_composition.dirty = true;
        if (m_tables) m_tables->setTables(tables);
    }
    // When play starts: saves edited tables (the game reads them from files when a match starts)
    void saveTablesForPlay();
    void openTables() { openDataPage(DataPage::Table, 0); m_dataFrontFrames = 30; } // for automated tests: also brought to the front
    void openTuning() { openDataPage(DataPage::Tuning, 0); m_dataFrontFrames = 30; }
    void revealAsset(const std::string& relative);
    void selectAssetForCapture(const std::string& relative) { revealAsset(relative); m_assetsFront = 30; } // --asset-select
    void openAssetForCapture(const std::string& relative); // --open-asset: as a double-click in [Assets]
    void openAssetGrid() { revealAsset("models/tree.glb"); m_assetThumb = 96.0f; m_assetsFront = 30; }
    Vec3 previewPoint() const { return m_cameraPos + cameraForward() * 10.0f; } // where previews play
    void setCompact() { m_prefs.compact = true; } // --compact, not saved
    // --input "move 500 300; down; wait 2; up; key ctrl+z; type abc; command Save; print": test input, one step per frame
    void setTestInput(const std::string& script);
    void openProblems() { openDebugPage(DebugPage::Log); m_consoleFront = 30; }
    void setEngineTables(const reflect::TableList& tables) {
        if (m_tables) m_tables->setEngineTables(tables);
    }
    // Sound ([Sound] panel preview/voice list). Created and passed by the editor (nullptr = none)
    void setAudio(audio::Engine* audio) { m_audio = audio; }
    void openSounds() { openDataPage(DataPage::Sounds, 0); } // for automated tests
    // Feedback ([Feedback] panel preview). nullptr = none
    void setFeedback(feedback::Player* player) { m_feedback = player; }
    void setEventType(const reflect::TypeInfo* type) {
        if (m_feedbackPanel) m_feedbackPanel->setEventType(type);
    }
    void openFeedback() { openDataPage(DataPage::Feedback, 0); } // for automated tests
    void setLayoutPreset(int index) { m_layoutPreset = static_cast<LayoutPreset>(index); m_layoutReset = true; }
    void openUiPanel() {
        m_uiWorkspaceOpen = true;
        m_uiFrontFrames = 30;
    }
    bool openInDesigner(const std::string& uiFile); // MkUI Designer with the project (and the screen "ui/x.ui"); false if not installed
    bool openSceneInMkRender(); // the open scene
    bool openInSceneTool(const std::string& sceneFile); // MkRender (the tool whose manifest opens .scene) with the project and a scene (relative to assets)
    bool hasSceneTool() const;
    void setGameUi(ui::System* gameUi) { m_gameUi = gameUi; } // PlaySession while playing, nullptr when it stops
    // Offscreen image for the [Lookdev] window: after the main screen 3D, before UI (only when the window is open)
    void renderLookdev(render::Renderer& renderer, f64 dt);
    void openLookdev() { openPreviewPage(PreviewPage::LookDev); } // --lookdev (automated capture)
    // Camera previews in the scene view (edit mode, Esc stops): look through the selected virtual camera / play a cutscene row
    void lookThrough(u32 cameraId) { m_lookThrough = cameraId; } // --look-through <id> (automated capture)
    void setLookdevModel(const std::string& model) { m_assetSelected = model; } // --lookdev-model: as if picked in [Assets]
    void setLookdevMaterial(i32 index) { // --lookdev-material: [Materials] page with this row selected
        if (m_lookdev) m_lookdev->selectMaterial(index);
    }
    // MkRender link (EditorLink.cpp): live service scene/ (state, play, stop, look)
    void addSceneLink();
    std::string linkScene(const std::string& file);
    live::Response handleSceneLink(const live::Request& req);
    // Agent link (AgentLink.cpp): live service agent/ (read state, tuning, log, perf; play, pause, step, capture). Read + run only
    void addAgentLink();
    live::Response handleAgentLink(const live::Request& req);
    bool previewCutscene(const std::string& name);            // --cutscene <name>, View > Preview Cutscene
    // Reflection probe baking: after the main screen 3D, before UI. Draws one cube face offscreen per frame and reads it in endFrame
    // Capture for color grading ([Environment] panel button): renders the scene view camera without the LUT to art/grading/<scene>.png, with a neutral LUT next to it.
    // Grade it in an external tool (DaVinci Resolve, Photoshop etc.), export as .cube, and put it under assets/lut/. After the main screen 3D, before UI
    // Simulation state during play ([State] panel). An empty View when play ends.
    void setStateView(reflect::View view) { m_stateView = view; }

    // Call every frame after pumpMessages: builds the UI and handles edit input.
    void update(f64 dt);
    // Fills the edit mode 3D scene (scene objects + selection highlight) and camera.
    void buildSceneView(render::FrameParams& frame, render::DrawList& drawList) const;
    void setDebugView(render::DebugView view) { m_debugView = view; } // --view-mode (automated capture)
    // --pixel x,y: pixel inspector on the scene view, reading that window pixel every frame; --lookdev-pixel x,y: the same on the [Look Dev] image (its pixel)
    void setPixelInspect(i32 x, i32 y) {
        if (m_lookdev) m_lookdev->setPixelInspect(true);
        m_pixelAutoX = x, m_pixelAutoY = y;
    }
    void setLookdevPixel(i32 x, i32 y) {
        if (m_lookdev) m_lookdev->setPixelAuto(x, y);
    }
    // Automated runs (--frames, --render-golden): turns off dynamic resolution (so images don't vary with GPU speed, same as the game's automated runs)
    void setAutomated(bool automated) { m_automated = automated; }
    // Graphics regression test (--render-golden): opens the scene and renders the whole window from a fixed camera (degrees) without UI
    void buildShot(Vec3 position, f32 yawDegrees, f32 pitchDegrees, f32 width, f32 height, render::FrameParams& frame,
                   render::DrawList& drawList);
    // Call after drawing 3D, before endFrame. frameActive = false if no renderer frame was opened.
    void renderUi(bool frameActive);

    Mode mode() const { return m_mode; }
    void setMode(Mode mode);
    bool takePlayRequest();
    bool takeStopRequest();
    void requestPlay() { m_playRequest = true; } // if the game DLL isn't there yet, waits until it loads (for automated tests)
    // Replay viewing ([File] > [Open Replay], --replay): the next play replays this recording. Taken after takePlayRequest
    void requestReplay(const std::string& path) {
        m_replayPath = path;
        m_playRequest = true;
    }
    std::string takeReplayPath() { return std::exchange(m_replayPath, {}); }
    // Player count: 1 = solo, 2~4 = the editor becomes host and opens more join windows
    u32 playPlayers() const { return m_playPlayers; }
    void setPlayPlayers(u32 players) { m_playPlayers = players < 1 ? 1 : players > 4 ? 4 : players; }
    bool playClientBots() const { return m_playClientBots; }
    bool shadowCheck() const { return m_shadowCheck; }
    bool playMenus() const { return m_prefs.playMenus; } // solo: start at the game's first screen (games with menus; saved)
    // Debug controls for the running simulation (pause/rewind/shadow simulation). nullptr when play ends
    void setSimDebug(game::SimDebug* debug, bool canPause);
    // Notification window in the center of the screen (closes on OK)
    void showMessage(const std::string& text) { m_message = text; }
    void setPlaySample(const game::FrameSample& sample) { m_playSample = sample; }
    void setPlayStatus(const std::string& text) { m_playStatus = text; }

    const scene::Scene& scene() const { return m_scene; }
    render::Viewport viewport() const { return m_viewport; }
    bool gameKeyboardAllowed() const; // whether the UI isn't using the keyboard during play
    bool gameMouseAllowed() const;    // whether the mouse is over the viewport during play
    bool quitRequested() const { return m_quit; }

    void openPalette(const std::string& text) { m_palette.open(text); } // for automated tests/screenshots (--palette)
    void queueCommand(const std::string& name) { m_commands.queue(name); } // --command

private:
    void applyRenderStyle(const game::ProjectSettings& settings);

    void drawMenuBar();
    void drawStatusBar();
    void saveAll();         // Ctrl+S: scene, tuning, project settings, tables
    void takePanelStatus(); // moves status messages left by panels to the status bar
    void drawState();
    void drawPopups();
    void drawPlayControls();
    void reportSimProblems();
    void updateHotReload(f64 dt); // reload changed model/scene files (edit mode)
    void focusPanel(const char* window);
    void drawSceneWindow(unsigned int dockId); // scene view tab: sets m_viewport
    bool sceneMouseBlocked() const;
    void drawPixelInspector(); // scene view pixel inspector (ROADMAP T2): reads under the left button, readout at the bottom left
    bool m_sceneOpen = true; // closed only while editing: play opens it
    bool m_sceneVisible = true;
    bool m_sceneHovered = false;
    int m_sceneFrontFrames = 0;
    void focusPanelNow(); // called right before that window's Begin
    void drawBuildLog();
    void drawBuildProfiles();
    void setupDefaultLayout(u32 dockId, LayoutPreset preset);

    void updateCamera(f64 dt);

    scene::Entity* selected();
    // Multi-select: m_selected is the primary selection (inspector/gizmo), m_multi the others selected with it.
    // If m_selected is changed elsewhere, m_multi is cleared next frame (when it differs from m_multiOwner)
    bool isSelected(u32 id) const;
    std::vector<u32> m_multi;
    u32 m_multiOwner = 0;
    bool m_boxSelecting = false;
    Vec2 m_boxStart;
    const reflect::TypeInfo* entityType(const scene::Entity& e) const; // nullptr for unknown kinds (no game code)
    bool isMarker(const scene::Entity& e) const;
    bool isArea(const scene::Entity& e) const;
    // Scene tree visibility/lock: not in the scene file but in the project's build\editor\<scene>.view (doesn't change the scene hash or others' views)
    bool isHidden(const scene::Entity& e) const; // itself or an ancestor is hidden
    bool isLocked(const scene::Entity& e) const; // itself or an ancestor is locked (not selectable by viewport click)
    std::string viewStatePath() const;
    void loadViewState();
    void saveViewState() const;
    std::unordered_set<u32> m_hidden, m_locked;
    u32 m_treeRevealed = 0;         // last selection expanded and shown in the tree
    // [Assets] window (assets/AssetBrowser.cpp)
    void drawAssetBrowser();
    void drawAssetTree(const std::string& root, const std::string& relative);
    void drawAssetFileRow(const std::string& root, const std::string& relative, bool showPath);
    unsigned long long assetImageThumb(const std::string& relative, const std::string& fullPath);
    std::vector<std::pair<std::string, std::string>> assetOpeners(const std::string& relative); // (id, label): editor, mkrender, mkui, ide, system
    bool openAssetWith(const std::string& relative, const std::string& fullPath, const std::string& opener);
    void assetOpenWithMenu(const std::string& relative, const std::string& fullPath);
    std::map<std::string, ImTextureData*> m_assetImageThumbs; // image files' pictures in the tree (null = could not be read)
    int m_assetThumbLoads = 0;      // pictures decoded this frame
    std::string m_assetOpenTo;      // revealAsset: the tree opens down to this file and scrolls to it
    void drawAssetPreview(const std::string& root); // pane right of the file list: what the selected asset costs
    void renameAsset(const std::string& from, const std::string& to);
    bool m_assetsOpen = true;
    int m_assetsFront = 0; // frames left to bring the tab to the front
    std::string m_assetFolder;   // relative to assets ("models")
    std::string m_assetSelected; // file relative to assets
    // Folder listings and missing model references, read again once a second rather than every frame
    std::map<std::string, std::vector<std::string>> m_assetDirs, m_assetFiles; // by native folder path
    std::vector<std::string> m_assetMissing;
    double m_assetScanTime = -1000.0;
    std::string m_assetRenameFrom;
    char m_assetRenameBuffer[260] = {};
    // Search, kind filter, favorites and recently used (favorites and recent kept per project in build\editor\asset_favorites.txt / asset_recent.txt)
    enum class AssetView { Folder, Favorites, Recent };
    AssetView m_assetView = AssetView::Folder;
    char m_assetSearch[64] = {};
    std::string m_assetPinned; // [Assets] preview: the file kept in the preview (empty: it follows the selection)
    int m_assetKind = 0; // 0 = all kinds, see assetKindName in assets/AssetBrowser.cpp
    std::vector<std::string> m_assetFavorites, m_assetRecent; // relative to assets; recent newest first
    std::vector<std::string> m_assetAll; // every file under assets, read with the once-a-second scan (for search)
    bool m_assetListsLoaded = false;
    // Preview pane of the selected asset: a sound's waveform (read once per selection) and the voice of its play button
    std::string m_assetPreviewPath;
    std::vector<f32> m_assetPreviewPeaks;
    f64 m_assetPreviewSeconds = 0.0;
    audio::Handle m_assetPreviewVoice;
    void loadAssetLists();
    void saveAssetLists() const;
    void rememberRecentAsset(const std::string& relative);
    void toggleAssetFavorite(const std::string& relative);
    // Prefabs (scene/Scene.h): save the selection to assets/prefabs/, place copies (at: floor point, nullptr = in front of the camera)
    void openSceneDialog();
    void openReplayDialog();
    void saveScenario(u32 tick);
    bool loadScene(const std::string& path);

    // [Scenes] window (scene list in assets/scenes, set start scene, open) and [File] > [Recent Scenes] (per project build\editor\recent_scenes.txt)
    void drawSceneList();
    void openSceneFile(const std::string& path);
    void rememberRecentScene(const std::string& path);
    void loadRecentScenes();
    bool m_sceneListOpen = false;
    // Play from here (Shift+F5, solo only): during play, spawn points move under the camera (or to the selected spawn) and are restored on stop
    bool m_playFromHere = false;
    std::string m_replayPath; // replay to watch on the next play
    std::vector<std::pair<u32, scene::Transform>> m_spawnBackup;
    void moveSpawnsHere();
    std::vector<std::string> m_recentScenes; // absolute paths, most recent first  // [Edit] > [History]: undo list, click to go to that point
    bool m_scaleLock = false;  // inspector scale ratio lock
    bool transformRow(const char* label, const char* id, f32 v[3], f32 speed, f32 lo, f32 hi, const char* format,
                      f32 defaultValue, bool* lockRatio = nullptr);
    void markChanged() { m_changed = true; }
    // Status bar + notification at the viewport's bottom right. Failures stay until closed, clicking opens that window (build log/log)
    enum class NoticeOpen : u8 { None, Log, BuildLog };
    // Command table (EditorCommands.cpp): shared by menus, shortcuts, palette, and F1. name is the English source (tr key)
    // Maximized window (double-click any tab, Unity's maximized tab): moved into a dock space of its own over the whole work
    // area while the main one keeps its panels hidden; restoring reads back the layout saved when it was maximized
    std::string m_maximized;      // ImGui name of the maximized window, empty = none
    std::string m_restoreLayout;  // the ini text from before maximizing
    std::string m_layoutLoadText; // ini text to read before the next frame (restoring)
    u32 m_maxDockId = 0;          // the maximized dock space (an id from the same stack as the main one)
    void toggleMaximized(const char* windowName);
    void maximizeOnTabDoubleClick();
    void buildCommands();
    // Engine modules of the open project (docs/ENGINE_MODULES.md "Module selection"): its modules/ folders with "type engine"; the engine's
    // samples and no project have every module. mealkit.dll always has all of them; the editor hides menus, commands and pages of the others
    void readProjectModules();
    void tagCommandModules(); // sets Command::module for windows and pages of engine modules (after buildCommands)
    bool projectHas(const char* module) const;
    void closePanelsOfMissingModules();
    bool m_projectAllModules = true;
    std::vector<std::string> m_projectModules;
    void commandMenuItem(const char* name, const bool* selected = nullptr, const char* glyph = nullptr);
    void runShortcuts();
    void drawCommandPalette();
    void drawShortcutHelp(); // F1 / [Settings] > Keyboard Shortcuts: click a key to rebind it
    // MkKit's table and palette. Rebinding: the user's own shortcuts are lines "<command> = <keys>" in
    // <user folder>/editor_shortcuts.txt (an empty value = no shortcut), applied over the table's defaults
    mkkit::Commands m_commands;
    mkkit::Palette m_palette;
    void setStatus(const std::string& text, bool failed = false, NoticeOpen open = NoticeOpen::Log);
    void drawNotices();
    void drawPlayFrame();     // viewport border during play
    void drawEmptyViewport(); // what to do next when there's no game DLL yet
    void captureGpuFrame(); // View menu/F11 (rhi/GpuCapture.h)
    Vec3 cameraForward() const;
    void updateTitle();
    void pollBuild();
    void startLayoutCheck();
    void pollLayoutCheck();
    void startEngineCheck(); // engine sources newer than the engine's last editor build? (then game code builds would fail)

    Window* m_window = nullptr;
    render::Renderer* m_renderer = nullptr;
    asset::ModelCache* m_models = nullptr;
    mutable std::unique_ptr<render::SpriteTextures> m_sprites; // sprite images (drawing the scene loads them, hence mutable)
    ImGuiLayer m_imgui;

    scene::Scene m_scene;
    std::string m_scenePath;
    u32 m_selected = 0; // entity id (0 = none)
    // Camera previews (camera/Brain.h): the scene view shows m_previewPose instead of the editor camera while one runs
    void updateCameraPreview(f64 dt, f32 aspect);
    void drawCameraPreviewLabel();
    bool previewing() const { return m_lookThrough != 0 || !m_cutscenePreview.empty(); }
    u32 m_lookThrough = 0;         // virtual camera entity id (0 = off)
    std::string m_cutscenePreview; // cutscene row being played (empty = off)
    camera::Brain m_previewBrain;
    asset::Cutscenes m_previewCutscenes;
    camera::CameraPose m_previewPose;
    f32 m_previewSeconds = 0.0f;

    Mode m_mode = Mode::Edit;
    render::DebugView m_debugView = render::DebugView::None; // [View] > view mode (edit screen only)
    bool m_playRequest = false;
    bool m_stopRequest = false;
    bool m_quit = false;
    std::string m_playStatus;
    mkkit::Notices m_notices; // the toast at the viewport's bottom right (MkKit)
    f64 m_time = 0.0;
    game::FrameStats m_perf; // status bar fps (mealkit/game/FrameStats.h)

    Vec3 m_cameraPos{0.0f, 24.0f, -48.0f};
    f32 m_cameraYaw = 0.0f;
    f32 m_cameraPitch = -0.42f;
    f32 m_cameraSpeed = 15.0f;
    bool m_looking = false;
    bool m_orbiting = false;      // Alt + left drag: orbit around the selected object (or 10 m ahead if none)
    Vec3 m_orbitPivot;
    bool m_ortho = false;         // orthographic (toolbar/axis gizmo)
    f32 m_orthoHalfHeight = 10.0f; // half of the orthographic view height (m), changed with the wheel
    // Camera bookmarks (Ctrl+1~9 save, 1~9 go): per scene in build\editor\<scene>.view
    struct CameraBookmark {
        bool set = false;
        Vec3 position;
        f32 yaw = 0.0f, pitch = 0.0f;
    };
    CameraBookmark m_bookmarks[9];
    void handleBookmarks();
    Mat4 projection(f32 aspect) const;
    void mouseRay(f32 mouseX, f32 mouseY, Vec3* origin, Vec3* dir) const; // viewport coordinates → world ray
    Mat4 m_view;
    Mat4 m_proj;
    render::Viewport m_viewport;
    i32 m_pixelAutoX = -1, m_pixelAutoY = -1; // --pixel
    f32 m_pixelPointX = 0.0f;                 // where it read (window points), to put the readout on the other side
    bool m_pixelRead = false;                 // the scene view asked for a pixel (the switch itself is LookdevApi::pixelInspect, shared with the Look Dev image)
    f32 m_toolbarHeight = 0.0f; // scene tab's tool bar row above m_viewport (0 during play)

    bool m_gizmoLocal = false;
    bool m_snapOn = false;   // toolbar snap: when on, snaps without Ctrl (Ctrl inverts)
    bool m_showStats = false; // viewport statistics overlay
    bool m_showGrid = true;  // edit screen floor grid (spaced by the snap move unit)
    void drawViewportToolbar(); // toolbar at the viewport's top left + axis gizmo at the top right
    void addGrid(render::DrawList& out) const;
    // First object the ray hits (excluding hidden/locked/skip). 0 if none
    u32 raycast(Vec3 origin, Vec3 dir, f32* distance, const std::vector<u32>& skip = {}) const;
    void pickBounds(const scene::Entity& e, const scene::Transform& w, Vec3* center, Vec3* half) const;

    // Terrain editing (EditorTerrain.cpp)
    asset::Terrain* terrainOf(const scene::Entity& e) const; // nullptr if not a terrain or its heightmap is unreadable
    bool m_scatterErase = false;
    u64 m_scatterSeed = 1;
    u16 m_flattenTo = 0;

    bool m_changed = false;

    struct TreeAction {
        enum Kind { None, Reparent, Duplicate, SavePrefab, Delete, SetFolder, RenameFolder, Ungroup } kind = None;
        u32 entity = 0;
        u32 parent = 0;
    };
    std::string m_treeActionFolder; // folder of SetFolder/RenameFolder/Ungroup
    std::string m_treeFolderTo;     // RenameFolder: new path
    u32 m_folderDialogEntity = 0;   // "Move to Folder..." dialog
    std::string m_folderDialogFrom; // "Rename Folder..." dialog
    bool m_folderDialogOpen = false;
    char m_folderBuffer[128] = {};
    TreeAction m_treeAction; // structure change chosen in the scene tree (handled after drawing the whole tree)

    char m_nameBuffer[128] = {};
    std::string m_title;
    bool m_layoutReset = false;
    LayoutPreset m_layoutPreset = LayoutPreset::Edit;
    bool m_sceneRow = false; // the "Scene" row in the scene tree is selected (inspector = environment)

    const scene::TypeList* m_gameTypes = nullptr;
    TuningPanel m_tuningPanel;
    reflect::View m_stateView;
    const char* m_focusPanel = nullptr; // panel to bring to front (when the mode changes)
    int m_focusFrames = 0;
    u32 m_playPlayers = 1;
    bool m_shadowCheck = true;
    game::SimDebug* m_simDebug = nullptr;
    bool m_canPause = false;
    bool m_shadowReported = false;
    bool m_replayReported = false;
    bool m_playClientBots = true;
    std::string m_message;     // notification window contents
    f64 m_hotReloadTimer = 0.0;
    game::RenderStyleState m_renderStyle;
    bool m_automated = false;
    mutable std::vector<render::ReflectionProbe> m_probeList; // filled every frame by buildSceneView
    mutable std::vector<render::PointLight> m_lightList;      // scene point lights (buildSceneView/probe baking)
    f64 m_animTime = 0.0; // skinned model preview clock (runs in edit mode, 0 for graphics regression tests)
    void addSceneObjects(render::DrawList& out, Vec3 eye, bool gameView) const; // gameView: only what the game shows, no highlight
    void fillEnvironment(render::FrameParams& frame) const;
    u32 probeMaxCount() const;
    AssetThumbnails m_thumbnails; // pictures in the [Assets] grid
    f32 m_assetThumb = 0.0f;      // grid cell size, 0 = list
    PanelList m_panels = createModulePanels(); // other modules' panels (Panel.h); a pointer below is nullptr without its module
    LookdevApi* m_lookdev = findPanel<LookdevApi>(m_panels); // [Lookdev] window: the selected object's model under fixed lighting on a stand
    bool m_lookdevOpen = false; // project settings lighting model/toon ramp (passed again when hot reload changes them)
    unsigned long long m_sceneTime = 0; // scene file time at open/save (whether it changed outside)

    ProjectInfo m_project;              // project settings saved on disk
    ProjectSettingsPanel m_projectPanel; // [Project Settings] window
    ModulesPanel m_modulesPanel;         // [Modules] window (tools\module.ps1)
    bool m_modulesOpen = false;
    std::string m_engineDirectory;
    bool m_upgradeOffer = false;     // the project template differs from the engine version (asked once)
    bool m_upgradeRequested = false; // start the upgrade when the build finishes
    BuildPanel m_buildPanel;
    LogPanel m_logPanel;
    TestsPanel m_testsPanel;
    BalancePanel m_balancePanel;
    PerfPanel m_perfPanel;
    game::FrameSample m_playSample; // PlaySession's simulation/network numbers during play ([Performance] window)
    Preferences m_prefs;
    PreferencesPanel m_prefsPanel;
    bool m_gameCodeBuilt = false;
    bool m_gameCodeFailed = false;
    bool m_codeBuildFailed = false; // the last game code build failed (toolbar dot)
    bool m_codeStale = false;       // sources are newer than the game DLL
    f64 m_staleTimer = 2.0;
    bool m_buildSettingsOpen = false; // [Build Profiles] window
    void updateCodeStale(f64 dt);
    bool m_gameLoaded = false;
    bool m_engineRestartPrompt = false; // a build failed because the engine needs rebuilding under this editor
    bool m_engineStale = false;         // the engine's editor build is out of date: game code builds go to the restart prompt
    void drawEngineRestartPrompt();
    bool restartAndRebuild(); // tools\rebuild_editor.ps1: waits for this editor to exit, builds the engine, reopens the project
    bool m_noGameHintClosed = false; // the "not built yet" card over the scene view was closed (until the project opens again)
    std::string m_gameStatus;
    ChildProcess m_layoutCheck; // mealkit_layoutcheck (when opening a project)
    TablesApi* m_tables = findPanel<TablesApi>(m_panels);
    // Row ids of the open tables (empty without the tables panel)
    const data::TableIndexList& rowIndex() const;
    audio::Engine* m_audio = nullptr;
    SoundApi* m_soundPanel = findPanel<SoundApi>(m_panels);
    feedback::Player* m_feedback = nullptr;
    FeedbackApi* m_feedbackPanel = findPanel<FeedbackApi>(m_panels);
    std::string m_assetPreviewText; // first lines of the selected text file
    TextEditorPanel m_textEditor; // [Text]: text files opened from the asset browser
    void setupTextEditor();
    void openAsset(const std::string& relative, const std::string& fullPath); // asset browser double-click
    // [Data] window (panels/Hubs.cpp)
    enum class DataPage { Tuning, Table, Feedback, Effects, Sounds, Composition };
    void openDataPage(DataPage page, int index);
    void toggleDataPage(DataPage page, int index);
    void drawDataHub(f64 dt, bool editing); // document tabs + the inspector
    void drawDataDocs(bool editing);
    void drawInspector(bool editing);
    void drawDataDocList(); // [Assets] > Data: the documents, a click opens one
    std::string dataDocTitle(DataPage page, int index) const;
    bool dataDocDirty(DataPage page, int index) const;
    // Open data documents: tabs docked beside the viewport. m_dataPage/m_dataIndex is the one used last (Ctrl+Z goes to it)
    struct DataDoc {
        DataPage page = DataPage::Tuning;
        int index = 0;
        int front = 0;       // frames left to bring it forward
        bool placed = false; // docked beside the viewport once, after that it stays where the user puts it
    };
    std::vector<DataDoc> m_dataDocs;
    // What the inspector (the right column, window id "Data") shows: the file picked in [Assets] or the selected row of a table tab
    enum class Inspect { None, Asset, TableRow };
    Inspect m_inspect = Inspect::None;
    int m_inspectorFront = 0;
    int m_inspectTable = -1;
    bool dataCanStep(bool back) const;
    void dataStep(bool back);
    bool m_dataOpen = true; // new projects start with every panel open (docked by setupDefaultLayout)
    bool m_dataFocused = false; // Ctrl+Z goes to the open document instead of the scene
    DataPage m_dataPage = DataPage::Tuning;
    int m_dataIndex = 0;
    int m_dataFrontFrames = 0;
    // [Data] Composition page (panels/CompositionPage.cpp): assets/game.compose and tables/flow.table as last read
    struct CompositionState {
        bool present = false; // the project has assets/game.compose
        bool dirty = true;    // read again now
        std::string path, source;
        systems::Composition data;
        std::vector<std::string> errors, froms;
    };
    void readComposition();
    void drawCompositionPage(bool editing);
    const std::vector<systems::Info>* m_systems = nullptr;
    const reflect::TableList* m_tableList = nullptr;
    CompositionState m_composition;
    // [Problems] window
    struct Problem {
        bool error = true; // false = warning
        std::string text;
        DataPage page = DataPage::Tuning; // clicking opens this document (doc >= 0) ...
        int doc = -1;
        u32 entity = 0; // ... or selects this object
        std::string file; // build problem: opens this source file at line (relative to the project folder)
        int line = 0;
    };
    void updateProblems(f64 dt);
    void logNewProblems(); // a problem that appears goes to the console once, as a warning or an error
    std::set<std::string> m_problemsLogged;
    void runTestInput();
    char m_fieldSearch[64] = {};
    char m_dataFilter[48] = {}; // [Data] window: shows only the fields whose name contains this
    std::string m_layoutLoad; // saved layout to read before the next frame
    std::string m_panelStatePath; // build\editor\panels.txt (empty = not kept)
    void loadPanelState();
    void savePanelState() const;
    char m_layoutName[48] = {};
    // [Assets] > Find Uses
    void findAssetUses(const std::string& relative);
    std::vector<std::string> m_assetUses; // files under assets, relative
    std::string m_assetUsesOf;
    bool m_assetUsesOpen = false;
    // Preview pane lines: files that name the selected asset, and the assets it names (read once per selection)
    void scanAssetRefs(const std::string& relative);
    std::string m_assetRefsOf;
    std::vector<std::string> m_assetUsedBy, m_assetUsesList;
    bool m_assetUsedByProject = false;
    // Graphs of state values on the [State] page: one sample per simulation tick during play (per frame without a timeline).
    // Added by path or by right-clicking a row ("Watch as Graph"). Paused and past ticks add nothing; an earlier tick starts over (new play)
    struct StateGraph {
        std::string path;
        std::vector<float> samples; // ring of kGraphSamples
        std::vector<u32> ticks;     // tick of each sample (same ring)
        size_t next = 0;
        bool sampled = false;
        u32 lastTick = 0;
    };
    static constexpr size_t kGraphSamples = 600; // ten seconds at 60 ticks
    std::vector<StateGraph> m_graphs;
    char m_graphPath[96] = {};
    void updateStateGraphs();
    void drawStateGraphs();
    void watchStatePath(const std::string& path); // adds a graph (once per path)
    // Watch list on the [Simulation State] window: fields pinned by right-clicking a row ("Pin to Watch"), shown first with their value.
    // Kept per project in panels.txt, so the same fields are there on the next play
    std::vector<std::string> m_watches;
    void drawWatches();
    std::vector<std::string> m_testInput;
    size_t m_testStep = 0;
    int m_testWait = 0;
    float m_testX = 0.0f, m_testY = 0.0f;
    void drawProblems();
    void drawLogPage();
    std::vector<Problem> m_problems;
    bool m_problemsShown = true; // the list above the log lines
    f64 m_problemTimer = 1.0; // check on the first frame
    enum class DebugPage { Log, Build, Performance, Memory, Sound, State, Tests, Balance };
    // [Settings] and [Previews] windows (panels/Hubs.cpp)
    enum class SettingsPage { Project, Preferences, Tools, Shortcuts };
    enum class PreviewPage { Ui, LookDev, Cutscene };
    void openSettingsPage(SettingsPage page);
    void openPreviewPage(PreviewPage page);
    void drawSettingsHub();
    void drawPreviewHub();
    void drawUnsavedStatus(); // status bar: count and a list with save and revert for each document
    bool m_settingsOpen = false;
    SettingsPage m_settingsPage = SettingsPage::Project;
    int m_settingsFrontFrames = 0;
    bool m_previewOpen = false; // only for automated captures (--lookdev, --cutscene): look dev and cutscenes are MkRender's
    PreviewPage m_previewPage = PreviewPage::LookDev; // Ui is not a page any more (the [UI] workspace); kept so saved numbers stay the same
    int m_previewFrontFrames = 0;

    void openDebugPage(DebugPage page);
    void toggleDebugPage(DebugPage page);
    // The pages of the [Debug] window also exist as windows of their own (docked anywhere, several at once): [Console], [Build Output],
    // [Profiler], [Simulation State]. The [Debug] window stays for people who want everything in one tab
    void drawDebugPageBody(DebugPage page);
    void drawDebugWindow(DebugPage page, const std::string& title, bool* open, int* front);
    void showBuildOutput(); // brings the build output forward: its own window when open, else the [Debug] page
    // Each debug page is a window of its own (console, build output, profiler, memory, sound monitor, simulation state, tests, balance)
    bool m_consoleOpen = true, m_buildOutputOpen = false, m_profilerOpen = false, m_memoryOpen = false, m_soundMonitorOpen = false,
         m_simStateOpen = false, m_testsOpen = false, m_balanceOpen = false;
    int m_consoleFront = 0, m_buildOutputFront = 0, m_profilerFront = 0, m_memoryFront = 0, m_soundMonitorFront = 0, m_simStateFront = 0,
        m_testsFront = 0, m_balanceFront = 0;
    std::pair<bool*, int*> debugWindow(DebugPage page);
    // Progress center (status bar, right of the scene name): every long task the editor runs, with cancel where it can
    struct ProgressTask {
        std::string name;
        int step = 0, steps = 0; // steps 0 = unknown
        f64 started = 0.0;
        bool cancelable = false;
        bool hasOutput = false;
    };
    std::vector<ProgressTask> m_progress;
    std::vector<std::pair<std::string, f64>> m_taskSeen; // when a task without its own clock was first seen
    void collectProgress();
    bool drawProgressSummary();
    // Notices that went away are kept here (status bar bell)
    std::vector<std::string> m_noticeHistory;
    size_t m_noticeRead = 0;
    void drawMemoryPage();
    bool m_compactApplied = false;
    u32 m_handleEntity = 0;
    std::string m_handleField;
    struct Badge {
        bool error = false;
        std::string text;
    };
    std::unordered_map<u32, Badge> m_badges;   // scene tree: objects with a problem
    std::unordered_set<u32> m_differsFromDefault; // scene tree: objects with fields changed from their kind's defaults
    std::vector<std::string> allAssetFiles() const;
    std::vector<std::string> m_paletteAssets;
    UiApi* m_uiPanel = findPanel<UiApi>(m_panels);
    ui::System* m_gameUi = nullptr; // the play session's game UI (set every play frame, read only while playing)
    bool m_uiPanelOpen = false;     // the [UI] tab is visible this frame
    bool m_uiWorkspaceOpen = false; // only for automated captures (--ui): game screens are made in MkUI
    int m_uiFrontFrames = 0;
    void drawUiWorkspace();
    live::Server m_live;   // live connection (contract between tools, starts when a project opens)
    std::vector<ToolInfo> m_tools; // [Tools] menu (searched when a project opens and on [Rescan])
    std::vector<mkcontract::AvailableTool> m_installableTools; // what MealKit Manager could install besides them (shown greyed, opens the Manager)
    std::vector<std::string> m_toolPaths;
    bool m_viewTableDirty = false;
    f64 m_viewTableTimer = 0.0;
    std::string m_layoutOutput;
};

} // namespace mealkit::editor
