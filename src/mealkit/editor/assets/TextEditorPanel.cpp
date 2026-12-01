#include "mealkit/editor/assets/TextEditorPanel.h"

#include "mealkit/core/TextFormat.h"
#include "mealkit/editor/play/CodeLink.h"
#include "mealkit/editor/app/EditorColors.h"
#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/platform/Paths.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstdio>

namespace mealkit::editor {
namespace {

constexpr const char* kTextWindow = "Text###TextEditor";
constexpr size_t kReadOnlyBytes = 1024 * 1024;
constexpr f64 kPollSeconds = 0.5;

bool endsWith(const std::string& s, const std::string& end) {
    return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

// Format kinds by extension, for files without a checker: only the @format line is checked
const text::Format* formatOf(const std::string& label) {
    static const std::pair<const char*, const text::Format*> kKinds[] = {
        {".anim", &text::kAnim},     {".cutscene", &text::kCutscene}, {".dialogue", &text::kDialogue}, {".bindings", &text::kBindings},
        {".feedback", &text::kFeedback}, {".table", &text::kTable},   {".ui", &text::kUi},             {".tuning", &text::kTuning},
        {".fx", &text::kEffect},     {".scene", &text::kScene},       {".prefab", &text::kPrefab}};
    for (const auto& [ext, format] : kKinds)
        if (endsWith(label, ext)) return format;
    if (label.find("strings/") != std::string::npos && endsWith(label, ".txt")) return &text::kStrings;
    return nullptr;
}

int textResize(ImGuiInputTextCallbackData* data) {
    if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
        auto* s = static_cast<std::string*>(data->UserData);
        s->resize(static_cast<size_t>(data->BufTextLen));
        data->Buf = s->data();
    }
    return 0;
}

u32 lineCount(const std::string& s) { return static_cast<u32>(std::count(s.begin(), s.end(), '\n')) + 1; }

} // namespace

void TextEditorPanel::open(const std::string& path, const std::string& label) {
    m_frontFrames = 30;
    for (size_t i = 0; i < m_docs.size(); ++i)
        if (m_docs[i].path == path) {
            m_select = static_cast<int>(i);
            return;
        }
    Doc d;
    d.path = path;
    d.label = label;
    reload(d);
    m_docs.push_back(std::move(d));
    m_select = static_cast<int>(m_docs.size() - 1);
    check(m_docs.back());
}

void TextEditorPanel::setChecker(const std::string& extension, Checker checker) {
    for (auto& [ext, c] : m_checkers)
        if (ext == extension) {
            c = std::move(checker);
            return;
        }
    m_checkers.emplace_back(extension, std::move(checker));
}

bool TextEditorPanel::dirty() const {
    for (const Doc& d : m_docs)
        if (d.text != d.saved) return true;
    return false;
}

void TextEditorPanel::saveAll() {
    for (Doc& d : m_docs)
        if (d.text != d.saved && !d.readOnly) save(d);
}

void TextEditorPanel::reload(Doc& d) {
    d.text.clear();
    readTextFile(d.path, d.text);
    d.saved = d.text;
    d.time = fileWriteTime(d.path);
    d.readOnly = d.text.size() > kReadOnlyBytes;
    d.changedOnDisk = false;
}

void TextEditorPanel::save(Doc& d) {
    if (!writeTextFile(d.path, d.text)) {
        d.problems.assign(1, trf("Could not save %s", d.path.c_str()));
        return;
    }
    d.saved = d.text;
    d.time = fileWriteTime(d.path);
    d.changedOnDisk = false;
    check(d);
    if (m_onSaved) m_onSaved(d.label);
}

void TextEditorPanel::check(Doc& d) {
    d.problems.clear();
    for (const auto& [ext, checker] : m_checkers)
        if (endsWith(d.label, ext)) {
            checker(d.text, d.label, d.problems);
            return;
        }
    if (const text::Format* format = formatOf(d.label)) { // format line only
        text::LineReader r(d.text, *format, d.label);
        text::Line line;
        while (r.next(line)) {
        }
        d.problems = r.errors();
    }
}

void TextEditorPanel::draw(const std::string& codeEditor) {
    if (m_docs.empty()) return;
    // Files changed on disk (another tool, the game's editor panels, git)
    const f64 now = ImGui::GetTime();
    if (now - m_lastPoll > kPollSeconds) {
        m_lastPoll = now;
        for (Doc& d : m_docs) {
            const unsigned long long t = fileWriteTime(d.path);
            if (t == d.time || d.changedOnDisk) continue;
            if (d.text == d.saved) {
                reload(d);
                check(d);
            } else {
                d.changedOnDisk = true;
            }
        }
    }
    if (m_frontFrames > 0) {
        --m_frontFrames;
        ImGui::SetNextWindowFocus();
    }
    bool open = true;
    const bool visible = ImGui::Begin(iconTitle(icon::kDocument, kTextWindow).c_str(), &open, ImGuiWindowFlags_NoCollapse);
    // Keep asking until the tab shows: the dock node may not exist on the first frames (as the [UI] tab does)
    if (const ImGuiWindow* w = ImGui::FindWindowByName(kTextWindow); visible && m_frontFrames > 0 && w && (w->DockTabIsVisible || !w->DockNode))
        m_frontFrames = 0;
    if (visible && ImGui::BeginTabBar("##textTabs", ImGuiTabBarFlags_Reorderable | ImGuiTabBarFlags_FittingPolicyScroll)) {
        int close = -1;
        for (size_t i = 0; i < m_docs.size(); ++i) {
            Doc& d = m_docs[i];
            bool keep = true;
            const std::string title = d.label + (d.text != d.saved ? " *" : "") + "###" + d.path;
            const ImGuiTabItemFlags flags = m_select == static_cast<int>(i) ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(title.c_str(), &keep, flags)) {
                drawDoc(d, codeEditor);
                ImGui::EndTabItem();
            }
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", d.path.c_str());
            if (!keep) close = static_cast<int>(i);
        }
        m_select = -1;
        ImGui::EndTabBar();
        if (close >= 0) m_docs.erase(m_docs.begin() + close); // unsaved edits in a closed tab are dropped (the tab shows * until then)
    }
    ImGui::End();
    if (!open) m_docs.clear();
}

void TextEditorPanel::drawDoc(Doc& d, const std::string& codeEditor) {
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
    const bool changed = d.text != d.saved;
    ImGui::BeginDisabled(!changed || d.readOnly);
    if (iconButton(icon::kSave, tr("Save (Ctrl+S)")) || (focused && changed && !d.readOnly && ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)))
        save(d);
    ImGui::SameLine();
    if (iconButton(icon::kUndo, tr("Revert to the saved file"))) {
        d.text = d.saved;
        check(d);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (iconButton(icon::kFolderOpen, tr("Open in the code editor"))) openInCodeEditor(codeEditor, d.path, 1);
    ImGui::SameLine();
    if (d.readOnly) ImGui::TextColored(color::kWarning, "%s", tr("Read only: the file is over 1 MB"));
    else if (d.problems.empty()) ImGui::TextDisabled("%s", trf("%u lines", lineCount(d.text)).c_str());
    else ImGui::TextColored(color::kDanger, "%s", trf("%u problem(s)", static_cast<u32>(d.problems.size())).c_str());

    if (d.changedOnDisk) {
        ImGui::TextColored(color::kWarning, "%s", tr("The file changed on disk."));
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Reload"))) {
            reload(d);
            check(d);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Keep mine"))) {
            d.changedOnDisk = false;
            d.time = fileWriteTime(d.path);
        }
    }

    // Problems under the text, so the editing area keeps its place
    const f32 lineHeight = ImGui::GetTextLineHeightWithSpacing();
    const f32 problemsHeight = d.problems.empty() ? 0.0f : std::min(static_cast<f32>(d.problems.size()), 6.0f) * lineHeight + ImGui::GetStyle().ItemSpacing.y * 2.0f;
    ImGui::BeginChild("##textScroll", ImVec2(0.0f, -problemsHeight), ImGuiChildFlags_Borders, ImGuiWindowFlags_HorizontalScrollbar);
    // Line numbers beside a text box as tall as its text: the child scrolls both together
    const u32 lines = lineCount(d.text);
    char number[16];
    std::snprintf(number, sizeof(number), "%u", lines);
    const f32 gutter = ImGui::CalcTextSize(number).x + ImGui::GetFontSize();
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const f32 textLine = ImGui::GetTextLineHeight();
    const f32 padY = ImGui::GetStyle().FramePadding.y;
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const f32 top = ImGui::GetScrollY(), visibleHeight = ImGui::GetWindowHeight();
    const u32 first = static_cast<u32>(std::max(0.0f, (top - padY) / textLine));
    const u32 last = std::min(lines, first + static_cast<u32>(visibleHeight / textLine) + 2);
    for (u32 l = first; l < last; ++l) {
        std::snprintf(number, sizeof(number), "%u", l + 1);
        const f32 w = ImGui::CalcTextSize(number).x;
        draw->AddText(ImVec2(start.x + gutter - w - ImGui::GetFontSize() * 0.5f, start.y + padY + static_cast<f32>(l) * textLine),
                      ImGui::GetColorU32(ImGuiCol_TextDisabled), number);
    }
    ImGui::SetCursorScreenPos(ImVec2(start.x + gutter, start.y));
    const f32 height = static_cast<f32>(lines) * textLine + padY * 2.0f + textLine;
    const f32 width = std::max(ImGui::GetContentRegionAvail().x, ImGui::GetFontSize() * 20.0f);
    ImGuiInputTextFlags flags = ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_AllowTabInput | ImGuiInputTextFlags_NoHorizontalScroll;
    if (d.readOnly) flags |= ImGuiInputTextFlags_ReadOnly;
    ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
    if (ImGui::InputTextMultiline("##text", d.text.data(), d.text.capacity() + 1, ImVec2(width, height), flags, textResize, &d.text))
        d.problems.clear(); // stale until the next save
    ImGui::PopStyleColor();
    ImGui::EndChild();

    if (!d.problems.empty()) {
        ImGui::BeginChild("##textProblems", ImVec2(0.0f, 0.0f));
        for (const std::string& p : d.problems) {
            ImGui::PushStyleColor(ImGuiCol_Text, color::kDanger);
            ImGui::TextUnformatted(p.c_str());
            ImGui::PopStyleColor();
        }
        ImGui::EndChild();
    }
}

} // namespace mealkit::editor
