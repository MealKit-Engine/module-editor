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

// Debug windows: state graphs, memory, problems and the log page
namespace mealkit::editor {
namespace {

using scene::Entity;

} // namespace

float graphSample(const reflect::ValueInfo& value, const void* data) {
    const std::string text = reflect::formatScalar(value, data);
    if (text == "true") return 1.0f;
    return std::strtof(text.c_str(), nullptr); // false is 0
}

void Editor::updateStateGraphs() {
    if (m_mode != Mode::Play || !m_stateView.type || !m_stateView.data) return;
    const game::Timeline t = m_simDebug ? m_simDebug->timeline() : game::Timeline{};
    if (m_simDebug && t.viewingPast) return; // the recording is replayed: those ticks are already sampled
    for (StateGraph& g : m_graphs) {
        const u32 tick = m_simDebug ? t.live : (g.sampled ? g.lastTick + 1 : 0);
        if (m_simDebug && g.sampled && tick == g.lastTick) continue; // paused, or a frame without a tick
        if (g.sampled && tick < g.lastTick) { // a new play
            g.samples.clear();
            g.ticks.clear();
            g.next = 0;
        }
        const reflect::ValueInfo* value = nullptr;
        void* data = nullptr;
        if (!reflect::resolvePath(*m_stateView.type, const_cast<void*>(m_stateView.data), g.path, value, data)) continue;
        const float sample = graphSample(*value, data);
        if (g.samples.size() < kGraphSamples) {
            g.samples.push_back(sample);
            g.ticks.push_back(tick);
        } else {
            g.samples[g.next] = sample;
            g.ticks[g.next] = tick;
        }
        g.next = (g.next + 1) % kGraphSamples;
        g.sampled = true;
        g.lastTick = tick;
    }
}

void Editor::watchStatePath(const std::string& path) {
    for (const StateGraph& g : m_graphs)
        if (g.path == path) return;
    m_graphs.push_back({path, {}, {}, 0, false, 0});
}

void Editor::drawStateGraphs() {
    if (!sectionHeader(tr("Graphs"), m_graphs.empty() ? 0 : ImGuiTreeNodeFlags_DefaultOpen)) return;
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
    const bool enter = ImGui::InputTextWithHint("##graphPath", tr("Field path, such as tick"), m_graphPath, sizeof(m_graphPath), ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    const reflect::ValueInfo* value = nullptr;
    void* data = nullptr;
    const bool valid = reflect::resolvePath(*m_stateView.type, const_cast<void*>(m_stateView.data), m_graphPath, value, data) && !reflect::formatScalar(*value, data).empty();
    ImGui::BeginDisabled(!valid);
    if (iconButton(icon::kAdd, tr("Add Graph")) || (enter && valid)) {
        watchStatePath(m_graphPath);
        m_graphPath[0] = 0;
    }
    ImGui::EndDisabled();
    if (m_graphs.empty()) ImGui::TextDisabled("%s", tr("Or right-click a number below: Watch as Graph"));
    const game::Timeline t = m_simDebug ? m_simDebug->timeline() : game::Timeline{};
    int remove = -1;
    for (size_t i = 0; i < m_graphs.size(); ++i) {
        const StateGraph& g = m_graphs[i];
        ImGui::PushID(static_cast<int>(i));
        const size_t count = g.samples.size();
        const size_t offset = count < kGraphSamples ? 0 : g.next;
        // The value at the tick on screen: the newest one, or the one recorded at a past tick being viewed
        size_t shown = count ? (g.next + count - 1) % count : 0;
        bool marker = false;
        if (m_simDebug && t.viewingPast)
            for (size_t k = 0; k < count; ++k)
                if (g.ticks[k] == t.view) {
                    shown = k;
                    marker = true;
                }
        char overlay[64] = {};
        if (count) std::snprintf(overlay, sizeof(overlay), "%g  (tick %u)", static_cast<double>(g.samples[shown]), static_cast<unsigned>(g.ticks[shown]));
        ImGui::PlotLines("##plot", g.samples.data(), static_cast<int>(count), static_cast<int>(offset), overlay, FLT_MAX, FLT_MAX,
                         ImVec2(ImGui::GetContentRegionAvail().x * 0.7f, ImGui::GetFontSize() * 3.0f));
        if (marker && count > 1) { // where the viewed past tick is along the line
            const size_t position = (shown + count - offset) % count;
            const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
            const f32 x = lo.x + (hi.x - lo.x) * static_cast<f32>(position) / static_cast<f32>(count - 1);
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), ImGui::GetColorU32(color::kWarning), 1.5f);
        }
        ImGui::SameLine();
        ImGui::TextUnformatted(g.path.c_str());
        ImGui::SameLine();
        if (iconButton(icon::kRemove, tr("Remove"))) remove = static_cast<int>(i);
        ImGui::PopID();
    }
    if (remove >= 0) m_graphs.erase(m_graphs.begin() + remove);
}

void Editor::drawWatches() {
    if (!sectionHeader(tr("Watch"), ImGuiTreeNodeFlags_DefaultOpen)) return;
    if (m_watches.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", tr("Right-click a field below: Pin to Watch"));
        ImGui::PopStyleColor();
        return;
    }
    int remove = -1;
    if (ImGui::BeginTable("##watches", 3, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupColumn(tr("Name"), ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn(tr("Value"), ImGuiTableColumnFlags_WidthStretch, 0.55f);
        ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        for (size_t i = 0; i < m_watches.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(m_watches[i].c_str());
            if (ImGui::BeginPopupContextItem("##watchRow")) {
                if (ImGui::MenuItem(tr("Watch as Graph"))) watchStatePath(m_watches[i]);
                if (ImGui::MenuItem(tr("Remove"))) remove = static_cast<int>(i);
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            const reflect::ValueInfo* value = nullptr;
            void* data = nullptr;
            const bool found = reflect::resolvePath(*m_stateView.type, const_cast<void*>(m_stateView.data), m_watches[i], value, data);
            const std::string text = found ? reflect::formatScalar(*value, data) : std::string();
            if (!found) ImGui::TextDisabled("%s", tr("(not found)"));
            else if (text.empty()) ImGui::TextDisabled("%s", tr("(not a single value)"));
            else ImGui::TextUnformatted(text.c_str());
            ImGui::TableNextColumn();
            if (iconButton(icon::kRemove, tr("Remove"))) remove = static_cast<int>(i);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (remove >= 0) {
        m_watches.erase(m_watches.begin() + remove);
        savePanelState();
    }
}

std::pair<bool*, int*> Editor::debugWindow(DebugPage page) {
    switch (page) {
    case DebugPage::Log: return {&m_consoleOpen, &m_consoleFront};
    case DebugPage::Build: return {&m_buildOutputOpen, &m_buildOutputFront};
    case DebugPage::Performance: return {&m_profilerOpen, &m_profilerFront};
    case DebugPage::Memory: return {&m_memoryOpen, &m_memoryFront};
    case DebugPage::Sound: return {&m_soundMonitorOpen, &m_soundMonitorFront};
    case DebugPage::State: return {&m_simStateOpen, &m_simStateFront};
    case DebugPage::Tests: return {&m_testsOpen, &m_testsFront};
    case DebugPage::Balance: return {&m_balanceOpen, &m_balanceFront};
    }
    return {&m_consoleOpen, &m_consoleFront};
}

void Editor::openDebugPage(DebugPage page) {
    const auto [open, front] = debugWindow(page);
    *open = true;
    *front = 3;
}

void Editor::toggleDebugPage(DebugPage page) {
    const auto [open, front] = debugWindow(page);
    if (*open) *open = false;
    else openDebugPage(page);
}

void Editor::drawDebugPageBody(DebugPage page) {
    switch (page) {
    case DebugPage::Log: drawLogPage(); break;
    case DebugPage::Build: {
        BuildKind request = BuildKind::GameCode;
        if (m_buildPanel.drawContent(m_mode == Mode::Edit, m_project, m_time, &request)) startBuild(request);
        break;
    }
    case DebugPage::Performance: {
        // Off shows the real frame cost instead of the monitor refresh interval
        bool vsync = m_renderer->vsync();
        if (checkbox(tr("Vertical Sync"), &vsync)) m_renderer->setVsync(vsync);
        // Only when RenderDoc/PIX was loaded with --gpu-capture
        if (const char* tool = rhi::gpuCaptureTool()) {
            ImGui::SameLine();
            if (iconButton(icon::kCamera, trf("GPU Capture (%s)", tool).c_str())) captureGpuFrame();
        }
        m_perfPanel.drawContent();
        break;
    }
    case DebugPage::Memory: drawMemoryPage(); break;
    case DebugPage::Sound:
        if (m_audio && m_soundPanel) m_soundPanel->drawMonitor(*m_audio);
        break;
    case DebugPage::State: drawState(); break;
    case DebugPage::Tests: m_testsPanel.drawContent(m_project); break;
    case DebugPage::Balance: m_balancePanel.drawContent(m_project); break;
    }
}

// One debug window. A layout file from before it existed puts it beside the console, or beside [Assets]
void Editor::drawDebugWindow(DebugPage page, const std::string& title, bool* open, int* front) {
    if (!*open) return;
    // The simulation state goes behind the inspector (it takes that place during play), the rest beside the console
    ImGuiWindow* dock = page == DebugPage::Log ? nullptr : ImGui::FindWindowByName(page == DebugPage::State ? "Inspector###Data" : "Console###Console");
    if (!dock || !dock->DockId) dock = ImGui::FindWindowByName("Assets###Assets");
    if (dock && dock->DockId) ImGui::SetNextWindowDockID(dock->DockId, ImGuiCond_FirstUseEver);
    if (*front > 0) {
        --*front;
        ImGui::SetNextWindowFocus();
    }
    if (ImGui::Begin(title.c_str(), open)) drawDebugPageBody(page);
    ImGui::End();
}

// Build output has one home, its own window
void Editor::showBuildOutput() {
    m_buildOutputOpen = true;
    m_buildOutputFront = 3;
}

// Memory tags (core/Memory.h): bytes now and peak per engine module, allocation calls since start
void Editor::drawMemoryPage() {
    ImGui::TextDisabled("%s", tr("Memory counted by engine module tags. Process total is in the Profiler window."));
    if (!ImGui::BeginTable("##memTags", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp)) return;
    ImGui::TableSetupColumn(tr("Tag"));
    ImGui::TableSetupColumn(tr("Now"));
    ImGui::TableSetupColumn(tr("Peak"));
    ImGui::TableSetupColumn(tr("Allocations"));
    ImGui::TableHeadersRow();
    const auto mb = [](u64 bytes) { return static_cast<double>(bytes) / 1048576.0; };
    u64 total = 0, totalPeak = 0;
    for (u32 i = 0; i < mem::tagCount(); ++i) {
        const mem::Tag tag{static_cast<u16>(i)};
        const mem::TagStats s = mem::stats(tag);
        total += s.bytes;
        totalPeak += s.peak;
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(mem::tagName(tag)); // tag names are code identifiers, not translated
        ImGui::TableNextColumn();
        ImGui::Text("%.2f MB", mb(s.bytes));
        ImGui::TableNextColumn();
        ImGui::Text("%.2f MB", mb(s.peak));
        ImGui::TableNextColumn();
        ImGui::Text("%llu", static_cast<unsigned long long>(s.allocations));
    }
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    ImGui::TextUnformatted(tr("Total"));
    ImGui::TableNextColumn();
    ImGui::Text("%.2f MB", mb(total));
    ImGui::TableNextColumn();
    ImGui::Text("%.2f MB", mb(totalPeak));
    ImGui::EndTable();
}

// Gathers problems twice a second: missing models, models over budget, and row references in tables, tuning and scene objects
void Editor::updateProblems(f64 dt) {
    m_problemTimer += dt;
    if (m_problemTimer < 0.5) return;
    m_problemTimer = 0.0;
    m_problems.clear();
    if (!m_buildPanel.running() && !m_buildPanel.cancelled() && !m_buildPanel.succeeded()) { // build errors stay until the next build passes
        int shown = 0;
        for (const BuildDiagnostic& diag : m_buildPanel.diagnostics()) {
            if (!diag.error || ++shown > 50) continue;
            Problem problem;
            problem.text = trf("Build: %s(%d) %s", fileName(diag.file).c_str(), diag.line, diag.message.c_str());
            problem.file = diag.file;
            problem.line = diag.line;
            m_problems.push_back(std::move(problem));
        }
    }
    m_badges.clear();
    m_differsFromDefault.clear();
    for (const Entity& e : m_scene.entities) { // field changes from the kind's defaults
        const reflect::TypeInfo* type = entityType(e);
        if (!type || type->fields.empty()) continue;
        const reflect::TextFields defaults = scene::defaultFields(*type);
        for (const auto& field : e.fields)
            if (std::find(defaults.begin(), defaults.end(), field) == defaults.end()) {
                m_differsFromDefault.insert(e.id);
                break;
            }
    }

    const std::string root = asset::ModelCache::assetsRoot();
    std::set<std::string> seen;
    for (const Entity& e : m_scene.entities) {
        if (e.model.empty()) continue;
        const bool first = seen.insert(e.model).second; // one list line per model, a badge on every object using it
        std::string native = e.model;
        native = nativePath(native);
        if (!fileExists(root + MEALKIT_SEP + native) && !fileExists(e.model)) {
            std::string text = trf("Missing model: %s (%s)", e.model.c_str(), e.name.c_str());
            m_badges[e.id] = {true, text};
            if (first) m_problems.push_back({true, std::move(text), DataPage::Sounds, -1, e.id});
            continue;
        }
        const asset::Model* model = m_models ? m_models->get(e.model) : nullptr;
        if (!model) continue;
        for (const std::string& over : model->budgetProblems) {
            std::string text = trf("Over budget: %s: %s", e.model.c_str(), over.c_str());
            m_badges[e.id] = {false, text};
            if (first) m_problems.push_back({false, std::move(text), DataPage::Sounds, -1, e.id});
        }
    }

    // Required fields: tuning and scene objects
    std::vector<std::string> required;
    if (const reflect::View tuning = m_tuningPanel.tuning(); tuning.type) collectRequired(*tuning.type, tuning.data, "game.tuning: ", required);
    for (std::string& text : required) m_problems.push_back({true, std::move(text), DataPage::Tuning, 0, 0});
    for (const Entity& e : m_scene.entities) {
        const reflect::TypeInfo* type = entityType(e);
        if (!type || type->fields.empty()) continue;
        reflect::Instance instance(*type);
        reflect::fromText(*type, instance.data(), e.fields);
        required.clear();
        collectRequired(*type, instance.data(), e.name + ": ", required);
        for (std::string& text : required) {
            m_badges[e.id] = {true, text};
            m_problems.push_back({true, std::move(text), DataPage::Sounds, -1, e.id});
        }
    }

    required.clear();
    if (m_uiPanel) m_uiPanel->collectBindingProblems(m_mode == Mode::Edit ? nullptr : m_gameUi, required);
    for (const std::string& text : required) m_problems.push_back({false, trf("UI binding has no field: %s", text.c_str()), DataPage::Sounds, -1, 0});

    readComposition();
    for (const std::string& text : m_composition.errors) m_problems.push_back({true, text, DataPage::Composition, 0, 0});

    const data::TableIndexList& index = rowIndex();
    if (index.empty()) return; // no tables panel, or no tables open
    std::vector<std::pair<int, std::string>> tableProblems;
    m_tables->collectProblems(tableProblems);
    for (auto& [doc, text] : tableProblems) m_problems.push_back({true, std::move(text), DataPage::Table, doc, 0});
    std::vector<std::string> found;
    m_tuningPanel.resolveRows(index, &found);
    for (std::string& text : found) m_problems.push_back({true, std::move(text), DataPage::Tuning, 0, 0});
    for (const Entity& e : m_scene.entities) {
        const reflect::TypeInfo* type = entityType(e);
        if (!type || type->fields.empty() || !m_gameTypes) continue;
        reflect::Instance instance(*type);
        reflect::fromText(*type, instance.data(), e.fields);
        found.clear();
        data::resolveRows(*type, instance.data(), index, &found, fileName(m_scenePath) + " " + e.name + ": ");
        for (std::string& text : found) {
            m_badges[e.id] = {true, text};
            m_problems.push_back({true, std::move(text), DataPage::Sounds, -1, e.id});
        }
    }
}

// Log page: level filters, search and the lines. What is wrong right now reaches the lines too (logNewProblems), so the Warnings
// and Errors filters cover it
void Editor::drawLogPage() {
    m_logPanel.drawFilters();
    m_logPanel.drawLines();
}

void Editor::logNewProblems() {
    std::set<std::string> now;
    for (const Problem& p : m_problems) {
        now.insert(p.text);
        if (m_problemsLogged.count(p.text)) continue;
        if (p.error) MEALKIT_ERROR("%s", p.text.c_str());
        else MEALKIT_WARN("%s", p.text.c_str());
    }
    m_problemsLogged = std::move(now); // fixed and broken again later: logged again
}

void Editor::drawProblems() {
    const f32 row = ImGui::GetTextLineHeightWithSpacing();
    const f32 padding = ImGui::GetFontSize() * 0.3f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(1.0f, 1.0f, 1.0f, 0.03f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(padding, padding));
    const bool open = ImGui::BeginChild("##problems", ImVec2(0.0f, row * std::min<f32>(static_cast<f32>(m_problems.size()), 5.0f) + padding * 2.0f), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_ResizeY);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (open) {
        for (size_t i = 0; i < m_problems.size(); ++i) {
            const Problem& p = m_problems[i];
            ImGui::PushID(static_cast<int>(i));
            ImGui::PushStyleColor(ImGuiCol_Text, p.error ? color::kDanger : color::kWarning);
            const bool clicked = ImGui::Selectable((std::string(p.error ? icon::kError : icon::kWarning) + "  " + p.text).c_str());
            ImGui::PopStyleColor();
            if (clicked) { // copied first: opening a page must not depend on the list staying the same
                const u32 entity = p.entity;
                const DataPage page = p.page;
                const int doc = p.doc;
                if (!p.file.empty()) {
                    const bool absolute = isAbsolutePath(p.file) || p.file[0] == '\\';
                    openInCodeEditor(m_buildPanel.codeEditor(), absolute ? p.file : m_buildPanel.projectDirectory() + MEALKIT_SEP + p.file, p.line);
                } else if (entity != 0) {
                    m_selected = entity; // the object is fixed in MkRender
                } else if (doc >= 0) {
                    openDataPage(page, doc);
                }
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

} // namespace mealkit::editor
