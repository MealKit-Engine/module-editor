#include "mealkit/editor/app/Editor.h"
#include "mealkit/editor/builds/SharedBuild.h"
#include "mealkit/editor/app/EditorColors.h"
#include "mealkit/editor/app/EditorShared.h"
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

// The [Data], [Settings] and [Previews] windows and the unsaved documents list
namespace mealkit::editor {
namespace {

constexpr const char* kDataWindow = "Inspector###Data"; // the id stays: saved layouts dock it where [Data] was

} // namespace

const data::TableIndexList& Editor::rowIndex() const {
    static const data::TableIndexList kNone;
    return m_tables ? m_tables->index() : kNone;
}

void Editor::openDataPage(DataPage page, int index) {
    m_dataPage = page;
    m_dataIndex = index;
    if (page == DataPage::Table && m_tables) m_tables->setCurrent(index);
    for (DataDoc& d : m_dataDocs)
        if (d.page == page && d.index == index) {
            d.front = 3;
            return;
        }
    m_dataDocs.push_back({page, index, 3, false});
}

void Editor::toggleDataPage(DataPage page, int index) {
    if (page == DataPage::Table && m_tables) index = m_tables->current();
    for (size_t i = 0; i < m_dataDocs.size(); ++i)
        if (m_dataDocs[i].page == page && m_dataDocs[i].index == index && m_dataPage == page && m_dataIndex == index) {
            m_dataDocs.erase(m_dataDocs.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
    openDataPage(page, index);
}

std::string Editor::dataDocTitle(DataPage page, int index) const {
    switch (page) {
    case DataPage::Tuning: return std::string(tr("Tuning")) + ": " + (index == 0 ? tr("Game") : tr("Display"));
    case DataPage::Table:
        if (m_tables && index < m_tables->docCount()) {
            const std::string path = m_tables->docName(index);
            const size_t slash = path.rfind('/');
            return slash == std::string::npos ? path : path.substr(slash + 1);
        }
        return tr("Tables");
    case DataPage::Feedback: return tr("Feedback");
    case DataPage::Effects: return tr("Effects");
    case DataPage::Sounds: return tr("Sounds");
    case DataPage::Composition: return tr("Composition");
    }
    return {};
}

bool Editor::dataDocDirty(DataPage page, int index) const {
    if (page == DataPage::Tuning) return m_tuningPanel.docDirty(index);
    if (page == DataPage::Table) return m_tables && index < m_tables->docCount() && m_tables->docDirty(index);
    return false;
}

// The data documents ([Assets] > Data) for the tree: one row each, a click opens it as a tab beside the viewport
void Editor::drawDataDocList() {
    auto entry = [this](const std::string& label, DataPage page, int index) {
        const bool open = std::any_of(m_dataDocs.begin(), m_dataDocs.end(), [&](const DataDoc& d) { return d.page == page && d.index == index; });
        const std::string text = label + (dataDocDirty(page, index) ? " *" : "") + "##doc" + std::to_string(static_cast<int>(page)) + "_" + std::to_string(index);
        ImGui::TreeNodeEx(text.c_str(), ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                            (open && m_dataPage == page && m_dataIndex == index ? ImGuiTreeNodeFlags_Selected : 0));
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left)) openDataPage(page, index);
    };
    const ImGuiTreeNodeFlags group = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (ImGui::TreeNodeEx("##tuning", group, "%s", tr("Tuning"))) {
        entry(tr("Game"), DataPage::Tuning, 0);
        entry(tr("Display"), DataPage::Tuning, 1);
        ImGui::TreePop();
    }
    if (m_tables && ImGui::TreeNodeEx("##tables", group, "%s", tr("Tables"))) {
        for (int i = 0; i < m_tables->docCount(); ++i) entry(dataDocTitle(DataPage::Table, i), DataPage::Table, i);
        if (m_tables->docCount() == 0) ImGui::TextDisabled("%s", tr("Tables appear when the game code is loaded (MEALKIT_TABLE)."));
        ImGui::TreePop();
    }
    if (projectHas("feedback")) {
        entry(tr("Feedback"), DataPage::Feedback, 0);
        entry(tr("Effects"), DataPage::Effects, 0);
    }
    if (m_audio && projectHas("audio")) entry(tr("Sounds"), DataPage::Sounds, 0);
    if (m_composition.present) entry(tr("Composition"), DataPage::Composition, 0);
}

bool Editor::dataCanStep(bool back) const {
    switch (m_dataPage) {
    case DataPage::Tuning: return m_tuningPanel.canStep(m_dataIndex, back);
    case DataPage::Table: return m_tables && m_tables->canStep(m_dataIndex, back);
    case DataPage::Feedback: return m_feedbackPanel && m_feedbackPanel->canStep(back);
    case DataPage::Effects: return m_feedbackPanel && m_feedbackPanel->canStepEffect(back);
    case DataPage::Sounds: return false;
    }
    return false;
}

void Editor::dataStep(bool back) {
    switch (m_dataPage) {
    case DataPage::Tuning: m_tuningPanel.step(m_dataIndex, back); break;
    case DataPage::Table:
        if (m_tables) m_tables->step(m_dataIndex, back);
        break;
    case DataPage::Feedback:
        if (m_feedbackPanel) m_feedbackPanel->step(back);
        break;
    case DataPage::Effects:
        if (m_feedbackPanel) m_feedbackPanel->stepEffect(back);
        break;
    case DataPage::Sounds:
    case DataPage::Composition: break; // the order is written at once; the arrows put it back
    }
}

void Editor::drawDataHub(f64 dt, bool editing) {
    if (m_feedbackPanel) m_feedbackPanel->update(dt); // autosave continues after the window closes
    m_dataFocused = false;
    drawDataDocs(editing);
    drawInspector(editing);
}

// Data documents are tabs beside the viewport (Rider's editor tabs): a table needs the width the right column never had
void Editor::drawDataDocs(bool editing) {
    if (m_dataFrontFrames > 0) { // automated runs and double-clicks hold the active document in front a little longer
        for (DataDoc& d : m_dataDocs)
            if (d.page == m_dataPage && d.index == m_dataIndex) d.front = std::max(d.front, m_dataFrontFrames);
        m_dataFrontFrames = 0;
    }
    if (m_tables) m_tables->setRowPaneShown(!m_dataOpen); // the inspector shows the chosen row
    ImGuiWindow* host = ImGui::FindWindowByName(kSceneWindow);
    if (!host || !host->DockId) host = ImGui::FindWindowByName("Modules###Modules");
    for (size_t i = 0; i < m_dataDocs.size();) {
        DataDoc& d = m_dataDocs[i];
        if (d.page == DataPage::Table && (!m_tables || d.index >= m_tables->docCount())) {
            m_dataDocs.erase(m_dataDocs.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (!d.placed && host && host->DockId) ImGui::SetNextWindowDockID(host->DockId, ImGuiCond_Always);
        d.placed = true;
        if (d.front > 0) {
            --d.front;
            ImGui::SetNextWindowFocus();
        }
        const std::string title = dataDocTitle(d.page, d.index) + (dataDocDirty(d.page, d.index) ? " *" : "") + "###DataDoc" +
                                  std::to_string(static_cast<int>(d.page)) + "_" + std::to_string(d.index);
        bool open = true;
        ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 50.0f, ImGui::GetFontSize() * 30.0f), ImGuiCond_FirstUseEver);
        const bool visible = ImGui::Begin(title.c_str(), &open);
        const DataPage page = d.page;
        const int index = d.index;
        if (visible) {
            if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)) {
                m_dataFocused = true;
                m_dataPage = page;
                m_dataIndex = index;
                if (page == DataPage::Table) {
                    m_inspect = Inspect::TableRow;
                    m_inspectTable = index;
                }
            }
            const bool active = m_dataPage == page && m_dataIndex == index;
            ImGui::BeginDisabled(!active || !dataCanStep(true));
            if (iconButton(icon::kUndo, tr("Undo"))) dataStep(true);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!active || !dataCanStep(false));
            if (iconButton(icon::kRedo, tr("Redo"))) dataStep(false);
            ImGui::EndDisabled();
            const bool filterable = page != DataPage::Sounds && page != DataPage::Tuning && page != DataPage::Composition;
            if (filterable) { // find (Tuning has its own search) a field by name: the rows that don't match are hidden
                ImGui::SameLine();
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##dataFilter", tr("Find a field"), m_dataFilter, sizeof(m_dataFilter));
            }
            setFieldFilter(filterable ? m_dataFilter : nullptr);
            if (ImGui::BeginChild("##dataPage")) {
                switch (page) {
                case DataPage::Tuning: m_tuningPanel.drawContent(index, m_mode == Mode::Play, m_playPlayers > 1, rowIndex()); break;
                case DataPage::Table:
                    if (m_tables) m_tables->drawContent(index, m_window->nativeHandle(), editing);
                    break;
                case DataPage::Feedback:
                    if (m_feedbackPanel) m_feedbackPanel->drawContent(m_feedback, previewPoint());
                    break;
                case DataPage::Effects:
                    if (m_feedbackPanel) m_feedbackPanel->drawEffects(m_feedback, previewPoint());
                    break;
                case DataPage::Sounds:
                    if (m_audio && m_soundPanel) m_soundPanel->drawPreview(*m_audio);
                    break;
                case DataPage::Composition: drawCompositionPage(editing); break;
                }
            }
            ImGui::EndChild();
            setFieldFilter(nullptr);
        }
        ImGui::End();
        if (!open) {
            m_dataDocs.erase(m_dataDocs.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
}

static void hintText(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

// Right column: the properties of what was picked last, a file in [Assets] or a row of the table in front
void Editor::drawInspector(bool editing) {
    if (!m_dataOpen) return;
    if (m_inspectorFront > 0) {
        --m_inspectorFront;
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin(iconTitle(icon::kData, kDataWindow).c_str(), &m_dataOpen)) {
        ImGui::End();
        return;
    }
    const std::string& file = m_assetPinned.empty() ? m_assetSelected : m_assetPinned;
    bool shown = false;
    if (m_inspect == Inspect::TableRow && m_tables && m_inspectTable >= 0 && m_inspectTable < m_tables->docCount()) {
        ImGui::TextDisabled("%s", dataDocTitle(DataPage::Table, m_inspectTable).c_str());
        if (!m_tables->drawSelectedRow(m_inspectTable, editing)) hintText(tr("Select a row in the table to see its fields here."));
        shown = true;
    } else if (m_inspect == Inspect::Asset && !file.empty()) {
        drawAssetPreview(asset::ModelCache::assetsRoot());
        shown = true;
    }
    if (!shown) hintText(tr("Select a file in Assets or a row in a table to see its properties here."));
    ImGui::End();
}

void Editor::openSettingsPage(SettingsPage page) {
    m_settingsOpen = true;
    m_settingsPage = page;
    m_settingsFrontFrames = 3;
}

void Editor::openPreviewPage(PreviewPage page) {
    if (page == PreviewPage::Ui) { // game screens have their own [UI] workspace now
        openUiPanel();
        return;
    }
    m_previewOpen = true;
    m_previewPage = page;
    m_previewFrontFrames = 3;
    if (page == PreviewPage::Cutscene) m_previewCutscenes.load(); // assets/cutscenes/*.cutscene as they are now
}

// [Settings] window: project settings, preferences, modules, tools and shortcuts under one list
void Editor::drawSettingsHub() {
    if (!m_settingsOpen) return;
    // A dialog, not a panel: it floats over the layout (never docks), opens in the middle, stays inside the screen, and Esc closes it
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const f32 font = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(font * 54.0f, vp->WorkSize.x * 0.9f), std::min(font * 34.0f, vp->WorkSize.y * 0.85f)), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2(font * 24.0f, font * 12.0f), ImVec2(vp->WorkSize.x, vp->WorkSize.y));
    if (m_settingsFrontFrames > 0) {
        --m_settingsFrontFrames;
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin(iconTitle(icon::kSettings, "Settings###Settings").c_str(), &m_settingsOpen, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    // Checked before the pages draw: Esc that cancels a text field, a popup or a shortcut being picked is theirs
    if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsAnyItemActive() &&
        !m_commands.recording() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        m_settingsOpen = false;
    const char* settingsNames[] = {tr("Project Settings"), tr("Preferences"), tr("Tools"), tr("Keyboard Shortcuts")};
    const int settingsAt = std::clamp(static_cast<int>(m_settingsPage), 0, 3);
    if (beginListPane("##settingsList", ImGui::GetFontSize() * 10.0f, settingsNames[settingsAt])) {
        const auto entry = [this](const std::string& label, SettingsPage page) {
            if (selectableRow((label + "##" + std::to_string(static_cast<int>(page))).c_str(), m_settingsPage == page)) m_settingsPage = page;
        };
        entry(std::string(tr("Project Settings")) + (m_projectPanel.dirty() ? " *" : ""), SettingsPage::Project);
        entry(tr("Preferences"), SettingsPage::Preferences);
        entry(tr("Tools"), SettingsPage::Tools);
        entry(tr("Keyboard Shortcuts"), SettingsPage::Shortcuts);
    }
    endListPane();
    if (ImGui::BeginChild("##settingsPage")) {
        switch (m_settingsPage) {
        case SettingsPage::Project:
            ImGui::BeginDisabled(m_mode != Mode::Edit);
            m_projectPanel.drawContent(m_project, relativeTo(m_project.directory + MEALKIT_SEP "assets", m_scenePath));
            ImGui::EndDisabled();
            break;
        case SettingsPage::Preferences: m_prefsPanel.drawContent(m_prefs); break;
        case SettingsPage::Tools:
            if (m_tools.empty()) ImGui::TextDisabled("%s", tr("No tools installed"));
            for (const ToolInfo& t : m_tools) {
                ImGui::PushID(t.folder.c_str());
                ImGui::BeginDisabled(t.problem != ToolInfo::Problem::None);
                if (iconButton(icon::kLaunch, tr("Open"))) launchTool(t, m_project.directory);
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextUnformatted((t.version.empty() ? t.name : t.name + "  " + t.version).c_str());
                ImGui::SameLine();
                if (t.problem == ToolInfo::Problem::Protocol) ImGui::TextColored(color::kDanger, "%s", trf("Needs tool protocol %u, this editor has %u", t.protocol, live::kProtocol).c_str());
                else if (t.problem == ToolInfo::Problem::MissingExe) ImGui::TextColored(color::kDanger, "%s", trf("Program not found: %s", t.exe.c_str()).c_str());
                else ImGui::TextDisabled("%s", t.folder.c_str());
                ImGui::PopID();
            }
            ImGui::Separator();
            if (iconButton(icon::kFolderOpen, tr("Open Tools Folder"))) {
                createDirectories(defaultToolsFolder());
                openInExplorer(defaultToolsFolder());
            }
            ImGui::SameLine();
            if (iconButton(icon::kRefresh, tr("Rescan Tools"))) {
                m_tools = findTools(m_toolPaths);
                m_installableTools = notInstalledTools(m_tools);
            }
            break;
        case SettingsPage::Shortcuts: drawShortcutHelp(); break;
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// [Previews] window: models and cutscenes (game screens: the MkUI Designer). Look dev renders only while its page is chosen
void Editor::drawPreviewHub() {
    if (m_previewPage == PreviewPage::Ui) m_previewPage = PreviewPage::LookDev; // saved by an older editor
    m_lookdevOpen = m_previewOpen && m_previewPage == PreviewPage::LookDev;
    if (!m_previewOpen) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 40.0f, ImGui::GetFontSize() * 34.0f), ImGuiCond_FirstUseEver);
    if (m_previewFrontFrames > 0) {
        --m_previewFrontFrames;
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin(iconTitle(icon::kPreview, "Previews###Previews").c_str(), &m_previewOpen)) {
        // Behind another tab (it's open by default, docked with the inspector): no look dev rendering
        m_lookdevOpen = false;
        ImGui::End();
        return;
    }
    if (ImGui::BeginTabBar("##previewPages")) {
        // Follows m_previewPage when a command picks the page
        const auto flagged = [this](const char* label, PreviewPage page) {
            bool chosen = ImGui::BeginTabItem(label, nullptr, m_previewFrontFrames > 0 && m_previewPage == page ? ImGuiTabItemFlags_SetSelected : 0);
            if (chosen) {
                if (m_previewPage != page && m_previewFrontFrames == 0) openPreviewPage(page);
                ImGui::EndTabItem();
            }
        };
        flagged(tr("Look Dev"), PreviewPage::LookDev);
        flagged(tr("Preview Cutscene"), PreviewPage::Cutscene);
        ImGui::EndTabBar();
    }
    if (ImGui::BeginChild("##previewPage")) {
        switch (m_previewPage) {
        case PreviewPage::Ui: break;
        case PreviewPage::LookDev:
            if (m_renderer && m_lookdev) m_lookdev->drawContent(*m_renderer);
            break;
        case PreviewPage::Cutscene:
            ImGui::BeginDisabled(m_mode != Mode::Edit);
            for (u32 i = 0; i < m_previewCutscenes.count(); ++i) {
                const asset::Cutscenes::Cutscene& c = m_previewCutscenes.at(i);
                char label[160];
                std::snprintf(label, sizeof(label), "%s (%.1f s)", c.name.c_str(), c.clip ? static_cast<double>(c.clip->duration) : 0.0);
                if (ImGui::Selectable(label, c.name == m_cutscenePreview, c.clip ? 0 : ImGuiSelectableFlags_Disabled)) previewCutscene(c.name);
            }
            if (m_previewCutscenes.count() == 0) ImGui::TextDisabled("%s", tr("No cutscenes in assets/cutscenes"));
            ImGui::EndDisabled();
            break;
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// Status bar: how many documents differ from their files; clicking lists them with save and revert
void Editor::drawUnsavedStatus() {
    int count = (m_tuningPanel.docDirty(0) ? 1 : 0) + (m_tuningPanel.docDirty(1) ? 1 : 0) + (m_projectPanel.dirty() ? 1 : 0);
    const int tableCount = m_tables ? m_tables->docCount() : 0;
    for (int i = 0; i < tableCount; ++i) count += m_tables->docDirty(i) ? 1 : 0;
    if (count > 0) {
        ImGui::TextColored(color::kWarning, "%s", trf("Unsaved: %d", count).c_str());
        if (ImGui::IsItemClicked()) ImGui::OpenPopup("##unsaved");
        ImGui::SameLine();
    }
    if (!ImGui::BeginPopup("##unsaved")) return;
    if (count == 0) ImGui::TextDisabled("%s", tr("Everything is saved."));
    const auto row = [](const std::string& name, const std::function<void()>& save, const std::function<void()>& revert, const char* revertLabel) {
        ImGui::PushID(name.c_str());
        if (iconButton(icon::kSave, tr("Save"))) save();
        ImGui::SameLine();
        ImGui::BeginDisabled(!revert);
        if (iconButton(icon::kUndo, revertLabel) && revert) revert();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::TextUnformatted(name.c_str());
        ImGui::PopID();
    };
    for (int i = 0; i < 2; ++i)
        if (m_tuningPanel.docDirty(i))
            row(i == 0 ? "game.tuning" : "view.tuning", [this, i] { m_tuningPanel.saveDoc(i); }, [this, i] { m_tuningPanel.revertDoc(i); }, tr("Revert"));
    for (int i = 0; i < tableCount; ++i)
        if (m_tables->docDirty(i))
            row(m_tables->docName(i), [this, i] { m_tables->saveDoc(i); }, [this, i] { m_tables->revertDoc(i); }, tr("Revert"));
    if (m_projectPanel.dirty())
        row(tr("Project Settings"), [this] { m_projectPanel.save(m_project); }, [this] { m_projectPanel.revert(m_project); }, tr("Revert"));
    ImGui::EndPopup();
}

} // namespace mealkit::editor
