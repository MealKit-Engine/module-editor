#include "mealkit/editor/project/Project.h"
#include "mealkit/editor/Strings.h"

#include "mealkit/platform/DynamicLibrary.h"
#include "mealkit/platform/Paths.h"

#include <mkcontract/Files.h>
#include <mkcontract/User.h>

#include <algorithm>

namespace mealkit::editor {

using mkcontract::normalizeDirectory;

std::string ProjectInfo::filePath() const { return directory + "/" + kProjectFileName; }

const std::string& editorBuildName() {
    // The editor exe is in <folder>/build/<os>/<name>/bin: Editor (DX12; Vulkan on Linux), VulkanEditor or WebGPUEditor
    static const std::string name = [] {
        const std::string build = fileName(parentDirectory(executableDirectory()));
        return build == "VulkanEditor" || build == "WebGPUEditor" ? build : std::string("Editor");
    }();
    return name;
}

const char* buildOsName() {
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#else
    return "linux";
#endif
}

std::string buildTreeDirectory(const std::string& root, const std::string& config) {
    const std::string tree = root + "/build/" + buildOsName() + "/" + config;
    const std::string old = root + "/build/" + config;
    if (!directoryExists(tree) && fileExists(old + "/CMakeCache.txt")) return old;
    return tree;
}

const char* exeSuffix() {
#if defined(_WIN32)
    return ".exe";
#else
    return "";
#endif
}

std::string buildScriptPath(const std::string& buildRoot) {
#if defined(_WIN32)
    return buildRoot + MEALKIT_SEP "build.bat";
#else
    return buildRoot + MEALKIT_SEP "build.ps1";
#endif
}

std::string buildCommand(const std::string& buildRoot, const std::string& config) {
#if defined(_WIN32)
    std::string command = "\"" + buildScriptPath(buildRoot) + "\"";
#else
    std::string command = powershellCommand(buildScriptPath(buildRoot));
#endif
    return config.empty() ? command : command + " " + config;
}

const char* powershellProgram() {
#if defined(_WIN32)
    return "powershell.exe";
#else
    return "pwsh";
#endif
}

std::string powershellCommand(const std::string& script) {
    return std::string(powershellProgram()) + " -NoProfile -ExecutionPolicy Bypass -File \"" + script + "\"";
}

std::string engineLibraryPath() {
#if defined(_WIN32)
    return executableDirectory() + MEALKIT_SEP "mealkit.dll";
#else
    return parentDirectory(executableDirectory()) + "/engine/libmealkit" + libraryExtension();
#endif
}

std::string ProjectInfo::buildRoot() const {
    // The engine repo's reference samples (samples\<name>) have no build script: the engine build compiles them all
    if (fileExists(buildScriptPath(directory))) return directory;
    const std::string samples = parentDirectory(directory);
    const std::string engine = parentDirectory(samples);
    if (fileName(samples) == "samples" && fileExists(buildScriptPath(engine)) && directoryExists(engine + "/engine/core"))
        return engine;
    return directory;
}

std::string ProjectInfo::editorBuildDirectory() const { return buildTreeDirectory(buildRoot(), editorBuildName()); }

std::string ProjectInfo::gameDllPath() const {
    return editorBuildDirectory() + "/bin/" + settings.name + "_game" + libraryExtension();
}

std::string ProjectInfo::startScenePath() const {
    std::string relative = assetFilePath(settings.scene);
    relative = nativePath(relative);
    return directory + "/" + relative;
}

std::string ProjectInfo::exportDirectory() const { return directory + "/export/" + buildOsName() + "/" + settings.name; }

bool isProjectDirectory(const std::string& directory) {
    return !directory.empty() && fileExists(directory + "/" + kProjectFileName);
}

bool loadProject(const std::string& directory, ProjectInfo& out, std::string* error) {
    out = ProjectInfo{};
    const std::string normalized = normalizeDirectory(directory);
    if (!game::loadProjectFile(normalized + "/" + kProjectFileName, out)) {
        if (error) *error = std::string(kProjectFileName) + " not found in " + normalized;
        return false;
    }
    out.directory = normalized;
    if (out.settings.name.empty()) {
        if (error) *error = "mealkit.project has no name";
        return false;
    }
    loadProjectStrings(out.directory);
    game::applyTickRate(out.settings); // time values (seconds) in tuning/scenes/tables are read with this tick rate
    return true;
}

std::string editorUserDirectory() {
    const std::string user = mkcontract::userDirectory(); // the contract's folder (MEALKIT_USER_DIR in tests)
    return user.empty() ? executableDirectory() + "/MealKit" : user;
}

bool sameProjectDirectory(const std::string& a, const std::string& b) { return mkcontract::sameDirectory(a, b); }

// Lists shared with MealKit Manager (MealKit-Contract docs/CONTRACT.md "User folder")
std::vector<std::string> loadRecentProjects() { return mkcontract::recentProjects(); }
void addRecentProject(const std::string& directory) { mkcontract::addRecentProject(directory); }
void removeRecentProject(const std::string& directory) { mkcontract::removeRecentProject(directory); }
std::vector<std::string> loadFavoriteProjects() { return mkcontract::favoriteProjects(); }
void setFavoriteProject(const std::string& directory, bool favorite) { mkcontract::setFavoriteProject(directory, favorite); }
void replaceProjectDirectory(const std::string& from, const std::string& to) { mkcontract::replaceProjectDirectory(from, to); }

} // namespace mealkit::editor
