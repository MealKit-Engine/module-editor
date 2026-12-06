#pragma once

#include <imgui.h>

#include "mealkit/core/Reflect.h"
#include "mealkit/data/Tables.h"

#include <functional>
#include <set>
#include <string>
#include <vector>

// Draws field declarations (reflect::TypeInfo) as ImGui widgets. Shared by inspector object fields, the tuning panel, the [Tables] panel, and the live state view.
namespace mealkit::editor {

// Editor data the widgets refer to: table list for picking row references (RowRef) (if absent, ids are edited as text)
struct FieldContext {
    const data::TableIndexList* tables = nullptr;
    // Default instance (same type). If present, dots mark fields different from the default and right-click "Reset to default" is enabled
    const void* defaults = nullptr;
    // Multi-selection: names of top-level fields whose values differ between the selected objects (marked with a dash)
    const std::set<std::string>* mixed = nullptr;
    // Search: only fields whose name or description contains this text (empty = all); onlyChanged: only those different from defaults
    const char* filter = nullptr;
    bool onlyChanged = false;
};

// MEALKIT_FIELD display name: "name|description|group=Pushing|range=0..20|step=0.1|unit=m|pick=effects:.fx". Everything after the name is optional.
// Only the editor reads these, and labels stay out of the content hash, so changing them doesn't change simulation results.
//   group  starts a collapsible section that lasts until the next group in the same struct
//   range  slider bounds for numbers (seconds for Ticks). Soft: Ctrl+click can type a value outside them
//   step   drag speed. Without it, the speed follows the size of the value
//   unit   text after a number
//   gizmo  "radius" on an f32 field of a scene object: rings with a handle in MkRender's viewport (passed on in build/editor/kinds.txt)
//   showIf "teams>0", "teams" or "sound": hides the field unless the other top-level field passes (> < = !, or not zero/empty)
//   required  an empty string is marked and goes to the [Problems] list
//   pick   searchable list for a string field: "sound" (sound events), "list:<name>" (setPickLists) or "<folder under assets>:<extension>" (file names without the extension)
struct FieldLabel {
    std::string name;
    std::string tooltip;
    std::string group;
    std::string unit;
    std::string pick;
    std::string showIf;
    bool required = false;
    f32 min = 0.0f, max = 0.0f, step = 0.0f;
    bool hasRange = false;
};
FieldLabel splitFieldLabel(const char* label);

// Editable field widget. true if the value changed. Containers (Pool) are shown read-only.
bool drawFields(const reflect::TypeInfo& type, void* data, const FieldContext* context = nullptr);

// Widget for one value (a table cell). If label starts with "##", no name. true if changed.
bool drawValueWidget(const char* label, const char* name, const reflect::ValueInfo& value, void* data,
                     const FieldContext* context = nullptr, const FieldLabel* attributes = nullptr);

// Where pick=sound gets its names (the editor's audio engine). Empty function = typed by hand.
void setSoundEventSource(std::function<std::vector<std::string>()> source);
// Where pick=list:<name> gets its names (the composition's events and actions, flow.table's `from` names)
void setPickLists(std::function<std::vector<std::string>(const std::string& name)> source);
// The play button next to a pick= field: (pick, value). Empty function = no button.
void setPickPreview(std::function<void(const std::string&, const std::string&)> preview);
// Field right-click "Find in Code": (type name, field name) opens the declaration. Empty function = no menu item.
void setFindInCode(std::function<void(const char* typeName, const char* fieldName)> find);
// Adds a line to out for each required field that is empty and not hidden by showIf, and for each problem the type's validate finds
void collectRequired(const reflect::TypeInfo& type, const void* data, const std::string& where, std::vector<std::string>& out);

// Input field that edits a std::string directly (grows the string if the buffer is too small)
bool inputString(const char* label, std::string& text);

// Wrapped text that can be selected by dragging and copied (messages, dialog explanations). width is the widest it gets, in pixels
void selectableText(const char* id, const std::string& text, f32 width, bool dimmed = false);

// Read-only table (name | value). Structs/arrays/Pools can be expanded. Large Pools draw only visible rows.
// watch: right-clicking a number row offers "Watch as Graph" and passes its path ("a.b", "a[2]", "pool[5].c", as reflect::resolvePath reads it)
// pin: right-clicking any value row offers "Pin to Watch" and passes its path the same way
void drawFieldsReadOnly(const reflect::TypeInfo& type, const void* data, const std::function<void(const std::string& path)>& watch = {},
                        const std::function<void(const std::string& path)>& pin = {});

// One "name | value" row: draws the name in the left column (shortened with its full text in a tooltip), makes the next
// widget fill the value column, and returns the hidden label to give that widget:
//   ImGui::DragFloat(propertyRow(tr("Speed")).c_str(), &speed);
// The name column fits the longest name the window drew last frame, up to half its width.
std::string propertyRow(const char* label, const char* tooltip = nullptr);
// While set, value rows (reflected fields) whose name does not contain this text (any case) are not drawn; nullptr or "" shows all.
// Set it around the page that should be filtered and clear it after, so other windows are untouched
void setFieldFilter(const char* text);
// After propertyRow: the next widget at most this many font heights wide (numbers), or the column when it is narrower
void limitNextWidth(f32 fontHeights);

// Inspector section: space above, a small chevron and dimmed text instead of a bar. Opens and closes like ImGui::CollapsingHeader
bool sectionHeader(const char* label, int treeNodeFlags = 0);

// ImGui::BeginCombo with a small dim chevron instead of the large arrow button. Every editor combo goes through this
bool beginCombo(const char* label, const char* preview, int comboFlags = 0);

// Square button showing only an icon glyph, centered by the glyph's own bounds; the tooltip names it. Clear until hovered, or filled with the accent when active
bool iconButton(const char* glyph, const char* tooltip, bool active = false);
// A flat button with an icon and a short value after it (a count, a version); the tooltip names it (engine docs/TOOL_DESIGN.md)
bool iconValueButton(const char* glyph, const std::string& value, const char* tooltip);
// The same button with a drawn magnet (no such glyph in the icon fonts)
bool magnetButton(const char* tooltip, bool active = false);
// Status bar hint: a hovered item (icon button, field row with a description) passes its tooltip's first line while hovered.
// nextHintFrame() runs once per frame before the status bar, which shows last frame's hint (it is drawn before the panels)
void hoverHint(const char* text);
void nextHintFrame();
const std::string& shownHint();
// Draws one icon glyph centered in a rect. A button's label won't do: it starts at the frame padding when the glyph is wider than the room inside
void drawGlyph(ImDrawList* draw, const char* glyph, ImVec2 min, ImVec2 max, f32 size, unsigned int color);

// Color row: input fields and a swatch opening a compact picker (RGB, HSV, hex, OKLab, OKLCH; resizable). flags: extra ImGuiColorEditFlags. Every editor color goes through this
bool colorEdit(const char* label, f32* color, bool alpha = false, int flags = 0);
// Picker width in font heights, shared by all pickers (the editor keeps it in its preferences)
f32& colorPickerSize();

// Left page/folder list of a window: resizable, no border, the selection bar has room around its text. Close with ImGui::EndChild()
// It never takes more than 40% of the window width, so the pane on its right keeps room when the window is narrow or the list is dragged wide
// List+details windows. `current` (the chosen item's name) makes the list fold into a popup row when the window is narrow; call endListPane()
// after the list in place of EndChild()+SameLine(). Without `current` it is always the left child and the caller ends it.
// `reserve`: width left free at the right of the folded row (for buttons the caller draws there; see listPaneFolded)
bool beginListPane(const char* id, f32 width, const char* current = nullptr, f32 reserve = 0.0f);
bool listPaneFolded(const char* id, f32 width); // would beginListPane fold it now (call before it, in the same place)
void endListPane();
// Lists the user folded by hand (ids), kept in panels.txt between sessions
const std::vector<std::string>& foldedListPanes();
void setFoldedListPanes(const std::vector<std::string>& ids);
bool listPaneIsPopup(); // between begin and end: the list is drawn inside the folded popup

// A list row: ImGui::Selectable, with strong text and the accent bar at its left edge while selected
bool selectableRow(const char* label, bool selected, ImGuiSelectableFlags flags = 0, const ImVec2& size = ImVec2(0.0f, 0.0f));

// Next item on the same row when `width` still fits there, else on the next row (toolbars that wrap instead of overlapping in a narrow window)
void sameLineOrWrap(f32 width);
// Next item on the same row at x (window-local, like ImGui::SameLine), or right after the previous item when that already reaches past x
void sameLineAt(f32 x);

// "<icon>  <translated title>###<id>" for a window title, from a trl() style label
std::string iconTitle(const char* glyph, const char* label);

} // namespace mealkit::editor
