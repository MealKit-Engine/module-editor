// [Assets] window: assets/ folder tree and files, drag models into the scene view, rename/move (references fixed too), broken reference list.
// Assets are referenced by paths relative to assets ("models/tree.glb") (docs/CODING_MODEL.md "Asset references and loading").
#include "../play/CodeLink.h"
#include "mealkit/editor/app/Editor.h"
#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/app/EditorColors.h"

#include "mealkit/render/ModelDraw.h" // asset::ModelCache + its drawing
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/asset/AnimStates.h"
#include "mealkit/asset/Cutscene.h"
#include "mealkit/feedback/Feedback.h"
#include "mealkit/input/Actions.h"
#include "mealkit/platform/Image.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/Process.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <set>

namespace mealkit::editor {
namespace {

constexpr const char* kAssetPayload = "MK_ASSET";

std::string lowerExtension(const std::string& name) {
    const size_t dot = name.rfind('.');
    std::string ext = dot == std::string::npos ? std::string() : name.substr(dot);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

bool isModel(const std::string& name) {
    const std::string ext = lowerExtension(name);
    return ext == ".glb" || ext == ".gltf";
}

bool isPrefab(const std::string& name) { return lowerExtension(name) == ".prefab"; }

// One table for what a file extension means in the asset list: filter kind (assetKindName) and icon. The filter and the icon come from the same row,
// so they cannot disagree. Kinds: 1 models, 2 scenes and prefabs, 3 data and text, 4 sounds, 5 images, 6 other
struct AssetType {
    const char* ext;
    int kind;
    const char* icon;
};
const AssetType kAssetTypes[] = {
    {".glb", 1, icon::kModel},        {".gltf", 1, icon::kModel},
    {".scene", 2, icon::kGlobe},      {".prefab", 2, icon::kPrefab},
    {".wav", 4, icon::kSound},        {".ogg", 4, icon::kSound},      {".mp3", 4, icon::kSound},   {".flac", 4, icon::kSound},
    {".events", 3, icon::kSound},     // sound events: data to the filter, a speaker to the eye
    {".hdr", 5, icon::kProbe},        {".cube", 5, icon::kProbe},     {".mkprobe", 6, icon::kProbe},
    {".png", 5, icon::kImage},     {".jpg", 5, icon::kImage},   {".jpeg", 5, icon::kImage}, {".tga", 5, icon::kImage},
    {".dds", 5, icon::kImage},     {".ktx", 5, icon::kImage},   {".ktx2", 5, icon::kImage},
    {".table", 3, icon::kData},       {".tuning", 3, icon::kData},    {".bindings", 3, icon::kData}, {".scatter", 6, icon::kData},
    {".txt", 3, icon::kDocument},     {".dialogue", 3, icon::kDocument}, {".anim", 3, icon::kDocument}, {".cutscene", 3, icon::kDocument},
    {".feedback", 3, icon::kEffect}, {".md", 3, icon::kDocument},   {".csv", 3, icon::kDocument},
    {".ui", 3, icon::kScreen},        {".fx", 3, icon::kEffect},
    {".otf", 6, icon::kFont},         {".ttf", 6, icon::kFont},
};

const AssetType* assetTypeOf(const std::string& name) {
    const std::string ext = lowerExtension(name);
    for (const AssetType& t : kAssetTypes)
        if (ext == t.ext) return &t;
    return nullptr;
}

const char* assetIcon(const std::string& name) {
    const AssetType* t = assetTypeOf(name);
    return t ? t->icon : icon::kDocument; // not kFlag: a flag means "marker" elsewhere
}

// Kinds for the filter combo; 0 matches everything
constexpr int kAssetKindCount = 7;
const char* assetKindName(int kind) { // already translated
    switch (kind) {
    case 0: return tr("All kinds");
    case 1: return tr("Models");
    case 2: return tr("Scenes and prefabs");
    case 3: return tr("Data and text");
    case 4: return tr("Sounds");
    case 5: return tr("Images");
    default: return tr("Other");
    }
}

int assetKindOf(const std::string& name) {
    const AssetType* t = assetTypeOf(name);
    return t ? t->kind : 6;
}

bool containsNoCase(const std::string& text, const char* needle) {
    const std::string n(needle);
    if (n.empty()) return true;
    auto it = std::search(text.begin(), text.end(), n.begin(), n.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
    return it != text.end();
}

std::vector<std::string> readLines(const std::string& path) {
    std::vector<std::string> out;
    std::string text;
    if (!readTextFile(path, text)) return out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.push_back(line);
    }
    return out;
}

// Text files that can reference paths (scenes, tuning, UI, tables, effects, sound events, input)
bool referenceFile(const std::string& name) {
    const std::string ext = lowerExtension(name);
    for (const char* e : {".scene", ".prefab", ".tuning", ".ui", ".table", ".fx", ".events", ".bindings", ".feedback", ".anim", ".cutscene", ".dialogue", ".txt"})
        if (ext == e) return true;
    return false;
}

// Files the [Text] window opens (UTF-8 text the editor has no other place for, or that one may want to read as text)
bool textFile(const std::string& name) {
    const std::string ext = lowerExtension(name);
    for (const char* e : {".txt", ".md", ".csv", ".json", ".dialogue", ".anim", ".cutscene", ".bindings", ".feedback", ".table", ".tuning",
                          ".events", ".ui", ".fx", ".scene", ".prefab", ".scatter"})
        if (ext == e) return true;
    return false;
}

void collectFiles(const std::string& root, const std::string& relative, std::vector<std::string>& out) {
    const std::string folder = relative.empty() ? root : root + MEALKIT_SEP + relative;
    for (const std::string& f : listFiles(folder)) out.push_back(relative.empty() ? f : relative + "/" + f);
    for (const std::string& d : listDirectories(folder))
        if (d[0] != '.') collectFiles(root, relative.empty() ? d : relative + "/" + d, out);
}

std::string toNative(std::string path) {
    path = nativePath(path);
    return path;
}

bool pathChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '/'; }

// Replaces from with to in text (only where the surrounding characters aren't path characters). Returns the count
size_t replacePath(std::string& text, const std::string& from, const std::string& to) {
    size_t count = 0;
    if (from.empty()) return count;
    for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at)) {
        const bool before = at == 0 || !pathChar(text[at - 1]);
        const bool after = at + from.size() >= text.size() || !pathChar(text[at + from.size()]);
        if (before && after) {
            text.replace(at, from.size(), to);
            at += to.size();
            ++count;
        } else {
            at += from.size();
        }
    }
    return count;
}

// True when text names the path as a whole (same boundary rule as replacePath, without changing the text)
bool containsPath(const std::string& text, const std::string& path) {
    if (path.empty()) return false; // find("") matches at every position: the loop below never advanced (the [Assets] window hung)
    for (size_t at = text.find(path); at != std::string::npos; at = text.find(path, at + path.size())) {
        const bool before = at == 0 || !pathChar(text[at - 1]);
        const bool after = at + path.size() >= text.size() || !pathChar(text[at + path.size()]);
        if (before && after) return true;
    }
    return false;
}

} // namespace

std::vector<std::string> Editor::allAssetFiles() const {
    std::vector<std::string> files;
    const std::string root = asset::ModelCache::assetsRoot();
    if (directoryExists(root)) collectFiles(root, {}, files);
    return files;
}

void Editor::revealAsset(const std::string& relative) {
    const size_t slash = relative.rfind('/');
    m_assetFolder = slash == std::string::npos ? std::string() : relative.substr(0, slash);
    m_assetSelected = relative;
    m_assetOpenTo = relative;
    m_assetView = AssetView::Folder;
    m_assetSearch[0] = 0;
    m_assetKind = 0;
    m_assetsOpen = true;
    m_assetsFront = 3;
    m_assetScanTime = -1000.0;
}

void Editor::loadAssetLists() {
    m_assetListsLoaded = true;
    m_assetFavorites.clear();
    m_assetRecent.clear();
    if (m_project.directory.empty()) return;
    const std::string dir = m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor" MEALKIT_SEP;
    m_assetFavorites = readLines(dir + "asset_favorites.txt");
    m_assetRecent = readLines(dir + "asset_recent.txt");
}

void Editor::saveAssetLists() const {
    if (m_project.directory.empty()) return;
    const std::string dir = m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor" MEALKIT_SEP;
    std::string favorites, recent;
    for (const std::string& p : m_assetFavorites) favorites += p + "\n";
    for (const std::string& p : m_assetRecent) recent += p + "\n";
    createDirectories(m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "editor");
    writeTextFile(dir + "asset_favorites.txt", favorites);
    writeTextFile(dir + "asset_recent.txt", recent);
}

// Used = opened with a double-click or dragged out of the browser. Newest first, 12 kept
void Editor::rememberRecentAsset(const std::string& relative) {
    if (relative.empty()) return;
    std::erase(m_assetRecent, relative);
    m_assetRecent.insert(m_assetRecent.begin(), relative);
    if (m_assetRecent.size() > 12) m_assetRecent.resize(12);
    saveAssetLists();
}

void Editor::toggleAssetFavorite(const std::string& relative) {
    if (std::erase(m_assetFavorites, relative) == 0) m_assetFavorites.push_back(relative);
    saveAssetLists();
}

// Pictures for image files in the tree: decoded once (long side 128) and kept for the session; two new ones per frame at most
unsigned long long Editor::assetImageThumb(const std::string& relative, const std::string& fullPath) {
    auto found = m_assetImageThumbs.find(relative);
    if (found != m_assetImageThumbs.end()) return found->second ? reinterpret_cast<unsigned long long>(found->second) : 0;
    if (m_assetThumbLoads >= 2) return 0;
    ++m_assetThumbLoads;
    Image image;
    ImTextureData* texture = nullptr;
    if (loadImage(fullPath, 128, image) && image.width > 0) texture = m_imgui.createTexture(image.rgba.data(), image.width, image.height);
    m_assetImageThumbs[relative] = texture;
    return texture ? reinterpret_cast<unsigned long long>(texture) : 0;
}

// What a file can be opened with, in menu order: the editor's own page, a suite tool, the code editor, the system's program
std::vector<std::pair<std::string, std::string>> Editor::assetOpeners(const std::string& relative) {
    const size_t slash = relative.rfind('/');
    const std::string name = slash == std::string::npos ? relative : relative.substr(slash + 1);
    const std::string ext = lowerExtension(name);
    std::vector<std::pair<std::string, std::string>> out;
    if (ext == ".table" || ext == ".tuning" || relative == feedback::kFeedbackFile || relative == "sounds.events" ||
        (ext == ".fx" && relative.rfind(std::string(feedback::kEffectFolder) + "/", 0) == 0))
        out.emplace_back("editor", tr("Data Window"));
    if (ext == ".scene") {
        if (hasSceneTool()) out.emplace_back("mkrender", "MkRender");
        out.emplace_back("editor", tr("Viewport"));
    }
    if (ext == ".ui") out.emplace_back("mkui", "MkUI");
    if (textFile(name) && !m_prefs.externalEditor.empty()) out.emplace_back("ide", tr("Code Editor"));
    out.emplace_back("system", tr("System Default App"));
    return out;
}

bool Editor::openAssetWith(const std::string& relative, const std::string& fullPath, const std::string& opener) {
    const size_t slash = relative.rfind('/');
    const std::string name = slash == std::string::npos ? relative : relative.substr(slash + 1);
    const std::string ext = lowerExtension(name);
    if (opener == "system") {
        openInExplorer(fullPath); // the program the OS has for this file type
        return true;
    }
    if (opener == "ide") return !m_prefs.externalEditor.empty() && openInCodeEditor(m_prefs.externalEditor, fullPath, 1);
    if (opener == "mkui") return openInDesigner(relative);
    if (opener == "mkrender") return openInSceneTool(relative);
    if (opener != "editor") return false;
    if (ext == ".scene") {
        openSceneFile(fullPath);
        return true;
    }
    if (ext == ".table") {
        for (int i = 0; m_tables && i < m_tables->docCount(); ++i)
            if (m_tables->docName(i) == relative) {
                openDataPage(DataPage::Table, i);
                m_dataFrontFrames = 30;
                return true;
            }
        return false;
    }
    if (ext == ".tuning") {
        openTuning();
        return true;
    }
    if (relative == feedback::kFeedbackFile) {
        openDataPage(DataPage::Feedback, 0);
        m_dataFrontFrames = 30;
        return true;
    }
    if (ext == ".fx") {
        if (m_feedbackPanel) m_feedbackPanel->selectEffect(name.substr(0, name.size() - ext.size()));
        openDataPage(DataPage::Effects, 0);
        m_dataFrontFrames = 30;
        return true;
    }
    if (relative == "sounds.events") {
        openDataPage(DataPage::Sounds, 0);
        m_dataFrontFrames = 30;
        return true;
    }
    return false;
}

// Right-click > Open With: every opener, then the default for files of this type (kept in the editor preferences, also in
// [Settings] > Preferences)
void Editor::assetOpenWithMenu(const std::string& relative, const std::string& fullPath) {
    const size_t slash = relative.rfind('/');
    const std::string ext = lowerExtension(slash == std::string::npos ? relative : relative.substr(slash + 1));
    const auto openers = assetOpeners(relative);
    if (!ImGui::BeginMenu(tr("Open With"))) return;
    for (const auto& [id, label] : openers)
        if (ImGui::MenuItem(label.c_str())) openAssetWith(relative, fullPath, id);
    if (!ext.empty()) {
        ImGui::Separator();
        const auto chosen = m_prefs.openWith.find(ext);
        if (ImGui::BeginMenu(trf("Always Open %s Files With", ext.c_str()).c_str())) {
            if (ImGui::MenuItem(tr("Automatic"), nullptr, chosen == m_prefs.openWith.end())) {
                m_prefs.openWith.erase(ext);
                savePreferences(m_prefs);
            }
            for (const auto& [id, label] : openers)
                if (ImGui::MenuItem(label.c_str(), nullptr, chosen != m_prefs.openWith.end() && chosen->second == id)) {
                    m_prefs.openWith[ext] = id;
                    savePreferences(m_prefs);
                }
            ImGui::EndMenu();
        }
    }
    ImGui::EndMenu();
}

// One file row: tall with a picture for models and images, one text line for the rest. Click selects (details below the tree),
// double-click opens, drag goes to pick= fields, right-click has the file's actions
void Editor::drawAssetFileRow(const std::string& root, const std::string& relative, bool showPath) {
    const size_t slashAt = relative.rfind('/');
    const std::string name = slashAt == std::string::npos ? relative : relative.substr(slashAt + 1);
    const std::string itemFolder = slashAt == std::string::npos ? root : root + MEALKIT_SEP + toNative(relative.substr(0, slashAt));
    const std::string full = itemFolder + MEALKIT_SEP + name;
    const bool favorite = std::find(m_assetFavorites.begin(), m_assetFavorites.end(), relative) != m_assetFavorites.end();
    const int kind = assetKindOf(name);
    const bool pictured = isModel(name) || kind == 5;
    const f32 line = ImGui::GetTextLineHeight();
    const f32 thumb = pictured ? std::floor(line * 3.2f) : 0.0f;
    ImGui::PushID(relative.c_str());
    const ImVec2 rowPos = ImGui::GetCursorScreenPos();
    const f32 indent = ImGui::GetTreeNodeToLabelSpacing() * 0.35f;
    if (selectableRow("##row", m_assetSelected == relative, ImGuiSelectableFlags_AllowDoubleClick | ImGuiSelectableFlags_SpanAllColumns,
                      ImVec2(0.0f, pictured ? thumb : 0.0f))) {
        m_assetSelected = relative;
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            rememberRecentAsset(relative);
            openAsset(relative, full);
        }
    }
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(kAssetPayload, relative.c_str(), relative.size() + 1);
        if (m_assetRecent.empty() || m_assetRecent.front() != relative) rememberRecentAsset(relative);
        ImGui::TextUnformatted(relative.c_str());
        ImGui::EndDragDropSource();
    }
    if (showPath && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) ImGui::SetTooltip("%s", relative.c_str());
    ImDrawList* draw = ImGui::GetWindowDrawList();
    f32 x = rowPos.x + indent;
    const std::string label = showPath ? relative : name;
    if (pictured) {
        unsigned long long picture = isModel(name) ? m_thumbnails.texture(relative, m_renderer) : assetImageThumb(relative, full);
        const ImVec2 min(x, rowPos.y), max(x + thumb, rowPos.y + thumb);
        draw->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_FrameBg));
        if (picture) draw->AddImage(ImTextureRef(static_cast<ImTextureID>(picture)), min, max);
        else {
            const char* glyph = assetIcon(name);
            const ImVec2 g = ImGui::CalcTextSize(glyph);
            draw->AddText(ImVec2(min.x + (thumb - g.x) * 0.5f, min.y + (thumb - g.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), glyph);
        }
        x += thumb + ImGui::GetStyle().ItemInnerSpacing.x * 2.0f;
        draw->AddText(ImVec2(x, rowPos.y + (thumb - line) * 0.5f - line * 0.45f), ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
        draw->AddText(ImVec2(x, rowPos.y + (thumb - line) * 0.5f + line * 0.6f), ImGui::GetColorU32(ImGuiCol_TextDisabled), assetKindName(kind));
    } else {
        draw->AddText(ImVec2(x, rowPos.y), ImGui::GetColorU32(ImGuiCol_TextDisabled), assetIcon(name));
        draw->AddText(ImVec2(x + line * 1.6f, rowPos.y), ImGui::GetColorU32(ImGuiCol_Text), label.c_str());
    }
    if (favorite) {
        const ImVec2 at(rowPos.x + ImGui::GetContentRegionAvail().x - line, rowPos.y + (pictured ? (thumb - line) * 0.5f : 0.0f));
        draw->AddText(at, ImGui::GetColorU32(color::kWarning), icon::kStarFilled);
    }
    if (ImGui::BeginPopupContextItem("##assetMenu")) {
        m_assetSelected = relative;
        assetOpenWithMenu(relative, full);
        if (ImGui::MenuItem(tr("Show in Explorer"))) openInExplorer(itemFolder);
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Rename or Move..."), nullptr, false, m_mode == Mode::Edit)) {
            m_assetRenameFrom = relative;
            snprintf(m_assetRenameBuffer, sizeof(m_assetRenameBuffer), "%s", relative.c_str());
        }
        if (ImGui::MenuItem(favorite ? tr("Remove from Favorites") : tr("Add to Favorites"))) toggleAssetFavorite(relative);
        ImGui::Separator();
        if (ImGui::MenuItem(tr("Find Uses"))) findAssetUses(relative);
        if (ImGui::MenuItem(tr("Copy Path"))) ImGui::SetClipboardText(relative.c_str());
        ImGui::EndPopup();
    }
    ImGui::PopID();
}

// The folder tree with its files as leaves (Rider's project view, Godot's FileSystem dock): one view at any panel shape
void Editor::drawAssetTree(const std::string& root, const std::string& relative) {
    const std::string folder = relative.empty() ? root : root + MEALKIT_SEP + toNative(relative);
    auto dirs = m_assetDirs.find(folder);
    if (dirs == m_assetDirs.end()) dirs = m_assetDirs.emplace(folder, listDirectories(folder)).first;
    const std::vector<std::string> folders = dirs->second; // copy: the map grows while walking children
    for (const std::string& d : folders) {
        if (d[0] == '.') continue;
        const std::string child = relative.empty() ? d : relative + "/" + d;
        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (m_assetOpenTo.rfind(child + "/", 0) == 0) ImGui::SetNextItemOpen(true); // revealAsset: open the folders down to the file
        const bool open = ImGui::TreeNodeEx(child.c_str(), flags, "%s  %s", icon::kFolder, d.c_str());
        if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) m_assetFolder = child;
        if (ImGui::BeginPopupContextItem("##folderMenu")) {
            if (ImGui::MenuItem(tr("Show in Explorer"))) openInExplorer(root + MEALKIT_SEP + toNative(child));
            ImGui::EndPopup();
        }
        if (open) {
            drawAssetTree(root, child);
            ImGui::TreePop();
        }
    }
    auto listed = m_assetFiles.find(folder);
    if (listed == m_assetFiles.end()) listed = m_assetFiles.emplace(folder, listFiles(folder)).first;
    const std::vector<std::string> files = listed->second;
    for (const std::string& name : files) {
        if (name.size() > 9 && name.compare(name.size() - 9, 9, ".autosave") == 0) continue;
        const std::string rel = relative.empty() ? name : relative + "/" + name;
        drawAssetFileRow(root, rel, false);
        if (m_assetOpenTo == rel) {
            ImGui::SetScrollHereY(0.4f);
            m_assetOpenTo.clear();
        }
    }
}

void Editor::drawAssetBrowser() {
    if (!m_assetsOpen) return;
    if (m_assetsFront > 0) {
        --m_assetsFront;
        ImGui::SetNextWindowFocus();
    }
    if (!ImGui::Begin(iconTitle(icon::kFolder, "Assets###Assets").c_str(), &m_assetsOpen)) {
        ImGui::End();
        return;
    }
    m_assetThumbLoads = 0;
    const std::string root = asset::ModelCache::assetsRoot();
    const double now = ImGui::GetTime();
    const bool rescan = now - m_assetScanTime >= 1.0;
    if (rescan) {
        m_assetScanTime = now;
        m_assetDirs.clear();
        m_assetFiles.clear();
        m_assetAll.clear(); // read again below only while searching
    }
    if (!m_assetListsLoaded) loadAssetLists();

    // One search row (all folders), then the tree; the selected file's details under it
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##assetSearch", tr("Search assets"), m_assetSearch, sizeof(m_assetSearch));
    const bool searching = m_assetSearch[0] != 0;
    if (rescan) { // broken model references in the current scene (paths gone after renaming outside the editor)
        std::set<std::string> missing;
        for (const scene::Entity& e : m_scene.entities)
            if (!e.model.empty() && !fileExists(root + MEALKIT_SEP + toNative(e.model)) && !fileExists(e.model)) missing.insert(e.model);
        m_assetMissing.assign(missing.begin(), missing.end());
    }
    if (!m_assetMissing.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, color::kDanger);
        for (const std::string& m : m_assetMissing) ImGui::TextWrapped("%s", trf("Missing in this scene: %s", m.c_str()).c_str());
        ImGui::PopStyleColor();
    }

    const std::string& detailed = m_assetPinned.empty() ? m_assetSelected : m_assetPinned;
    const f32 avail = ImGui::GetContentRegionAvail().y;
    const f32 splitter = std::max(4.0f, ImGui::GetStyle().ItemSpacing.y);
    if (m_assetDetailHeight <= 0.0f) m_assetDetailHeight = avail * 0.4f;
    const f32 minPart = ImGui::GetFrameHeight() * 3.0f;
    const bool details = !detailed.empty() && avail > minPart * 2.0f + splitter;
    const f32 detailHeight = details ? std::clamp(m_assetDetailHeight, minPart, avail - minPart - splitter) : 0.0f;

    if (ImGui::BeginChild("##assetTree", ImVec2(0.0f, details ? avail - detailHeight - splitter : 0.0f))) {
        if (searching) {
            if (m_assetAll.empty() && directoryExists(root)) collectFiles(root, {}, m_assetAll);
            size_t shown = 0;
            for (const std::string& r : m_assetAll)
                if (containsNoCase(r, m_assetSearch) && r.find(".autosave") == std::string::npos) {
                    drawAssetFileRow(root, r, true);
                    ++shown;
                }
            if (shown == 0) ImGui::TextDisabled("%s", tr("Nothing to show"));
        } else {
            // Favorites first (only when there are some), then everything under assets
            std::vector<std::string> favorites;
            for (const std::string& f : m_assetFavorites)
                if (fileExists(root + MEALKIT_SEP + toNative(f))) favorites.push_back(f);
            if (!favorites.empty() && ImGui::TreeNodeEx("##favorites", ImGuiTreeNodeFlags_SpanAvailWidth, "%s  %s", icon::kStarFilled, tr("Favorites"))) {
                for (const std::string& f : favorites) drawAssetFileRow(root, f, true);
                ImGui::TreePop();
            }
            if (directoryExists(root)) {
                if (!m_assetOpenTo.empty()) ImGui::SetNextItemOpen(true);
                if (ImGui::TreeNodeEx("##assetsRoot", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth, "%s  assets", icon::kFolder)) {
                    drawAssetTree(root, {});
                    ImGui::TreePop();
                }
            } else {
                ImGui::TextDisabled("%s", tr("Nothing to show"));
            }
        }
    }
    ImGui::EndChild();

    if (details) {
        // Drag the gap between the tree and the details to share the height
        ImGui::InvisibleButton("##assetSplit", ImVec2(-1.0f, splitter));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive()) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActive()) m_assetDetailHeight = std::clamp(detailHeight - ImGui::GetIO().MouseDelta.y, minPart, avail - minPart - splitter);
        drawAssetPreview(root);
    }

    if (m_assetUsesOpen) {
        ImGui::OpenPopup("##assetUses");
        m_assetUsesOpen = false;
    }
    if (ImGui::BeginPopup("##assetUses")) {
        ImGui::TextDisabled("%s", m_assetUsesOf.c_str());
        if (m_assetUses.empty()) ImGui::TextUnformatted(tr("Not used by any scene, table or other text file"));
        for (const std::string& f : m_assetUses)
            if (ImGui::Selectable(f.c_str())) {
                if (lowerExtension(f) == ".scene" && m_mode == Mode::Edit) openSceneFile(root + MEALKIT_SEP + toNative(f));
                else revealAsset(f);
            }
        ImGui::EndPopup();
    }
    if (!m_assetRenameFrom.empty()) ImGui::OpenPopup("##renameAsset");
    if (ImGui::BeginPopupModal("##renameAsset", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted(tr("New path under assets (folders are created). References are updated."));
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 26.0f);
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        const bool enter = ImGui::InputText("##to", m_assetRenameBuffer, sizeof(m_assetRenameBuffer), ImGuiInputTextFlags_EnterReturnsTrue);
        if (ImGui::Button(tr("OK")) || enter) {
            renameAsset(m_assetRenameFrom, m_assetRenameBuffer);
            m_assetScanTime = -1000.0; // show the move right away
            m_assetRenameFrom.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button(tr("Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            m_assetRenameFrom.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::End();
}

// Bar of used / limit, red over the limit and yellow from 80 percent. A limit of 0 means none (only the number is shown)
static void budgetRow(const char* label, u32 used, u32 limit) {
    ImGui::TextUnformatted(label);
    // A long (translated) label pushes the bar right instead of being drawn over; a narrow preview puts the bar under the label
    sameLineAt(ImGui::GetFontSize() * 7.0f);
    if (ImGui::GetContentRegionAvail().x < ImGui::GetFontSize() * 6.0f) ImGui::NewLine();
    if (limit == 0) {
        ImGui::Text("%u", used);
        return;
    }
    const bool over = used > limit;
    ImVec4 color = over ? color::kDanger : (used * 5 >= limit * 4 ? color::kWarning : color::kGood);
    ImGui::PushStyleColor(ImGuiCol_PlotHistogram, color);
    char text[48];
    snprintf(text, sizeof(text), "%u / %u", used, limit);
    const f32 barWidth = std::max(std::min(ImGui::GetFontSize() * 14.0f, ImGui::GetContentRegionAvail().x), 1.0f);
    ImGui::ProgressBar(std::min(static_cast<f32>(used) / static_cast<f32>(limit), 1.0f), ImVec2(barWidth, ImGui::GetTextLineHeight()), text);
    ImGui::PopStyleColor();
}

// Right of the file list: a model's triangle, material, bone and texture counts against the budget of its kind folder (the same limits the load warns
// with), a sound's waveform with a play button, and the size of any file
void Editor::drawAssetPreview(const std::string& root) {
    ImGui::BeginChild("##assetPreview", ImVec2(0.0f, 0.0f));
    const std::string& relative = m_assetPinned.empty() ? m_assetSelected : m_assetPinned; // a pinned file stays in the preview while another is selected
    const std::string full = root + MEALKIT_SEP + toNative(relative);
    const size_t slash = relative.rfind('/');
    const std::string name = slash == std::string::npos ? relative : relative.substr(slash + 1);
    {
        const bool pinned = !m_assetPinned.empty();
        ImGui::PushID("##pin");
        if (pinned) ImGui::PushStyleColor(ImGuiCol_Text, color::kChanged);
        if (iconButton(icon::kLock, pinned ? tr("Unpin the preview") : tr("Pin the preview (it stays while you pick other files)"))) m_assetPinned = pinned ? std::string() : m_assetSelected;
        if (pinned) ImGui::PopStyleColor();
        ImGui::PopID();
        ImGui::SameLine();
    }
    ImGui::TextUnformatted(relative.c_str());
    if (FILE* f = openFile(full, "rb")) {
        fseek(f, 0, SEEK_END);
        const long bytes = ftell(f);
        fclose(f);
        ImGui::SameLine();
        if (bytes >= 1024 * 1024) ImGui::TextDisabled("%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        else ImGui::TextDisabled("%.1f KB", static_cast<double>(bytes) / 1024.0);
    } else {
        ImGui::SameLine();
        ImGui::TextColored(color::kDanger, "%s", tr("File not found"));
    }
    if (textFile(name)) { // the first lines, read once per selection
        if (m_assetPreviewPath != relative) {
            m_assetPreviewPath = relative;
            m_assetPreviewText.clear();
            std::string text;
            if (readTextFile(full, text)) {
                size_t pos = 0;
                for (int line = 0; line < 40 && pos < text.size(); ++line) {
                    const size_t end = text.find('\n', pos);
                    pos = end == std::string::npos ? text.size() : end + 1;
                }
                m_assetPreviewText = text.substr(0, pos);
                if (pos < text.size()) m_assetPreviewText += "...\n";
            }
        }
        ImGui::Separator();
        ImGui::BeginChild("##textPreview", ImVec2(0.0f, ImGui::GetTextLineHeightWithSpacing() * 14.0f), 0, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextUnformatted(m_assetPreviewText.c_str());
        ImGui::PopStyleColor();
        ImGui::EndChild();
        if (iconButton(icon::kDocument, tr("Open as Text"))) m_textEditor.open(full, relative);
    }
    if (isModel(name) && m_models) {
        const asset::Model* model = m_models->get(relative);
        if (!model || !model->valid) {
            ImGui::TextColored(color::kDanger, "%s", tr("The model could not be loaded"));
        } else {
            const asset::ModelBudget& budget = m_models->budget(model->kind);
            ImGui::TextDisabled("%s", trf("Budget kind: %s (from the folder)", asset::modelKindFolder(model->kind)).c_str());
            budgetRow(tr("Triangles"), model->triangles[0], budget.triangles);
            budgetRow(tr("Materials"), model->materials, budget.materials);
            if (model->bones > 0 || budget.bones > 0) budgetRow(tr("Bones"), model->bones, budget.bones);
            budgetRow(tr("Texture size"), model->textureSize, budget.textureSize);
            ImGui::TextDisabled("%s", trf("%u LODs, %zu clips, %u textures", model->lodCount, model->clips.size(), model->textures).c_str());
        }
    } else if (assetKindOf(name) == 4 && m_audio) {
        if (m_assetPreviewPath != relative) { // read once per selection
            m_assetPreviewPath = relative;
            m_assetPreviewPeaks.clear();
            m_assetPreviewSeconds = 0.0;
            if (m_audio->playing(m_assetPreviewVoice)) m_audio->stop(m_assetPreviewVoice);
            m_audio->peaks(full, 160, m_assetPreviewPeaks, m_assetPreviewSeconds);
        }
        const bool playing = m_audio->playing(m_assetPreviewVoice);
        if (iconButton(playing ? icon::kStop : icon::kPlay, playing ? tr("Stop") : tr("Play"))) {
            if (playing) m_audio->stop(m_assetPreviewVoice);
            else m_assetPreviewVoice = m_audio->playFile(full);
        }
        ImGui::SameLine();
        if (m_assetPreviewPeaks.empty()) {
            ImGui::TextColored(color::kDanger, "%s", tr("The sound could not be read"));
        } else {
            ImGui::TextDisabled("%.2f s", m_assetPreviewSeconds);
            const ImVec2 min = ImGui::GetCursorScreenPos();
            const ImVec2 size(std::max(ImGui::GetContentRegionAvail().x, 10.0f), ImGui::GetFontSize() * 4.0f); // fixed height: the reference lists follow
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const f32 middle = min.y + size.y * 0.5f;
            const f32 step = size.x / static_cast<f32>(m_assetPreviewPeaks.size());
            for (size_t i = 0; i < m_assetPreviewPeaks.size(); ++i) {
                const f32 h = std::max(m_assetPreviewPeaks[i] * size.y * 0.5f, 1.0f);
                const f32 x = min.x + step * static_cast<f32>(i);
                draw->AddRectFilled(ImVec2(x, middle - h), ImVec2(x + std::max(step - 1.0f, 1.0f), middle + h), ImGui::GetColorU32(ImGuiCol_PlotHistogram));
            }
            ImGui::Dummy(size);
        }
    }
    // "Used by" and "Uses", read once per selection (a rename or a refresh of the selection reads them again)
    if (m_assetRefsOf != relative) scanAssetRefs(relative);
    ImGui::Spacing();
    const auto refList = [&](const char* title, const std::vector<std::string>& list, const char* none) {
        ImGui::SeparatorText(trf("%s (%zu)", title, list.size()).c_str());
        if (list.empty()) ImGui::TextDisabled("%s", none);
        std::string go;
        for (const std::string& f : list) {
            ImGui::PushID(f.c_str());
            if (ImGui::Selectable(f.c_str())) go = f;
            ImGui::PopID();
        }
        return go;
    };
    std::string go = refList(tr("Used by"), m_assetUsedBy, tr("Not used by any scene, table or other text file"));
    if (m_assetUsedByProject) ImGui::TextDisabled("%s", tr("Also named in the project settings"));
    const std::string goUses = refList(tr("Uses"), m_assetUsesList, tr("Names no other asset"));
    if (go.empty()) go = goUses;
    ImGui::EndChild();
    if (!go.empty()) {
        if (lowerExtension(go) == ".scene" && m_mode == Mode::Edit) openSceneFile(root + MEALKIT_SEP + toNative(go));
        else revealAsset(go);
    }
}

// Text files that name this asset (found the same way a rename finds what to fix) and the assets this text file names. Effects and sound events
// named without their folder aren't found
void Editor::scanAssetRefs(const std::string& relative) {
    m_assetRefsOf = relative;
    m_assetUsedBy.clear();
    m_assetUsesList.clear();
    m_assetUsedByProject = false;
    if (relative.empty()) return; // nothing selected (a folder was opened while the preview was drawn)
    const std::string root = asset::ModelCache::assetsRoot();
    const std::vector<std::string> files = allAssetFiles();
    for (const std::string& f : files) {
        if (f == relative || !referenceFile(f)) continue;
        std::string text;
        if (readTextFile(root + MEALKIT_SEP + toNative(f), text) && containsPath(text, relative)) m_assetUsedBy.push_back(f);
    }
    if (!m_project.directory.empty()) {
        std::string text;
        m_assetUsedByProject = readTextFile(m_project.filePath(), text) && containsPath(text, relative);
    }
    std::string text;
    if (referenceFile(relative) && readTextFile(root + MEALKIT_SEP + toNative(relative), text)) {
        for (const std::string& f : files)
            if (f != relative && containsPath(text, f)) m_assetUsesList.push_back(f);
    }
}

void Editor::findAssetUses(const std::string& relative) {
    scanAssetRefs(relative);
    m_assetUses = m_assetUsedBy;
    m_assetUsesOf = relative;
    m_assetUsesOpen = true;
}

// Moves the file and fixes path references in text files under assets and in mealkit.project. The open scene is fixed in memory too
void Editor::renameAsset(const std::string& from, const std::string& toRaw) {
    std::string to = toRaw;
    std::replace(to.begin(), to.end(), '\\', '/');
    while (!to.empty() && to.front() == '/') to.erase(0, 1);
    if (to.empty() || to == from) return;
    const std::string root = asset::ModelCache::assetsRoot();
    const std::string fromPath = root + MEALKIT_SEP + toNative(from), toPath = root + MEALKIT_SEP + toNative(to);
    if (fileExists(toPath)) {
        setStatus(trf("Already exists: %s", to.c_str()), true);
        return;
    }
    const size_t slash = toPath.rfind(kPathSeparator);
    createDirectories(toPath.substr(0, slash));
    if (!moveFile(fromPath, toPath)) {
        setStatus(trf("Could not move %s", from.c_str()), true);
        return;
    }
    std::vector<std::string> files;
    collectFiles(root, {}, files);
    size_t changedFiles = 0, changedRefs = 0;
    std::vector<std::string> paths;
    for (const std::string& f : files)
        if (referenceFile(f)) paths.push_back(root + MEALKIT_SEP + toNative(f));
    if (!m_project.directory.empty()) paths.push_back(m_project.filePath());
    for (const std::string& path : paths) {
        std::string text;
        if (!readTextFile(path, text)) continue;
        const size_t n = replacePath(text, from, to);
        if (n == 0) continue;
        writeTextFile(path, text);
        ++changedFiles;
        changedRefs += n;
    }
    // Open scene (memory)
    for (scene::Entity& e : m_scene.entities) {
        if (e.model == from) {
            e.model = to;
            ++changedRefs;
        }
        for (auto& [path, value] : e.fields) changedRefs += replacePath(value, from, to);
    }
    if (!m_scenePath.empty()) m_sceneTime = fileWriteTime(m_scenePath); // so the scene rewritten above isn't seen as "changed outside"
    if (m_assetSelected == from) m_assetSelected = to;
    m_assetRefsOf.clear();
    setStatus(trf("Moved %s -> %s (%zu references in %zu files)", from.c_str(), to.c_str(), changedRefs, changedFiles));
    MEALKIT_INFO("Asset moved: %s -> %s (%zu references in %zu files)", from.c_str(), to.c_str(), changedRefs, changedFiles);
}

// Asset browser double-click: the program picked for this file type (right-click > Open With > Always Open ... With), else the
// first opener (the editor's own page or the suite tool for its files), the code editor when [Preferences] says so for text,
// and the system's program for everything else (text files too: the user's own text app, not a tab here).
// Sounds, pictures and models are shown in the details under the tree.
void Editor::openAsset(const std::string& relative, const std::string& fullPath) {
    const size_t slash = relative.rfind('/');
    const std::string name = slash == std::string::npos ? relative : relative.substr(slash + 1);
    const std::string ext = lowerExtension(name);
    if (const auto chosen = m_prefs.openWith.find(ext); chosen != m_prefs.openWith.end() && openAssetWith(relative, fullPath, chosen->second)) return;
    const auto openers = assetOpeners(relative);
    for (const auto& [id, label] : openers) {
        if (id == "system" || id == "ide") break;
        if (openAssetWith(relative, fullPath, id)) return;
    }
    if (textFile(name) && m_prefs.textInCodeEditor && openAssetWith(relative, fullPath, "ide")) return;
    const int kind = assetKindOf(name);
    if (!textFile(name) && (kind == 1 || kind == 4 || kind == 5)) return; // shown in the details under the tree
    openInExplorer(fullPath);
}

void Editor::openAssetForCapture(const std::string& relative) {
    revealAsset(relative);
    openAsset(relative, m_project.directory + MEALKIT_SEP + toNative(assetFilePath(relative)));
}

// Checkers the [Text] window runs when saving: the same readers the game uses, so problems read like the game's warnings
void Editor::setupTextEditor() {
    m_textEditor.setChecker(".bindings", [](std::string_view text, const std::string& label, std::vector<std::string>& problems) {
        input::checkBindings(text, label, problems);
    });
    m_textEditor.setChecker(".feedback", [](std::string_view text, const std::string& label, std::vector<std::string>& problems) {
        std::vector<std::string> names;
        std::vector<feedback::Reaction> reactions;
        feedback::readFeedback(text, label, names, reactions, problems);
    });
    m_textEditor.setChecker(".anim", [](std::string_view text, const std::string& label, std::vector<std::string>& problems) {
        asset::AnimStates states;
        states.parse(text, label, fileStem(label), problems);
    });
    m_textEditor.setChecker(".cutscene", [](std::string_view text, const std::string& label, std::vector<std::string>& problems) {
        asset::Cutscenes cutscenes;
        cutscenes.parse(text, label, fileStem(label), problems);
    });
    m_textEditor.setOnSaved([this](const std::string& label) {
        if (label == feedback::kFeedbackFile && m_feedbackPanel) m_feedbackPanel->reload();
        if (label.find(".cutscene") != std::string::npos) m_previewCutscenes.load();
    });
}

} // namespace mealkit::editor
