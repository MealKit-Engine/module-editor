#pragma once

#include <string>
#include <vector>

// Editor UI text and languages (docs/CODING_MODEL.md "Editor UI strings and languages").
// Code uses the English source text and that is the key. Other languages are "source = translation" lines in engine/res/strings/<language>.txt; if missing, the source shows.
//
//   ImGui::TextUnformatted(tr("Recent projects"));
//   ImGui::Begin(trl("Hierarchy"));               // "<translation>###Hierarchy": the window ID (docking) stays the same when the language changes
//   message = trf("Saved %s", path.c_str());
//
// If the source has "##id" attached, only the part before it is translated and the rest is left as is.
namespace mealkit::editor {

struct Language {
    std::string code; // file name (engine/res/strings/<code>.txt). English is the source, so it has no file
    std::string name; // the language's name written in that language for the language picker
};
// Languages found by initStrings: every engine/res/strings/<code>.txt (its name is the header line "#name = <name>", the code if none) and English.
// Dropping a file in adds a language; nothing in code lists them.
const std::vector<Language>& languages();
inline constexpr const char* kDefaultLanguage = "ko";

// Reads tables from engine/res/strings/ in the engine folder and picks the language from user settings (%LOCALAPPDATA%\MealKit\editor_settings.txt).
// If language is given (--lang, for docs screenshots), uses that language without changing user settings.
void initStrings(const std::string& engineDirectory, const std::string& language = {});
const char* currentLanguage();
// Changes the language and saves it to user settings. tr() pointers already returned stay valid (kept separately per language).
void setLanguage(const char* code);
// Once a second, rereads the language in user settings when the file changed (MealKit Manager or an Mk tool changed the suite language).
// True when the language changed. Does nothing in a --lang run.
bool followLanguage();

const char* tr(const char* text);            // text shown on screen
const char* trl(const char* label);          // ImGui name: "translation###source"
std::string trf(const char* format, ...);     // translated printf format
// Declared data text (field descriptions, scene kind names): engine declarations are in the table; game declarations stay in the game's language (no warning)
const char* trData(const char* text);
// Adds the open project's declaration translations for trData: <project>/assets/strings/editor.<code>.txt, "English source = translation" lines
// (same format as the engine table). Called by loadProject; entries override the engine table.
void loadProjectStrings(const std::string& projectDirectory);

} // namespace mealkit::editor
