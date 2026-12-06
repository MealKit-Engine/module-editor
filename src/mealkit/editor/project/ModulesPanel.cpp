#include "mealkit/editor/project/ModulesPanel.h"

#include "mealkit/core/Log.h"
#include "mealkit/editor/app/EditorColors.h"
#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/platform/Paths.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <system_error>

namespace mealkit::editor {
namespace {

bool containsNoCase(const std::string& text, const char* needle) {
    if (!needle[0]) return true;
    const std::string n(needle);
    return std::search(text.begin(), text.end(), n.begin(), n.end(), [](char a, char b) {
               return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
           }) != text.end();
}

// Every word of the search appears somewhere in the text
bool matchesWords(const std::string& text, const char* search) {
    std::string word;
    for (const char* c = search;; ++c) {
        if (*c == ' ' || *c == 0) {
            if (!word.empty() && !containsNoCase(text, word.c_str())) return false;
            word.clear();
            if (*c == 0) return true;
        } else word += *c;
    }
}

std::vector<std::string> splitWords(const std::string& text) {
    std::vector<std::string> words;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find_first_of(" \t", start);
        if (end == std::string::npos) end = text.size();
        if (end > start) words.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return words;
}

std::string quotePath(const std::string& s) { return "\"" + s + "\""; }

std::filesystem::path toPath(const std::string& utf8) {
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

std::string fromPath(const std::filesystem::path& path) {
    const std::u8string s = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(s.data()), s.size());
}

// module.txt "requires": module names (the version numbers after them are dropped)
std::vector<std::string> readRequires(const std::string& moduleDir) {
    std::vector<std::string> names;
    std::string text;
    if (!readTextFile(moduleDir + MEALKIT_SEP "module.txt", text)) return names;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        const std::vector<std::string> words = splitWords(text.substr(start, end - start));
        if (!words.empty() && words[0] == "requires")
            for (size_t i = 1; i < words.size(); ++i)
                if (!std::isdigit(static_cast<unsigned char>(words[i][0]))) names.push_back(words[i]);
        start = end + 1;
    }
    return names;
}

// Icon keywords (mkcontract kModuleIconKeywords) as Segoe Fluent Icons / MDL2 Assets code points, like icon:: in ImGuiLayer.h
struct IconGlyph {
    const char* keyword;
    const char* glyph;
};
constexpr IconGlyph kIconGlyphs[] = {
    {"gameplay", "\xEE\x9A\x8A"}, // game controller
    {"game", "\xEE\x9A\x8A"},
    {"timer", "\xEE\xB6\x88"},    // stopwatch
    {"combat", "\xEF\x9A\xBE"},   // shield
    {"health", "\xEF\x91\xB9"},   // heart
    {"ai", "\xEE\x86\xB8"},       // robot
    {"map", "\xEF\x93\xB8"},      // map pin
    {"save", "\xEF\x99\xBF"},     // save
    {"ui", "\xEF\x8D\x99"},       // screen
    {"audio", "\xEE\xAD\x82"},    // volume
    {"render", "\xEF\x8B\xB5"},   // color
    {"rhi", "\xEF\x8B\xB5"},
    {"camera", "\xEF\x89\x94"},   // camera
    {"physics", "\xEE\x90\xBB"},  // 3D cube
    {"net", "\xEE\x9A\xB6"},      // network
    {"online", "\xEF\x91\x9A"},   // globe
    {"input", "\xEF\x92\xB8"},    // keyboard
    {"data", "\xEF\x9D\x9D"},     // (icon::kData)
    {"asset", "\xEF\x90\x98"},    // folder
    {"scene", "\xEF\x9E\xAE"},    // (icon::kTree)
    {"debug", "\xEE\x88\x86"},    // bug
    {"tool", "\xEE\xBA\x86"},     // wrench
    {"editor", "\xEE\xBA\x86"},
    {"settings", "\xEF\x9A\xA9"}, // gear
    {"loc", "\xEF\x93\xB3"},      // characters
    {"feedback", "\xEE\x98\x98"}, // lightning bolt
    {"live", "\xEF\x86\x90"},     // sync
    {"session", "\xEF\x96\xA8"},  // people
    {"sim", "\xEE\x91\x93"},      // (icon::kState)
    {"voice", "\xEE\x9F\xB9"},    // mic
    {"dialogue", "\xEF\xA3\x88"}, // chat_multiple
    {"objects", "\xEF\x9A\xAD"},  // shapes (basic objects)
};

// Modules known by name: their own picture before the keyword's
struct NamedGlyph {
    const char* name;
    const char* glyph;
};
constexpr NamedGlyph kNamedGlyphs[] = {
    {"voice", "\xEE\x9F\xB9"},    // mic
    {"dialogue", "\xEF\xA3\x88"}, // chat_multiple
    {"objects", "\xEF\x9A\xAD"},  // shapes
};

// Platform services drawn as their company's mark (simplified, in the text color): the Steam valve and the Epic Games shield
bool drawCompanyMark(ImDrawList* draw, const std::string& name, ImVec2 min, ImVec2 max, float size, ImU32 color) {
    const bool steam = name == "online-steam", epic = name == "online-eos";
    if (!steam && !epic) return false;
    const ImVec2 c((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    const float r = size * 0.5f;
    const ImU32 cut = ImGui::GetColorU32(ImGuiCol_WindowBg);
    if (steam) {
        draw->AddCircleFilled(c, r, color, 32);
        const ImVec2 big(c.x + r * 0.28f, c.y - r * 0.18f), small(c.x - r * 0.38f, c.y + r * 0.32f);
        draw->AddLine(big, small, cut, r * 0.22f);
        draw->AddCircleFilled(big, r * 0.30f, cut, 20);
        draw->AddCircleFilled(big, r * 0.17f, color, 16);
        draw->AddCircleFilled(small, r * 0.17f, cut, 16);
        draw->AddCircleFilled(small, r * 0.08f, color, 12);
    } else {
        const float w = r * 0.78f;
        const ImVec2 shield[] = {ImVec2(c.x - w, c.y - r), ImVec2(c.x + w, c.y - r), ImVec2(c.x + w, c.y + r * 0.55f), ImVec2(c.x, c.y + r),
                                 ImVec2(c.x - w, c.y + r * 0.55f)};
        draw->AddConvexPolyFilled(shield, 5, color);
        // An "E" cut out of the shield
        const float t = r * 0.16f, left = c.x - w * 0.45f, right = c.x + w * 0.45f, top = c.y - r * 0.62f, bottom = c.y + r * 0.32f;
        draw->AddRectFilled(ImVec2(left, top), ImVec2(left + t, bottom), cut);
        draw->AddRectFilled(ImVec2(left, top), ImVec2(right, top + t), cut);
        draw->AddRectFilled(ImVec2(left, (top + bottom) * 0.5f - t * 0.5f), ImVec2(right - w * 0.15f, (top + bottom) * 0.5f + t * 0.5f), cut);
        draw->AddRectFilled(ImVec2(left, bottom - t), ImVec2(right, bottom), cut);
    }
    return true;
}

void drawModuleIcon(ImDrawList* draw, const std::string& name, const char* glyph, ImVec2 min, ImVec2 max, float size, ImU32 color) {
    if (!drawCompanyMark(draw, name, min, max, size, color)) drawGlyph(draw, glyph, min, max, size, color);
}
constexpr const char* kPuzzle = icon::kModule; // puzzle piece

ImU32 textColor(bool disabled) { return ImGui::GetColorU32(disabled ? ImGuiCol_TextDisabled : ImGuiCol_Text); }

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start < text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(std::move(line));
        start = end + 1;
    }
    return lines;
}

std::vector<std::string> splitTabs(const std::string& line) {
    std::vector<std::string> f;
    size_t from = 0;
    for (size_t tab = line.find('\t'); tab != std::string::npos; tab = line.find('\t', from)) {
        f.push_back(line.substr(from, tab - from));
        from = tab + 1;
    }
    f.push_back(line.substr(from));
    return f;
}

// module.ps1 ends a failure with one "error: <message>" line
std::string errorLine(const std::string& output) {
    for (const std::string& line : splitLines(output))
        if (line.rfind("error: ", 0) == 0) return line.substr(7);
    return {};
}

std::string joined(const std::vector<std::string>& words) {
    std::string out;
    for (const std::string& w : words) out += (out.empty() ? "" : ", ") + w;
    return out;
}

} // namespace

const char* moduleGlyph(const std::string& icon, const std::string& tags, const std::string& name) {
    for (const NamedGlyph& g : kNamedGlyphs)
        if (name == g.name) return g.glyph;
    const std::string keyword = mkcontract::moduleIconKeyword(icon, tags, name);
    for (const IconGlyph& g : kIconGlyphs)
        if (keyword == g.keyword) return g.glyph;
    return kPuzzle;
}

void ModulesPanel::run(const std::string& label, const std::string& arguments, Job job) {
    if (m_process.running()) return;
    const std::string script = m_engineDir + MEALKIT_SEP "tools" MEALKIT_SEP "module.ps1";
    if (!fileExists(script)) {
        m_status = trf("Module tool not found: %s", script.c_str());
        return;
    }
    const std::string command = std::string(powershellProgram()) + " -NoProfile -ExecutionPolicy Bypass -File " + quotePath(script) + " " + arguments +
                                " -Project " + quotePath(m_projectDir);
    m_output.clear();
    m_label = label;
    m_job = job;
    if (!m_process.start(command, m_projectDir)) {
        m_status = trf("Could not start: %s", label.c_str());
        return;
    }
    MEALKIT_INFO("Module tool: %s", arguments.c_str());
}

void ModulesPanel::poll() {
    if (!m_process.running()) return;
    if (m_process.poll(m_output)) return;
    const bool ok = m_process.exitCode() == 0;
    switch (m_job) {
    case Job::List:
        m_list = parseModuleList(m_output);
        if (!ok) m_list.error = m_output;
        rebuildItems();
        return;
    case Job::Versions:
        m_versions.clear();
        m_pickedVersion = 0;
        for (const std::string& line : splitLines(m_output)) {
            const std::vector<std::string> f = splitTabs(line);
            if (f.size() >= 4 && f[0] == "version") m_versions.push_back({f[1], f[2], f[3] != "no"});
        }
        if (m_versions.empty()) m_status = ok ? trf("%s: no versions found", m_label.c_str()) : trf("%s: failed - see the Modules window", m_label.c_str());
        if (!ok) {
            m_log = m_output;
            m_logFailed = true;
        }
        return;
    case Job::Preview:
        m_log = m_output;
        m_logFailed = !ok;
        return;
    case Job::RemoveCheck:
        m_removeCheck.done = true;
        for (const std::string& line : splitLines(m_output)) {
            const std::vector<std::string> f = splitTabs(line);
            if (f[0] == "needed-by" && f.size() >= 2) m_removeCheck.neededBy.push_back(f[1]);
            else if (f[0] == "chain" && f.size() >= 2) m_removeCheck.chain.push_back(f[1]);
            else if (f[0] == "code" && f.size() >= 4) m_removeCheck.uses.push_back({f[1], f[3], std::atoi(f[2].c_str())});
            else if (f[0] == "ok") m_removeCheck.ok = true;
        }
        if (!ok) { // the check itself failed: show why; removing is still offered (the remove refuses on its own)
            m_log = m_output;
            m_logFailed = true;
        }
        return;
    case Job::Change: {
        m_log = m_output;
        m_logFailed = !ok;
        const std::string error = ok ? std::string() : errorLine(m_output);
        m_status = ok             ? trf("%s: done", m_label.c_str())
                   : error.empty() ? trf("%s: failed - see the Modules window", m_label.c_str())
                                   : trf("%s: %s", m_label.c_str(), error.c_str());
        if (ok) m_changed = true;
        m_needList = true; // recheck the current state whether it succeeded or not
        m_versionsFor.clear();
        return;
    }
    }
}

bool ModulesPanel::anyEngineInstalled() const {
    return std::any_of(m_items.begin(), m_items.end(), [](const Item& i) { return i.installed && i.engine; });
}

void ModulesPanel::rebuildItems() {
    m_items.clear();
    const auto findRegistry = [this](const std::string& name) -> const RegistryModule* {
        for (const RegistryModule& r : m_list.registry)
            if (r.name == name) return &r;
        return nullptr;
    };
    for (const InstalledModule& m : m_list.installed) {
        Item item;
        item.name = m.name;
        item.installed = &m;
        item.registry = findRegistry(m.name);
        item.title = m.title.empty() ? m.name : m.title;
        item.summary = m.summary;
        item.tags = m.tags;
        item.icon = m.icon;
        item.engine = m.type == "engine" || m.source.rfind("engine ", 0) == 0;
        if (item.registry) {
            if (item.summary.empty()) item.summary = item.registry->summary;
            if (item.tags.empty()) item.tags = item.registry->tags;
            if (item.icon.empty()) item.icon = item.registry->icon;
            item.author = item.registry->author;
            item.repo = item.registry->repo;
            const bool fromRegistry = m.source.rfind("registry ", 0) == 0;
            item.update = (fromRegistry || item.engine) && !item.registry->version.empty() && item.registry->version != m.version;
        }
        m_items.push_back(std::move(item));
    }
    for (const RegistryModule& r : m_list.registry) {
        if (std::any_of(m_items.begin(), m_items.end(), [&](const Item& i) { return i.name == r.name; })) continue;
        Item item;
        item.name = r.name;
        item.registry = &r;
        item.title = r.title.empty() ? r.name : r.title;
        item.summary = r.summary;
        item.tags = r.tags;
        item.icon = r.icon;
        item.author = r.author;
        item.repo = r.repo;
        item.engine = mkcontract::hasTag(r.tags, "engine");
        m_items.push_back(std::move(item));
    }
    if (m_selected.empty() && !m_items.empty()) m_selected = m_items.front().name;
    m_details.name.clear(); // reread for the new state
}

void ModulesPanel::readDetails(const std::string& name) {
    m_details = {};
    m_details.name = name;
    const auto found = std::find_if(m_items.begin(), m_items.end(), [&](const Item& i) { return i.name == name; });
    if (found == m_items.end()) return;
    const std::string projectModules = m_projectDir + MEALKIT_SEP "modules" MEALKIT_SEP;
    const std::string dir = found->installed ? projectModules + name : found->engine ? m_engineDir + MEALKIT_SEP "modules" MEALKIT_SEP + name : std::string();
    if (!dir.empty()) m_details.needs = readRequires(dir);
    for (const std::string& need : m_details.needs) {
        const auto have = std::find_if(m_items.begin(), m_items.end(), [&](const Item& i) { return i.name == need; });
        const bool inBuild = have != m_items.end() && have->installed;
        if (!inBuild) m_details.missing.push_back(need);
    }
    for (const Item& other : m_items)
        if (other.installed && other.name != name) {
            const std::vector<std::string> needs = readRequires(projectModules + other.name);
            if (std::find(needs.begin(), needs.end(), name) != needs.end()) m_details.neededBy.push_back(other.name);
        }
    if (found->installed) {
        std::error_code ec;
        const std::filesystem::path root = toPath(projectModules + name);
        for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && it->path().extension() == ".new")
                m_details.newFiles.push_back(fromPath(std::filesystem::relative(it->path(), root, ec).replace_extension()));
        std::sort(m_details.newFiles.begin(), m_details.newFiles.end());
    }
}

bool ModulesPanel::visible(const Item& item) const {
    switch (m_filter) {
    case Filter::All: break;
    case Filter::Installed:
        if (!item.installed) return false;
        break;
    case Filter::Engine:
        if (!item.engine) return false;
        break;
    case Filter::Community:
        if (item.engine) return false;
        break;
    case Filter::Updates:
        if (!item.update) return false;
        break;
    }
    if (!m_tag.empty() && !mkcontract::hasTag(item.tags, m_tag)) return false;
    return matchesWords(item.name + " " + item.title + " " + item.summary + " " + item.tags + " " + item.author, m_search);
}

int ModulesPanel::updateCount() const {
    return static_cast<int>(std::count_if(m_items.begin(), m_items.end(), [](const Item& i) { return i.update; }));
}

bool ModulesPanel::tagChips(const std::string& tags) {
    bool clicked = false;
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFontSize());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetFontSize() * 0.5f, 0.0f));
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    for (const std::string& tag : splitWords(tags)) {
        const float width = ImGui::CalcTextSize(tag.c_str()).x + ImGui::GetFontSize();
        if (!first) {
            ImGui::SameLine(0.0f, style.ItemSpacing.x * 0.5f);
            if (ImGui::GetCursorScreenPos().x + width > right) ImGui::NewLine();
        }
        first = false;
        const bool active = tag == m_tag;
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(active ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
        ImGui::PushID(tag.c_str());
        if (ImGui::SmallButton(tag.c_str())) {
            m_tag = active ? std::string() : tag;
            clicked = true;
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", active ? tr("Show every tag") : trf("Show only modules tagged %s", tag.c_str()).c_str());
        ImGui::PopID();
        ImGui::PopStyleColor();
    }
    ImGui::PopStyleVar(2);
    return clicked;
}

bool ModulesPanel::moduleChips(const char* label, const std::vector<std::string>& names, const std::vector<std::string>& missing) {
    if (names.empty()) return false;
    bool clicked = false;
    const ImGuiStyle& style = ImGui::GetStyle();
    if (label[0]) ImGui::TextDisabled("%s", label);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, ImGui::GetFontSize());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetFontSize() * 0.5f, 0.0f));
    const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
    bool first = true;
    for (const std::string& name : names) {
        const bool absent = std::find(missing.begin(), missing.end(), name) != missing.end();
        const auto found = std::find_if(m_items.begin(), m_items.end(), [&](const Item& i) { return i.name == name; });
        const char* glyph = found != m_items.end() ? moduleGlyph(found->icon, found->tags, name) : moduleGlyph("", "", name);
        const std::string text = std::string(glyph) + " " + name;
        const float width = ImGui::CalcTextSize(text.c_str()).x + ImGui::GetFontSize();
        if (!first) {
            ImGui::SameLine(0.0f, style.ItemSpacing.x * 0.5f);
            if (ImGui::GetCursorScreenPos().x + width > right) ImGui::NewLine();
        }
        first = false;
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetColorU32(ImGuiCol_FrameBg));
        ImGui::PushStyleColor(ImGuiCol_Text, absent ? color::kWarning : ImGui::GetStyleColorVec4(ImGuiCol_Text));
        ImGui::PushID(name.c_str());
        if (ImGui::SmallButton(text.c_str()) && found != m_items.end()) {
            m_selected = name;
            clicked = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", absent ? trf("%s is not in the build - add it", name.c_str()).c_str() : trf("Show %s", name.c_str()).c_str());
        ImGui::PopID();
        ImGui::PopStyleColor(2);
    }
    ImGui::PopStyleVar(2);
    return clicked;
}

void ModulesPanel::askRemove(const std::string& name) {
    m_confirmRemove = name;
    m_removeCheck = {};
    m_removeCheck.name = name;
    run(trf("Check %s", name.c_str()), "remove " + name + " -DryRun -Tsv", Job::RemoveCheck);
}

void ModulesPanel::drawToolbar(bool busy, bool editing) {
    ImGui::BeginDisabled(busy);
    if (iconButton(icon::kRefresh, tr("Refresh"))) m_needList = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 13.0f);
    ImGui::InputTextWithHint("##search", (std::string(icon::kSearch) + "  " + tr("Search")).c_str(), m_search, sizeof(m_search));
    ImGui::SameLine();
    const char* filters[] = {tr("All"), tr("In this project"), tr("Engine"), tr("Community"), tr("Updates")};
    int filter = static_cast<int>(m_filter);
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
    if (ImGui::Combo("##filter", &filter, filters, IM_ARRAYSIZE(filters))) m_filter = static_cast<Filter>(filter);
    if (!m_tag.empty()) {
        ImGui::SameLine();
        if (ImGui::SmallButton((trf("Tag: %s", m_tag.c_str()) + "  x").c_str())) m_tag.clear();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Show every tag"));
    }
    if (const int updates = updateCount(); updates > 0) {
        ImGui::SameLine();
        ImGui::BeginDisabled(busy || !editing);
        if (iconValueButton(icon::kSync, std::to_string(updates), trf("Update All (%d)", updates).c_str())) m_confirmUpdateAll = true;
        ImGui::EndDisabled();
    }
    if (busy) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s...", m_label.c_str());
    } else if (!editing) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", tr("Stop playing to change modules."));
    }
}

void ModulesPanel::drawRow(const Item& item) {
    const float line = ImGui::GetTextLineHeight();
    const float height = m_compact ? line : line * 2.0f + ImGui::GetStyle().ItemSpacing.y * 0.5f;
    const ImVec2 start = ImGui::GetCursorScreenPos();
    ImGui::PushID(item.name.c_str());
    if (selectableRow("##row", m_selected == item.name, ImGuiSelectableFlags_None, ImVec2(0.0f, height))) m_selected = item.name;
    if (ImGui::IsItemHovered() && !item.summary.empty() && m_compact) ImGui::SetTooltip("%s", item.summary.c_str());
    ImGui::PopID();
    const ImVec2 end(ImGui::GetItemRectMax().x, start.y + height);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float iconBox = height;
    drawModuleIcon(draw, item.name, moduleGlyph(item.icon, item.tags, item.name), start, ImVec2(start.x + iconBox, end.y),
              m_compact ? ImGui::GetFontSize() : ImGui::GetFontSize() * 1.5f, textColor(false));

    // Version on the right: installed one (-> newer), or what would be added
    std::string version;
    ImU32 versionColor = textColor(true);
    if (item.installed) {
        version = item.installed->version;
        if (item.update) {
            version += " -> " + item.registry->version;
            versionColor = ImGui::GetColorU32(color::kWarning);
        }
    } else if (item.registry) {
        if (item.registry->version.empty()) {
            version = trf("%s (engine %s)", item.registry->latest.c_str(), item.registry->latestEngine.c_str());
            versionColor = ImGui::GetColorU32(color::kWarning);
        } else version = item.registry->version;
    }
    const float pad = ImGui::GetFontSize() * 0.4f;
    const float versionWidth = ImGui::CalcTextSize(version.c_str()).x;
    const float textLeft = start.x + iconBox + pad;
    const float versionLeft = std::max(textLeft, end.x - versionWidth - pad);

    draw->PushClipRect(ImVec2(textLeft, start.y), ImVec2(versionLeft - pad, end.y), true);
    draw->AddText(ImVec2(textLeft, start.y), textColor(false), item.title.c_str());
    if (item.title != item.name) {
        const float titleWidth = ImGui::CalcTextSize(item.title.c_str()).x;
        draw->AddText(ImVec2(textLeft + titleWidth + pad, start.y), textColor(true), item.name.c_str());
    }
    draw->PopClipRect();
    draw->AddText(ImVec2(versionLeft, start.y), versionColor, version.c_str());
    if (!m_compact) {
        draw->PushClipRect(ImVec2(textLeft, start.y), ImVec2(end.x - pad, end.y), true);
        const std::string second = item.summary.empty() ? item.tags : item.summary;
        draw->AddText(ImVec2(textLeft, start.y + line + ImGui::GetStyle().ItemSpacing.y * 0.5f), textColor(true), second.c_str());
        draw->PopClipRect();
    }
}

void ModulesPanel::drawList() {
    int installedCount = 0, availableCount = 0;
    for (const Item& item : m_items)
        if (visible(item)) ++(item.installed ? installedCount : availableCount);

    if (ImGui::CollapsingHeader((trf("In this project (%d)", installedCount) + "###installed").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        if (m_list.installed.empty()) ImGui::TextDisabled("%s", tr("No modules. Add one from the list below."));
        for (const Item& item : m_items)
            if (item.installed && visible(item)) drawRow(item);
        if (!anyEngineInstalled()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", tr("No engine modules here: the game has only the kernel (core, platform, jobs)."));
            ImGui::PopTextWrapPos();
            ImGui::BeginDisabled(m_process.running());
            if (ImGui::SmallButton(tr("Add the Standard Set"))) run(tr("Add the standard engine modules"), "add -Preset standard", Job::Change);
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Every engine module but the editor, like a new project"));
        }
    }
    if (ImGui::CollapsingHeader((trf("Available (%d)", availableCount) + "###available").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
        if (!m_list.error.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextColored(color::kDanger, "%s", m_list.error.c_str());
            ImGui::PopTextWrapPos();
        }
        for (const Item& item : m_items)
            if (!item.installed && visible(item)) drawRow(item);
    }
    if (installedCount + availableCount == 0 && !m_items.empty()) ImGui::TextDisabled("%s", tr("Nothing matches the search."));
}

void ModulesPanel::add(const Item& item, const std::string& spec, bool withRequires) {
    (void)item;
    run(trf("Add %s", spec.c_str()), "add " + spec + (withRequires ? " -WithRequires" : ""), Job::Change);
}

void ModulesPanel::drawDetails(bool canChange) {
    const auto found = std::find_if(m_items.begin(), m_items.end(), [this](const Item& i) { return i.name == m_selected; });
    if (found == m_items.end()) {
        ImGui::TextDisabled("%s", tr("Pick a module on the left."));
        return;
    }
    const Item& item = *found;
    if (m_details.name != item.name) readDetails(item.name);

    // Picture, title, name and kind
    const float big = ImGui::GetFontSize() * 3.0f;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(at, ImVec2(at.x + big, at.y + big), ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetFontSize() * 0.4f);
    drawModuleIcon(draw, item.name, moduleGlyph(item.icon, item.tags, item.name), at, ImVec2(at.x + big, at.y + big), ImGui::GetFontSize() * 1.8f, textColor(false));
    ImGui::Dummy(ImVec2(big, big));
    ImGui::SameLine();
    ImGui::BeginGroup();
    ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.3f);
    ImGui::TextUnformatted(item.title.c_str());
    ImGui::PopFont();
    const char* kind = item.engine ? tr("engine module") : tr("source module");
    if (item.author.empty()) ImGui::TextDisabled("%s  -  %s", item.name.c_str(), kind);
    else ImGui::TextDisabled("%s  -  %s  -  %s", item.name.c_str(), kind, trf("by %s", item.author.c_str()).c_str());
    if (item.installed) {
        if (item.update) ImGui::TextColored(color::kWarning, "%s", trf("Version %s, %s available", item.installed->version.c_str(), item.registry->version.c_str()).c_str());
        else ImGui::TextColored(color::kGood, "%s", trf("Version %s, in this project", item.installed->version.c_str()).c_str());
    } else if (item.registry) {
        if (item.registry->version.empty())
            ImGui::TextColored(color::kWarning, "%s", trf("Newest %s needs engine %s; none for this engine", item.registry->latest.c_str(), item.registry->latestEngine.c_str()).c_str());
        else ImGui::TextUnformatted(trf("Version %s", item.registry->version.c_str()).c_str());
    }
    ImGui::EndGroup();

    if (!item.tags.empty()) {
        ImGui::Spacing();
        tagChips(item.tags);
    }
    if (!item.summary.empty()) {
        ImGui::Spacing();
        ImGui::TextWrapped("%s", item.summary.c_str());
    }

    // Chips that pick that module; requires missing from the build are yellow
    if (!m_details.needs.empty() || !m_details.neededBy.empty()) ImGui::Spacing();
    bool pickedModule = moduleChips(tr("Requires"), m_details.needs, m_details.missing);
    if (!m_details.missing.empty())
        ImGui::TextColored(color::kWarning, "%s", trf("Not in the build: %s", joined(m_details.missing).c_str()).c_str());
    if (!pickedModule) pickedModule = moduleChips(tr("Required by"), m_details.neededBy, {});
    if (pickedModule) return; // the details are for the module just picked: drawn next frame

    // State of the copy in the project
    if (item.installed) {
        ImGui::Spacing();
        const InstalledModule& m = *item.installed;
        if (m.modified > 0) ImGui::TextUnformatted(trf("%d file(s) changed here", m.modified).c_str());
        else if (m_details.newFiles.empty()) ImGui::TextDisabled("%s", tr("No files changed here"));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", trf("From %s", m.source.c_str()).c_str());
        ImGui::PopTextWrapPos();
    }

    // .new files left by an update: compare, take the module's version or keep yours
    if (!m_details.newFiles.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(color::kWarning, "%s", trf("%d .new file(s) to merge", static_cast<int>(m_details.newFiles.size())).c_str());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("You changed these files, so the update wrote its version next to them as .new"));
        const std::string dir = m_projectDir + MEALKIT_SEP "modules" MEALKIT_SEP + item.name + MEALKIT_SEP;
        for (const std::string& rel : m_details.newFiles) {
            std::string native = rel;
            native = nativePath(native);
            ImGui::PushID(rel.c_str());
            ImGui::BulletText("%s", rel.c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Open Both"))) {
                openInExplorer(dir + native);
                openInExplorer(dir + native + ".new");
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!canChange);
            if (ImGui::SmallButton(tr("Use New")))
                run(trf("Merge %s", rel.c_str()), "resolve " + item.name + " -File " + quotePath(rel) + " -Use new", Job::Change);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Replace your file with the module's version"));
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Keep Mine")))
                run(trf("Merge %s", rel.c_str()), "resolve " + item.name + " -File " + quotePath(rel) + " -Use mine", Job::Change);
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Keep your file (merge by hand first) and drop the .new"));
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::BeginDisabled(!canChange);
    bool any = false;
    const auto next = [&any] {
        if (any) ImGui::SameLine();
        any = true;
    };
    if (item.installed) {
        next();
        if (iconButton(icon::kSync, (std::string(tr("Update")) + "\n" + tr("Files you changed are kept; the new version is written next to them as .new")).c_str()))
            run(trf("Update %s", item.name.c_str()), "update " + item.name, Job::Change);
        next();
        if (iconButton(icon::kTrash, (std::string(tr("Remove")) + "\n" + tr("Checks first what still uses it")).c_str())) askRemove(item.name);
    } else if (item.registry && !item.registry->version.empty()) {
        next();
        if (iconButton(icon::kAdd, (std::string(tr("Add")) + "\n" +
                                    (item.engine ? tr("Copies the engine's module into modules/") : tr("Module code runs inside the editor and the game. The registry checks that it builds, not what it does - read what you add."))).c_str()))
            add(item, item.name, false);
        next();
        if (ImGui::Button(tr("Add with Required"))) add(item, item.name, true);
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("%s", tr("Also adds the modules its requires line lists"));
    }
    ImGui::EndDisabled();
    if (item.installed) {
        const std::string docs = m_projectDir + MEALKIT_SEP "modules" MEALKIT_SEP + item.name + MEALKIT_SEP "docs";
        next();
        ImGui::BeginDisabled(!fileExists(docs + MEALKIT_SEP "index.md"));
        if (iconButton(icon::kDocument, tr("Docs"))) openInExplorer(docs + MEALKIT_SEP "index.md");
        ImGui::EndDisabled();
        next();
        if (iconButton(icon::kFolderOpen, tr("Open Folder"))) openInExplorer(m_projectDir + MEALKIT_SEP "modules" MEALKIT_SEP + item.name);
    }
    if (item.repo.rfind("https://", 0) == 0) {
        next();
        if (iconButton(icon::kGlobe, (std::string(tr("Repository")) + "\n" + item.repo).c_str())) openInExplorer(item.repo);
    }

    // Other versions: fetched on request (registry list or the engine module repo's tags)
    if (item.installed || item.registry) {
        ImGui::Spacing();
        if (m_versionsFor != item.name) {
            ImGui::BeginDisabled(m_process.running());
            if (ImGui::SmallButton(tr("Other Versions..."))) {
                m_versionsFor = item.name;
                m_versions.clear();
                run(trf("Versions of %s", item.name.c_str()), "versions " + item.name + " -Tsv", Job::Versions);
            }
            ImGui::EndDisabled();
        } else if (m_versions.empty()) {
            ImGui::TextDisabled("%s", m_process.running() ? tr("Reading versions...") : tr("No other versions"));
        } else {
            m_pickedVersion = std::clamp(m_pickedVersion, 0, static_cast<int>(m_versions.size()) - 1);
            const Version& picked = m_versions[static_cast<size_t>(m_pickedVersion)];
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
            if (ImGui::BeginCombo("##version", picked.version.c_str())) {
                for (int i = 0; i < static_cast<int>(m_versions.size()); ++i) {
                    const Version& v = m_versions[static_cast<size_t>(i)];
                    const std::string label = v.engine == "-" ? v.version : trf("%s (engine %s)", v.version.c_str(), v.engine.c_str());
                    if (!v.fits) ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
                    if (ImGui::Selectable(label.c_str(), i == m_pickedVersion)) m_pickedVersion = i;
                    if (!v.fits) ImGui::PopStyleColor();
                }
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            const bool current = item.installed && item.installed->version == picked.version;
            ImGui::BeginDisabled(!canChange || current);
            if (ImGui::SmallButton(item.installed ? tr("Change to This Version") : tr("Add This Version"))) {
                if (item.installed) run(trf("Update %s", item.name.c_str()), "update " + item.name + " -To " + picked.version, Job::Change);
                else add(item, item.name + "@" + picked.version, false);
            }
            ImGui::EndDisabled();
            if (!picked.fits) {
                ImGui::SameLine();
                ImGui::TextColored(color::kWarning, "%s", tr("made for another engine version"));
            }
        }
    }
}

void ModulesPanel::drawPopups() {
    if (!m_confirmRemove.empty()) ImGui::OpenPopup("##remove");
    if (ImGui::BeginPopupModal("##remove", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        const RemoveCheck& check = m_removeCheck;
        const std::string name = m_confirmRemove;
        const bool blocked = check.done && !check.ok && (!check.neededBy.empty() || !check.uses.empty());
        bool close = false;
        ImGui::TextUnformatted(trf("Remove modules/%s from the project?", name.c_str()).c_str());
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 32.0f);
        if (!check.done) {
            ImGui::TextDisabled("%s", tr("Checking what still uses it..."));
        } else if (check.ok) {
            ImGui::TextColored(color::kGood, "%s", tr("Nothing uses it: no other module requires it and game code doesn't include it."));
        } else if (!blocked) {
            ImGui::TextColored(color::kDanger, "%s", tr("The check failed - see the log in the Modules window."));
        } else {
            ImGui::TextColored(color::kWarning, "%s", tr("It is still in use:"));
            if (!check.neededBy.empty()) {
                ImGui::Spacing();
                ImGui::TextUnformatted(trf("Required by %d module(s). To remove it, remove these first, in this order:", static_cast<int>(check.neededBy.size())).c_str());
                if (moduleChips("", check.chain, {})) close = true; // picked one: shown behind the dialog
            }
            if (!check.uses.empty()) {
                ImGui::Spacing();
                ImGui::TextUnformatted(trf("Included by game code (%d line(s)). Delete those includes, or keep the code inside #if MEALKIT_HAS_<NAME>:", static_cast<int>(check.uses.size())).c_str());
                const size_t shown = std::min<size_t>(check.uses.size(), 8);
                for (size_t i = 0; i < shown; ++i) {
                    const RemoveCheck::Use& use = check.uses[i];
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::SmallButton((use.file + ":" + std::to_string(use.line)).c_str())) openInExplorer(m_projectDir + MEALKIT_SEP + use.file);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Open the file"));
                    ImGui::SameLine();
                    ImGui::TextDisabled("%s", use.text.c_str());
                    ImGui::PopID();
                }
                if (check.uses.size() > shown) ImGui::TextDisabled("%s", trf("and %d more", static_cast<int>(check.uses.size() - shown)).c_str());
            }
        }
        ImGui::TextDisabled("%s", tr("Undo with version control."));
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        ImGui::BeginDisabled(!check.done || m_process.running());
        if (!blocked) {
            if (ImGui::Button(tr("Remove"))) {
                run(trf("Remove %s", name.c_str()), "remove " + name, Job::Change);
                close = true;
            }
        } else {
            ImGui::PushStyleColor(ImGuiCol_Text, color::kDanger);
            if (ImGui::Button(tr("Remove Anyway"))) {
                run(trf("Remove %s", name.c_str()), "remove " + name + " -Force", Job::Change);
                close = true;
            }
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("The game build breaks until those uses are gone"));
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"))) close = true;
        if (close) {
            m_confirmRemove.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }

    if (m_confirmUpdateAll) ImGui::OpenPopup("##updateAll");
    if (ImGui::BeginPopupModal("##updateAll", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::TextUnformatted(trf("Update %d module(s) to the newest version for this engine?", updateCount()).c_str());
        for (const Item& item : m_items)
            if (item.update) ImGui::BulletText("%s  %s -> %s", item.name.c_str(), item.installed->version.c_str(), item.registry->version.c_str());
        ImGui::TextDisabled("%s", tr("Files you changed are kept; the new version is written next to them as .new"));
        const bool busy = m_process.running();
        ImGui::BeginDisabled(busy);
        if (ImGui::Button(tr("Preview"))) run(tr("Preview the updates"), "update -All -DryRun", Job::Preview);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Lists what would change in the log below, without changing anything"));
        ImGui::SameLine();
        if (ImGui::Button(tr("Update All"))) {
            run(tr("Update all modules"), "update -All", Job::Change);
            m_confirmUpdateAll = false;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel"))) {
            m_confirmUpdateAll = false;
            ImGui::CloseCurrentPopup();
        }
        if (busy) ImGui::TextDisabled("%s...", m_label.c_str());
        else if (!m_log.empty() && m_job == Job::Preview) {
            ImGui::InputTextMultiline("##preview", m_log.data(), m_log.size() + 1,
                                      ImVec2(ImGui::GetFontSize() * 36.0f, ImGui::GetTextLineHeightWithSpacing() * 12.0f), ImGuiInputTextFlags_ReadOnly);
        }
        ImGui::EndPopup();
    }
}

void ModulesPanel::draw(const ProjectInfo& project, const std::string& engineDirectory, bool editing, bool* open) {
    if (!*open) return;
    ImGui::SetNextWindowSize(ImVec2(ImGui::GetFontSize() * 52.0f, ImGui::GetFontSize() * 32.0f), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin(iconTitle(kPuzzle, "Modules###Modules").c_str(), open)) {
        ImGui::End();
        return;
    }
    if (project.directory.empty()) {
        ImGui::TextDisabled("%s", tr("Open a project to see its modules."));
        ImGui::End();
        return;
    }
    m_engineDir = engineDirectory;
    if (m_projectDir != project.directory) {
        m_projectDir = project.directory;
        m_list = {};
        m_items.clear();
        m_details = {};
        m_versionsFor.clear();
        m_log.clear();
        m_selected.clear();
        m_needList = true;
    }
    if (m_needList && !m_process.running()) {
        m_needList = false;
        run(tr("Module list"), "search -Tsv", Job::List);
    }

    const bool busy = m_process.running();
    drawToolbar(busy, editing);

    // List and details; the last change's output under them (its height can be dragged)
    const float logHeight = ImGui::GetTextLineHeightWithSpacing() * 8.0f;
    const bool showLog = !m_log.empty() && !m_confirmUpdateAll;
    const ImVec2 bodySize(0.0f, showLog ? std::max(ImGui::GetContentRegionAvail().y - logHeight, logHeight) : 0.0f);
    if (ImGui::BeginChild(showLog ? "##bodyLog" : "##body", bodySize, showLog ? ImGuiChildFlags_ResizeY : ImGuiChildFlags_None)) {
        // The list stays on the left at any width (no fold into a drop-down). The gap between it and the details is dragged to share the width
        const float avail = ImGui::GetContentRegionAvail().x;
        const float splitter = std::max(4.0f, ImGui::GetStyle().ItemSpacing.x);
        const float minPart = ImGui::GetFontSize() * 8.0f;
        if (m_listWidth <= 0.0f) m_listWidth = ImGui::GetFontSize() * 20.0f;
        const float listWidth = avail > minPart * 2.0f + splitter ? std::clamp(m_listWidth, minPart, avail - minPart - splitter) : avail * 0.5f;
        if (ImGui::BeginChild("##moduleList", ImVec2(listWidth, 0.0f))) drawList();
        ImGui::EndChild();
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::InvisibleButton("##listSplit", ImVec2(splitter, std::max(ImGui::GetContentRegionAvail().y, 1.0f)));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
            const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
            const float x = std::floor((lo.x + hi.x) * 0.5f);
            ImGui::GetWindowDrawList()->AddLine(ImVec2(x, lo.y), ImVec2(x, hi.y), ImGui::GetColorU32(ImGui::IsItemActive() ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered));
        }
        if (ImGui::IsItemActive()) m_listWidth = std::clamp(listWidth + ImGui::GetIO().MouseDelta.x, minPart, std::max(minPart, avail - minPart - splitter));
        ImGui::SameLine(0.0f, 0.0f);
        if (ImGui::BeginChild("##moduleDetails", ImVec2(0.0f, 0.0f), ImGuiChildFlags_AlwaysUseWindowPadding)) drawDetails(editing && !busy);
        ImGui::EndChild();
    }
    ImGui::EndChild();
    if (showLog) {
        if (m_logFailed) ImGui::TextColored(color::kDanger, "%s", tr("The last change failed:"));
        else ImGui::TextDisabled("%s", tr("Last change"));
        ImGui::SameLine();
        if (iconButton(icon::kClear, tr("Clear"))) m_log.clear();
        if (!m_log.empty())
            ImGui::InputTextMultiline("##log", m_log.data(), m_log.size() + 1, ImVec2(-FLT_MIN, -FLT_MIN), ImGuiInputTextFlags_ReadOnly);
    }
    drawPopups();
    ImGui::End();
}

} // namespace mealkit::editor
