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

// The [Data], [Settings] and [Previews] windows and the unsaved documents list
namespace mealkit::editor {
namespace {

constexpr const char* kDataWindow = "Data###Data";

} // namespace

const data::TableIndexList& Editor::rowIndex() const {
    static const data::TableIndexList kNone;
    return m_tables ? m_tables->index() : kNone;
}

void Editor::openDataPage(DataPage page, int index) {
    m_dataOpen = true;
    m_dataPage = page;
    m_dataIndex = index;
    m_dataFrontFrames = 3;
    if (page == DataPage::Table && m_tables) m_tables->setCurrent(index);
}

void Editor::toggleDataPage(DataPage page, int index) {
    if (m_dataOpen && m_dataPage == page && (page == DataPage::Table || m_dataIndex == index)) m_dataOpen = false;
    else openDataPage(page, page == DataPage::Table && m_tables ? m_tables->current() : index);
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
    if (!m_dataOpen) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 62.0f, ImGui::GetFontSize() * 36.0f), ImGuiCond_FirstUseEver);
    if (m_dataFrontFrames > 0) {
        --m_dataFrontFrames;
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin(iconTitle(icon::kData, kDataWindow).c_str(), &m_dataOpen)) {
        ImGui::End();
        return;
    }
    m_dataFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);

    // ---- Left: every data document, with unsaved marks
    std::string dataCurrent;
    switch (m_dataPage) {
    case DataPage::Tuning: dataCurrent = std::string(tr("Tuning")) + " \xE2\x80\xBA " + (m_dataIndex == 0 ? tr("Game") : tr("Display")); break;
    case DataPage::Table: dataCurrent = m_tables && m_dataIndex < m_tables->docCount() ? m_tables->docName(m_dataIndex) : std::string(tr("Tables")); break;
    case DataPage::Feedback: dataCurrent = tr("Feedback"); break;
    case DataPage::Effects: dataCurrent = tr("Effects"); break;
    case DataPage::Sounds: dataCurrent = tr("Sounds"); break;
    case DataPage::Composition: dataCurrent = tr("Composition"); break;
    }
    const f32 dataListWidth = ImGui::GetFontSize() * 15.0f;
    // Folded, undo and redo sit on the same row as the list menu instead of a row of their own
    const bool dataFolded = listPaneFolded("##dataList", dataListWidth);
    const f32 stepWidth = (ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x) * 2.0f;
    if (beginListPane("##dataList", dataListWidth, dataCurrent.c_str(), dataFolded ? stepWidth : 0.0f)) {
        auto entry = [this](const std::string& label, DataPage page, int index, bool dirty) {
            const std::string text = label + (dirty ? " *" : "") + "##" + std::to_string(static_cast<int>(page)) + "_" + std::to_string(index);
            if (selectableRow(text.c_str(), m_dataPage == page && m_dataIndex == index)) openDataPage(page, index);
        };
        ImGui::SeparatorText(tr("Tuning"));
        entry(tr("Game"), DataPage::Tuning, 0, m_tuningPanel.docDirty(0));
        entry(tr("Display"), DataPage::Tuning, 1, m_tuningPanel.docDirty(1));
        if (m_tables) {
            ImGui::SeparatorText(tr("Tables"));
            for (int i = 0; i < m_tables->docCount(); ++i) entry(m_tables->docName(i), DataPage::Table, i, m_tables->docDirty(i));
            if (m_tables->docCount() == 0) ImGui::TextDisabled("%s", tr("Tables appear when the game code is loaded (MEALKIT_TABLE)."));
        }
        if (projectHas("feedback") || (m_audio && projectHas("audio"))) ImGui::SeparatorText(tr("Reactions"));
        if (projectHas("feedback")) {
            entry(tr("Feedback"), DataPage::Feedback, 0, false);
            entry(tr("Effects"), DataPage::Effects, 0, false);
        }
        if (m_audio && projectHas("audio")) entry(tr("Sounds"), DataPage::Sounds, 0, false);
        if (m_composition.present) {
            ImGui::SeparatorText(tr("Rules"));
            entry(tr("Composition"), DataPage::Composition, 0, false);
        }
    }
    endListPane();
    const auto stepButtons = [this] {
        ImGui::BeginDisabled(!dataCanStep(true));
        if (iconButton(icon::kUndo, tr("Undo"))) dataStep(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!dataCanStep(false));
        if (iconButton(icon::kRedo, tr("Redo"))) dataStep(false);
        ImGui::EndDisabled();
    };
    if (dataFolded) {
        ImGui::SameLine();
        stepButtons();
    }

    // ---- Right: the chosen document
    if (ImGui::BeginChild("##dataPage")) {
        if (!dataFolded) stepButtons();
        const bool filterable = m_dataPage != DataPage::Sounds && m_dataPage != DataPage::Tuning && m_dataPage != DataPage::Composition;
        if (filterable) { // find (Tuning has its own search) a field by name: the rows that don't match are hidden
            if (!dataFolded) ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##dataFilter", tr("Find a field"), m_dataFilter, sizeof(m_dataFilter));
        }
        setFieldFilter(filterable ? m_dataFilter : nullptr);
        switch (m_dataPage) {
        case DataPage::Tuning:
            m_tuningPanel.drawContent(m_dataIndex, m_mode == Mode::Play, m_playPlayers > 1, rowIndex());
            break;
        case DataPage::Table:
            if (m_tables) m_tables->drawContent(m_dataIndex, m_window->nativeHandle(), editing);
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
        setFieldFilter(nullptr);
    }
    ImGui::EndChild();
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
