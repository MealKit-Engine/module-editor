#include "mealkit/editor/panels/LogPanel.h"

#include "mealkit/editor/play/CodeLink.h"
#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Strings.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <vector>

namespace mealkit::editor {
namespace {

constexpr size_t kMaxEntries = 5000;
LogPanel* g_panel = nullptr; // the log sink is a function pointer, so one window is held globally

const ImVec4 kColors[3] = {ImVec4(0.80f, 0.80f, 0.80f, 1.0f), ImVec4(0.95f, 0.80f, 0.35f, 1.0f),
                           ImVec4(1.0f, 0.45f, 0.40f, 1.0f)};

bool contains(const std::string& text, const char* needle) {
    if (!needle[0]) return true;
    const size_t n = strlen(needle);
    for (size_t i = 0; i + n <= text.size(); ++i)
        if (std::equal(needle, needle + n, text.data() + i, [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
            }))
            return true;
    return false;
}

} // namespace

LogPanel::LogPanel() {
    g_panel = this;
    log::setSink(&LogPanel::sink);
}

LogPanel::~LogPanel() {
    log::setSink(nullptr);
    g_panel = nullptr;
}

void LogPanel::sink(log::Level level, double seconds, const char* message) {
    LogPanel* p = g_panel;
    if (!p) return;
    std::lock_guard<std::mutex> guard(p->m_lock);
    if (p->m_entries.size() >= kMaxEntries) {
        --p->m_counts[static_cast<int>(p->m_entries.front().level)];
        p->m_entries.pop_front();
        ++p->m_dropped;
    }
    p->m_entries.push_back({level, seconds, message});
    ++p->m_counts[static_cast<int>(level)];
    p->m_added = true;
}

void LogPanel::drawFilters() {
    std::lock_guard<std::mutex> guard(m_lock);
    // Level filters: icon and count, filled when shown
    const char* names[3] = {tr("Info"), tr("Warnings"), tr("Errors")};
    const char* glyphs[3] = {icon::kInfo, icon::kWarning, icon::kError};
    for (int i = 0; i < 3; ++i) {
        if (i > 0) ImGui::SameLine(0.0f, 2.0f);
        ImVec4 text = kColors[i];
        if (!m_show[i]) text.w = 0.45f;
        ImGui::PushStyleColor(ImGuiCol_Text, text);
        ImGui::PushStyleColor(ImGuiCol_Button, m_show[i] ? ImGui::GetStyleColorVec4(ImGuiCol_FrameBg) : ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
        char label[96];
        snprintf(label, sizeof(label), "%s  %u###level%d", glyphs[i], m_counts[i], i);
        if (ImGui::Button(label)) m_show[i] = !m_show[i];
        ImGui::PopStyleColor(2);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", names[i]);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-(ImGui::GetFrameHeight() * 2.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f));
    ImGui::InputTextWithHint("##search", (std::string(icon::kSearch) + "  " + tr("Search")).c_str(), m_search, sizeof(m_search));
    ImGui::SameLine();
    if (iconButton(icon::kTrash, tr("Clear"))) {
        m_dropped += m_entries.size();
        m_selAnchor = m_selEnd = -1;
        m_entries.clear();
        for (u32& c : m_counts) c = 0;
    }
    ImGui::SameLine();
    if (iconButton(icon::kSettings, tr("Console options"))) ImGui::OpenPopup("##consoleOptions");
    if (ImGui::BeginPopup("##consoleOptions")) {
        checkbox(tr("Collapse repeated messages"), &m_group);
        checkbox(tr("Clear on Play"), &m_clearOnPlay);
        ImGui::EndPopup();
    }
}

void LogPanel::copySelection() {
    if (m_selAnchor < 0) return;
    const i64 first = static_cast<i64>(m_dropped);
    const i64 lo = std::max(std::min(m_selAnchor, m_selEnd) - first, i64(0));
    const i64 hi = std::min(std::max(m_selAnchor, m_selEnd) - first, static_cast<i64>(m_entries.size()) - 1);
    std::string text;
    for (i64 i = lo; i <= hi; ++i) {
        const Entry& e = m_entries[static_cast<size_t>(i)];
        if (!m_show[static_cast<int>(e.level)] || !contains(e.message, m_search)) continue;
        text += e.message;
        text += '\n';
    }
    ImGui::SetClipboardText(text.c_str());
}

void LogPanel::drawLines() {
    std::lock_guard<std::mutex> guard(m_lock);
    std::vector<u32> rows;
    std::vector<u32> counts; // per row, when collapsing
    rows.reserve(m_entries.size());
    std::unordered_map<std::string, size_t> firstRow;
    for (u32 i = 0; i < m_entries.size(); ++i) {
        const Entry& e = m_entries[i];
        if (!m_show[static_cast<int>(e.level)] || !contains(e.message, m_search)) continue;
        if (m_group) {
            const auto [it, added] = firstRow.emplace(std::to_string(static_cast<int>(e.level)) + e.message, rows.size());
            if (!added) {
                rows[it->second] = i; // the newest one stands for the group
                ++counts[it->second];
                continue;
            }
            counts.push_back(1);
        }
        rows.push_back(i);
    }
    if (ImGui::BeginChild("##lines", ImVec2(0, 0), ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar)) {
        // Lines are selected by dragging over them (whole lines, like a terminal's line mode); a click without a drag on
        // "file(line)" still opens the file
        const i64 first = static_cast<i64>(m_dropped);
        if (m_selAnchor >= 0 && (m_selAnchor < first || m_selEnd < first)) m_selAnchor = m_selEnd = -1; // scrolled out of the buffer
        const i64 selMin = std::min(m_selAnchor, m_selEnd), selMax = std::max(m_selAnchor, m_selEnd);
        const ImVec2 mouse = ImGui::GetMousePos();
        const bool hoveredChild = ImGui::IsWindowHovered();
        const f32 width = std::max(ImGui::GetContentRegionAvail().x, ImGui::GetWindowWidth());
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImU32 selColor = ImGui::GetColorU32(ImGuiCol_TextSelectedBg);
        i64 clickedRow = -1;
        ImGuiListClipper clipper;
        clipper.Begin(static_cast<int>(rows.size()));
        while (clipper.Step()) {
            for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                const Entry& e = m_entries[rows[r]];
                const i64 id = first + static_cast<i64>(rows[r]);
                const ImVec2 rowMin = ImGui::GetCursorScreenPos();
                const f32 rowHeight = ImGui::GetTextLineHeightWithSpacing();
                if (m_selAnchor >= 0 && id >= selMin && id <= selMax)
                    draw->AddRectFilled(ImVec2(ImGui::GetWindowPos().x, rowMin.y), ImVec2(ImGui::GetWindowPos().x + width, rowMin.y + rowHeight), selColor);
                const bool overRow = hoveredChild && mouse.y >= rowMin.y && mouse.y < rowMin.y + rowHeight;
                if (overRow && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
                    clickedRow = id;
                    if (ImGui::GetIO().KeyShift && m_selAnchor >= 0) m_selEnd = id;
                    else m_selAnchor = m_selEnd = id;
                    m_selecting = true;
                }
                if (m_selecting && ImGui::IsMouseDown(ImGuiMouseButton_Left) && mouse.y >= rowMin.y && mouse.y < rowMin.y + rowHeight) m_selEnd = id;
                if (overRow && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && !(id >= selMin && id <= selMax && m_selAnchor >= 0)) m_selAnchor = m_selEnd = id;
                ImGui::TextDisabled("%8.3f", e.seconds);
                ImGui::SameLine();
                ImGui::PushStyleColor(ImGuiCol_Text, kColors[static_cast<int>(e.level)]);
                ImGui::TextUnformatted(e.message.c_str());
                ImGui::PopStyleColor();
                if (m_group && counts[static_cast<size_t>(r)] > 1) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("x%u", counts[static_cast<size_t>(r)]);
                }
                FileLine at;
                if (ImGui::IsItemHovered() && parseFileLine(e.message, &at)) {
                    ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) && m_selAnchor == m_selEnd && m_selAnchor == id &&
                        ImGui::GetMouseDragDelta(ImGuiMouseButton_Left).y == 0.0f)
                        openInCodeEditor(m_codeEditor, at.file, at.line);
                }
            }
        }
        // Dragging past the top or bottom edge scrolls
        if (m_selecting && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const f32 top = ImGui::GetWindowPos().y, bottom = top + ImGui::GetWindowHeight();
            const f32 step = ImGui::GetTextLineHeightWithSpacing();
            if (mouse.y < top) ImGui::SetScrollY(ImGui::GetScrollY() - step);
            else if (mouse.y > bottom) ImGui::SetScrollY(ImGui::GetScrollY() + step);
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_selecting = false;
        // A click below the last line clears the selection
        if (clickedRow < 0 && hoveredChild && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !ImGui::GetIO().KeyShift) m_selAnchor = m_selEnd = -1;
        if (m_selAnchor >= 0 && ImGui::IsWindowFocused() && ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_C)) copySelection();
        if (m_selAnchor >= 0 && ImGui::BeginPopupContextWindow("##lineMenu")) {
            if (ImGui::MenuItem(tr("Copy"), "Ctrl+C")) copySelection();
            ImGui::EndPopup();
        }
        if (m_added && m_follow && !m_selecting) ImGui::SetScrollHereY(1.0f);
        m_follow = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 1.0f;
        m_added = false;
    }
    ImGui::EndChild();
}

} // namespace mealkit::editor
