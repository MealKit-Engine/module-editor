#pragma once

#include "mealkit/core/Types.h"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace mealkit::editor {

// [Text] window: plain text files opened from the asset browser (scripts, strings, bindings, animation states, cutscenes ...).
// One tab per file. Saving writes the file in place (writeTextFile) and runs the checker registered for its extension, which lists
// problems as "file(line): message" under the text; games reread most of these files on their own while playing.
// A file changed on disk is reloaded when the tab has no edits, otherwise the tab asks. Files over 1 MB open read-only.
class TextEditorPanel {
public:
    using Checker = std::function<void(std::string_view text, const std::string& label, std::vector<std::string>& problems)>;

    // path = the file, label = what the tab and problems show (asset path "dialogue/guard.dialogue")
    void open(const std::string& path, const std::string& label);
    // Checker for files ending with extension (".anim"); files without one only get the @format line checked
    void setChecker(const std::string& extension, Checker checker);
    // Called after a file is saved (label = asset path), e.g. to reload a panel showing the same file
    void setOnSaved(std::function<void(const std::string& label)> onSaved) { m_onSaved = std::move(onSaved); }
    // Draws the window while any file is open. codeEditor = the preferences' external editor (empty: none)
    void draw(const std::string& codeEditor);
    void bringToFront() { m_frontFrames = 30; }
    bool dirty() const;
    void saveAll();
    // Closes every tab (project closed); unsaved edits are lost
    void closeAll() { m_docs.clear(); }
    u32 openCount() const { return static_cast<u32>(m_docs.size()); }

private:
    struct Doc {
        std::string path, label;
        std::string text, saved;
        unsigned long long time = 0;
        bool readOnly = false;
        bool changedOnDisk = false; // edited here and changed on disk: ask
        std::vector<std::string> problems;
    };
    void save(Doc& d);
    void check(Doc& d);
    void reload(Doc& d);
    void drawDoc(Doc& d, const std::string& codeEditor);

    std::vector<Doc> m_docs;
    std::vector<std::pair<std::string, Checker>> m_checkers;
    std::function<void(const std::string&)> m_onSaved;
    int m_select = -1; // tab to select next frame
    int m_frontFrames = 0;
    f64 m_lastPoll = 0.0;
};

} // namespace mealkit::editor
