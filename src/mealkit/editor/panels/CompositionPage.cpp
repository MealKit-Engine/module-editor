#include "mealkit/editor/app/Editor.h"
#include "mealkit/editor/builds/SharedBuild.h"
#include "mealkit/editor/app/EditorColors.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/core/Log.h"
#include "mealkit/data/Tables.h"
#include "mealkit/platform/Paths.h"

#include <imgui.h>

#include <algorithm>

// The [Data] Composition page (engine docs/MODULES.md "Composition"): which systems each kind has (read only here), the
// order they step (changed with the arrows, written to assets/game.compose) and what the match would refuse
namespace mealkit::editor {
namespace {

constexpr const char* kFlowTable = "tables/flow.table";

// "system.event" or "system.action" names of the systems the composition uses
std::vector<std::string> names(const std::vector<systems::Info>& list, const systems::Composition& composition, bool actions) {
    std::vector<std::string> out;
    for (const systems::Info& info : list) {
        const bool used = std::any_of(composition.kinds.begin(), composition.kinds.end(), [&](const systems::Composition::Kind& k) {
            return std::any_of(k.uses.begin(), k.uses.end(), [&](const systems::Composition::Use& u) { return u.system == info.name; });
        });
        if (!used) continue;
        for (const char* name : actions ? info.actions : info.events) out.push_back(std::string(info.name) + "." + name);
    }
    return out;
}

} // namespace

void Editor::readComposition() {
    CompositionState& state = m_composition;
    const std::string root = asset::ModelCache::assetsRoot();
    state.path = root + MEALKIT_SEP "game.compose";
    state.errors.clear();
    state.froms.clear();
    state.data = {};
    state.dirty = false;
    state.present = !root.empty() && readTextFile(state.path, state.source);
    if (!state.present) return;
    if (!systems::parseComposition(state.source, "game.compose", state.data, state.errors)) return;

    // Flow rows as saved (the match reads the file)
    std::vector<const systems::FlowRow*> rows;
    data::TableData table;
    if (m_tableList)
        for (const reflect::TableInfo& info : *m_tableList)
            if (std::strcmp(info.path, kFlowTable) == 0 && std::strcmp(info.rowType->name, "FlowRow") == 0)
                data::loadTableData(*info.rowType, root + MEALKIT_SEP + kFlowTable, table);
    for (const reflect::Instance& row : table.rows) {
        rows.push_back(static_cast<const systems::FlowRow*>(row.data()));
        const std::string& from = rows.back()->from;
        if (!from.empty() && std::find(state.froms.begin(), state.froms.end(), from) == state.froms.end()) state.froms.push_back(from);
    }

    if (!m_systems) return; // no game code yet: nothing to check against
    systems::Runner::check(*m_systems, state.data, rows, table.ids, state.errors);
    if (!state.errors.empty() && !hasCompiler())
        state.errors.push_back(tr("This game code may be older than the project: ask a programmer to publish a new one."));
}

std::vector<std::string> Editor::pickList(const std::string& name) const {
    if (name == "flow.from") return m_composition.froms;
    if (!m_systems) return {};
    if (name == "flow.when") return names(*m_systems, m_composition.data, false);
    if (name == "flow.run") return names(*m_systems, m_composition.data, true);
    return {};
}

void Editor::drawCompositionPage(bool editing) {
    if (m_composition.dirty) readComposition();
    CompositionState& state = m_composition;
    if (!state.present) {
        ImGui::TextDisabled("%s", tr("This project has no assets/game.compose."));
        return;
    }
    if (!m_systems) ImGui::TextDisabled("%s", tr("Load the game code to check the composition."));
    // A mistake with one obvious fix gets a button that writes it (the order is the only thing the editor edits here)
    std::vector<std::string> fixed = state.data.order;
    bool fix = false;
    int errorId = 0;
    for (const std::string& error : state.errors) {
        ImGui::PushStyleColor(ImGuiCol_Text, color::kDanger);
        ImGui::TextWrapped("%s", error.c_str());
        ImGui::PopStyleColor();
        const size_t open = error.find('\''), close = open == std::string::npos ? open : error.find('\'', open + 1);
        if (close == std::string::npos) continue;
        const std::string name = error.substr(open + 1, close - open - 1);
        const bool missing = error.find("is used but missing from the order") != std::string::npos;
        const bool unused = error.find("is in the order but no kind uses it") != std::string::npos;
        if (!missing && !unused) continue;
        ImGui::PushID(errorId++);
        ImGui::BeginDisabled(!editing);
        if (ImGui::SmallButton(missing ? tr("Add to the order") : tr("Remove from the order"))) {
            fix = true;
            if (missing) { // before `flow`, whose rows see this tick's events
                const auto flow = std::find(fixed.begin(), fixed.end(), "flow");
                fixed.insert(flow, name);
            } else {
                std::erase(fixed, name);
            }
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    if (fix) {
        if (writeTextFile(state.path, systems::withOrder(state.source, fixed))) state.dirty = true;
        else MEALKIT_ERROR("Cannot write %s", state.path.c_str());
        return;
    }

    ImGui::SeparatorText(tr("Kinds"));
    for (const systems::Composition::Kind& kind : state.data.kinds) {
        std::string uses;
        for (const systems::Composition::Use& use : kind.uses) {
            uses += (uses.empty() ? "" : ", ") + use.system;
            for (const auto& [field, value] : use.settings) uses += " (" + field + " " + value + ")";
        }
        ImGui::Bullet(); // wraps: the [Data] window is often narrow
        ImGui::TextWrapped("%s: %s", kind.name.c_str(), uses.c_str());
    }

    ImGui::SeparatorText(tr("Step order"));
    std::vector<std::string> order = state.data.order;
    size_t from = order.size(), to = order.size();
    ImGui::BeginDisabled(!editing);
    for (size_t i = 0; i < order.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) from = i, to = i - 1;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(i + 1 == order.size());
        if (ImGui::ArrowButton("##down", ImGuiDir_Down)) from = i, to = i + 1;
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(order[i] == "flow" ? tr("flow (event rows)") : order[i].c_str());
        ImGui::PopID();
    }
    ImGui::EndDisabled();
    if (from < order.size()) {
        std::swap(order[from], order[to]);
        if (writeTextFile(state.path, systems::withOrder(state.source, order))) state.dirty = true;
        else MEALKIT_ERROR("Cannot write %s", state.path.c_str());
    }
}

} // namespace mealkit::editor
