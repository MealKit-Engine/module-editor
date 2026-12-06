#pragma once

#include "mealkit/asset/ModelCache.h"
#include "mealkit/data/Tables.h"
#include "mealkit/render/Renderer.h"

#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// Panels of other engine modules (docs/ENGINE_MODULES.md "Module layout"). A module with an editor panel keeps it in its
// editor/ folder, implements one of the interfaces below and adds it in editor/mealkit/<module>/editor/Register.cpp:
//
//   namespace mealkit::editor {
//   void registerSoundPanels(PanelList& panels) { panels.push_back(std::make_unique<SoundPanel>()); }
//   }
//
// The engine build finds those files and generates createModulePanels(), which calls register<Module>Panels() for each
// (engine/CMakeLists.txt; no static initializers, which a static library would drop). The editor never includes a module's
// panel header: without the module, findPanel() returns nullptr and the editor goes without that panel.
namespace mealkit::audio { class Engine; }
namespace mealkit::feedback { class Player; }
namespace mealkit::live { class Server; }
namespace mealkit::ui { class System; }

namespace mealkit::editor {

class Panel {
public:
    virtual ~Panel() = default;
    // Which interface below this panel implements: that interface's kId (the module's name)
    virtual const char* id() const = 0;
};

using PanelList = std::vector<std::unique_ptr<Panel>>;

// Defined in the file the engine build generates
PanelList createModulePanels();

// The panel implementing T, nullptr when no module provides one (no RTTI in the engine build: found by id)
template <class T>
T* findPanel(const PanelList& panels) {
    for (const std::unique_ptr<Panel>& panel : panels)
        if (std::strcmp(panel->id(), T::kId) == 0) return static_cast<T*>(panel.get());
    return nullptr;
}

// Table pages of the [Data] window (module data)
class TablesApi : public Panel {
public:
    static constexpr const char* kId = "data";
    const char* id() const override { return kId; }

    // Tables that were already opened (engine tables come before the project) are read again from the project's files.
    virtual void setProjectDirectory(const std::string& directory) = 0;
    // Table list of the game DLL (nullptr before unloading the DLL). Read from files when first received.
    virtual void setTables(const reflect::TableList* tables) = 0;
    // Tables registered by the engine (sound events etc.). Shown together with game tables.
    virtual void setEngineTables(const reflect::TableList& tables) = 0;

    // owner: window for file dialogs (Window::nativeHandle)
    virtual void drawContent(int which, void* owner, bool editing) = 0;
    // The editor's inspector: the selected row's fields (false = no row selected). While it is shown there, the table leaves out its own row pane
    virtual bool drawSelectedRow(int which, bool editing) {
        (void)which, (void)editing;
        return false;
    }
    virtual void setRowPaneShown(bool shown) { (void)shown; }
    virtual int docCount() const = 0;
    virtual std::string docName(int which) const = 0;
    virtual bool docDirty(int which) const = 0;
    virtual const std::vector<std::string>& docIds(int which) const = 0;
    virtual void selectRow(int which, int row) = 0;
    virtual int current() const = 0;
    virtual void setCurrent(int which) = 0;
    virtual bool canStep(int which, bool back) const = 0;
    virtual void step(int which, bool back) = 0;
    virtual void saveDoc(int which) = 0;
    virtual void revertDoc(int which) = 0; // undoable
    // Saves all edited tables (before play starts: the game reads the files). false on failure.
    virtual bool saveAll(std::string* status) = 0;
    virtual bool dirty() const = 0;
    // true once if any view-only table (kTableView) was edited (saved so it's reread immediately during play)
    virtual bool takeViewTableChanged() = 0;

    // For row reference dropdowns and checks: row ids of the currently open tables
    virtual const data::TableIndexList& index() const = 0;
    // Missing row references inside the tables: document index and "<table> <row>: <path> -> <id> (table)" ([Problems] window)
    virtual void collectProblems(std::vector<std::pair<int, std::string>>& out) = 0;
};

// [Feedback] and [Effects] pages of the [Data] window (module feedback)
class FeedbackApi : public Panel {
public:
    static constexpr const char* kId = "feedback";
    const char* id() const override { return kId; }

    virtual void setProjectDirectory(const std::string& directory) = 0;
    virtual void setEventType(const reflect::TypeInfo* type) = 0;
    virtual void update(f64 dt) = 0; // autosave, every frame
    virtual void drawContent(feedback::Player* player, Vec3 previewAt) = 0;
    virtual bool canStep(bool back) const = 0; // reactions; effect files autosave without undo
    virtual void step(bool back) = 0;
    virtual void drawEffects(feedback::Player* player, Vec3 previewAt) = 0;
    virtual bool canStepEffect(bool back) const = 0;
    virtual void stepEffect(bool back) = 0;
    virtual void selectEffect(const std::string& name) = 0; // asset browser double-click on effects/<name>.fx
    virtual void reload() = 0; // game.feedback was saved elsewhere (the [Text] window)
};

// Sound preview page of the [Data] window and the [Sound Monitor] window (module audio)
class SoundApi : public Panel {
public:
    static constexpr const char* kId = "audio";
    const char* id() const override { return kId; }

    virtual void drawPreview(audio::Engine& audio) = 0; // [Data] page: try sound events
    virtual void drawMonitor(audio::Engine& audio) = 0; // [Debug] page: buses, voices, culled plays
};

// [Look Dev] page of the [Previews] window and the pixel inspector it shares with the scene view (module render)
class LookdevApi : public Panel {
public:
    static constexpr const char* kId = "render";
    const char* id() const override { return kId; }

    // Model to show (model of the object selected in the scene; only a hint if empty)
    virtual void setModel(const std::string& path) = 0;
    // After drawing 3D, before UI (only when the window is open). The target is created on the first call
    virtual void render(render::Renderer& renderer, asset::ModelCache& models, render::LightingModel projectLighting, f64 dt) = 0;
    // ImGui window (inside Editor::renderUi)
    virtual void drawContent(render::Renderer& renderer) = 0;
    // --lookdev-material <n>: open the [Materials] page with the n-th material of the model selected (its triangles tinted)
    virtual void selectMaterial(i32 index) = 0;
    // Pixel inspector (docs/ROADMAP.md technical artist T2): while on, the left button over the image reads the pixel under it (dragging keeps reading)
    // instead of turning the stand. The editor's scene view shares this switch (View Mode list), so one switch covers both views.
    // pixelAsked() is true when the last read came from this image (so its result is not shown in the scene view); forgetPixel() is called when the scene view reads
    virtual bool pixelInspect() const = 0;
    virtual void setPixelInspect(bool on) = 0;
    virtual bool pixelAsked() const = 0;
    virtual void forgetPixel() = 0;
    virtual void setPixelAuto(i32 x, i32 y) = 0; // --lookdev-pixel x,y: reads that image pixel every frame
    // What Renderer::pixelInspect() holds, as text rows, or a hint while nothing has been read (the scene view's small window)
    virtual void drawReadout(const render::PixelInspect& px) = 0;
};

// [UI] workspace and the screen layout checks (module ui)
class UiApi : public Panel {
public:
    static constexpr const char* kId = "ui";
    const char* id() const override { return kId; }

    // Opens a screen file in the MkUI Designer; false if it isn't installed
    using OpenFn = std::function<bool(const std::string& uiFile)>;
    virtual void setOpen(OpenFn open) = 0;
    virtual void refresh() = 0; // reread the assets/ui file list (when a project opens, on asset changes)
    virtual void draw(ui::System* gameUi) = 0;
    // MkUI Designer live service: the play session's screens and view-model values
    virtual void addLiveService(live::Server& server, std::function<ui::System*()> gameUi) = 0;
    virtual void collectBindingProblems(ui::System* gameUi, std::vector<std::string>& out) = 0;
    // --ui-check and --ui-render (no editor window; UiCheck.h): the process exit code
    virtual int runCheck(const std::string& projectDir, const std::string& language) = 0;
    virtual int runRender(const std::string& projectDir, const std::string& language, const std::string& uiFile, const std::string& pngPath) = 0;
};

} // namespace mealkit::editor
