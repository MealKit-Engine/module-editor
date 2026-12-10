// Agent link (docs/DECISIONS.md 2026-12-10, ROADMAP A6): the live service agent/ lets an AI agent (through the MCP bridge) ask the
// running editor and run it. First version is read + run only: nothing here changes tuning, scene objects or files.
//   GET  agent/state                 mode, scene, game loaded, players, timeline
//   GET  agent/scene[?type=&limit=]  scene objects (id, name, type, position, model)
//   GET  agent/world[?path=]         WorldState fields while playing (all, or one path / subtree)
//   GET  agent/tuning[?path=]        tuning fields (game.tuning), all or one path
//   GET  agent/perf                  last performance batch
//   GET  agent/log[?lines=&level=]   recent log lines
//   POST agent/play | stop | pause | resume | step | capture(name=)   run controls (play/stop as in scene/)
#include "mealkit/editor/app/Editor.h"

#include "mealkit/core/Log.h"
#include "mealkit/core/Reflect.h"
#include "mealkit/platform/Paths.h"

#include <cctype>
#include <cstdlib>
#include <sstream>

namespace mealkit::editor {
namespace {

int hexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string urlDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') out += ' ';
        else if (s[i] == '%' && i + 2 < s.size() && hexDigit(s[i + 1]) >= 0 && hexDigit(s[i + 2]) >= 0) {
            out += static_cast<char>(hexDigit(s[i + 1]) * 16 + hexDigit(s[i + 2]));
            i += 2;
        } else out += s[i];
    }
    return out;
}

// a=b&c=d (query or form body) -> value of key ("" if missing)
std::string formValue(const std::string& text, const std::string& key) {
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('&', pos);
        if (end == std::string::npos) end = text.size();
        const std::string pair = text.substr(pos, end - pos);
        const size_t eq = pair.find('=');
        if (urlDecode(pair.substr(0, eq)) == key) return eq == std::string::npos ? std::string() : urlDecode(pair.substr(eq + 1));
        pos = end + 1;
    }
    return {};
}

live::Response reply(int status, const std::string& json) {
    live::Response r;
    r.status = status;
    r.body = json;
    return r;
}
live::Response fail(int status, const std::string& message) { return reply(status, "{\"ok\":false,\"error\":" + live::jsonString(message) + "}"); }

std::string num(f32 v) {
    std::ostringstream s;
    s << v;
    return s.str();
}

// Fields of a value as {"path":"text",...}; with a path, only that value (a subtree for structs)
live::Response fieldsReply(const reflect::View& view, const std::string& path) {
    if (!view.type || !view.data) return fail(409, "nothing to read");
    reflect::TextFields fields;
    if (path.empty()) {
        reflect::toText(*view.type, view.data, fields);
    } else {
        const reflect::ValueInfo* value = nullptr;
        void* data = nullptr;
        if (!reflect::resolvePath(*view.type, const_cast<void*>(view.data), path, value, data)) return fail(404, "no field '" + path + "'");
        const std::string scalar = reflect::formatScalar(*value, data);
        if (!scalar.empty()) fields.push_back({path, scalar});
        else {
            reflect::TextFields all;
            reflect::toText(*view.type, view.data, all);
            for (auto& f : all)
                if (f.first == path || f.first.rfind(path + ".", 0) == 0 || f.first.rfind(path + "[", 0) == 0) fields.push_back(f);
        }
    }
    std::string out = std::string("{\"type\":") + live::jsonString(view.type->name) + ",\"count\":" + std::to_string(fields.size()) + ",\"fields\":{";
    for (size_t i = 0; i < fields.size(); ++i) {
        if (i) out += ',';
        out += live::jsonString(fields[i].first) + ":" + live::jsonString(fields[i].second);
    }
    return reply(200, out + "}}");
}

} // namespace

void Editor::addAgentLink() {
    live::Service s;
    s.name = "agent";
    s.handle = [this](const live::Request& req) { return handleAgentLink(req); };
    m_live.addService(std::move(s));
}

live::Response Editor::handleAgentLink(const live::Request& req) {
    const bool playing = m_mode == Mode::Play;
    if (req.method == "GET") {
        if (req.path == "state") {
            std::string scene = m_scenePath;
            const std::string assets = m_project.directory + MEALKIT_SEP "assets" MEALKIT_SEP;
            if (scene.rfind(assets, 0) == 0) scene = scene.substr(assets.size());
            for (char& c : scene)
                if (c == '\\') c = '/';
            std::string out = std::string("{\"mode\":\"") + (playing ? "play" : "edit") + "\",\"scene\":" + live::jsonString(scene) +
                              ",\"game\":" + (m_gameLoaded ? "true" : "false") + ",\"players\":" + std::to_string(m_playPlayers) +
                              ",\"objects\":" + std::to_string(m_scene.entities.size());
            if (playing && m_simDebug) {
                const game::Timeline t = m_simDebug->timeline();
                out += std::string(",\"timeline\":{\"paused\":") + (t.paused ? "true" : "false") + ",\"viewingPast\":" + (t.viewingPast ? "true" : "false") +
                       ",\"first\":" + std::to_string(t.first) + ",\"live\":" + std::to_string(t.live) + ",\"view\":" + std::to_string(t.view) + "}";
            }
            return reply(200, out + "}");
        }
        if (req.path == "scene") {
            const std::string type = formValue(req.query, "type");
            size_t limit = static_cast<size_t>(std::strtoul(formValue(req.query, "limit").c_str(), nullptr, 10));
            if (limit == 0) limit = 500;
            std::string out = "[";
            size_t shown = 0, matched = 0;
            for (const scene::Entity& e : m_scene.entities) {
                if (!type.empty() && e.type != type) continue;
                ++matched;
                if (shown >= limit) continue;
                if (shown++) out += ',';
                out += "{\"id\":" + std::to_string(e.id) + ",\"name\":" + live::jsonString(e.name) + ",\"type\":" + live::jsonString(e.type) +
                       ",\"parent\":" + std::to_string(e.parent) + ",\"position\":[" + num(e.position.x) + "," + num(e.position.y) + "," +
                       num(e.position.z) + "],\"model\":" + live::jsonString(e.model) + "}";
            }
            return reply(200, "{\"total\":" + std::to_string(matched) + ",\"shown\":" + std::to_string(shown) + ",\"objects\":" + out + "]}");
        }
        if (req.path == "world") {
            if (!playing || !m_stateView.type || !m_stateView.data) return fail(409, playing ? "no simulation state yet (the game may still be on its menu screen)" : "the game isn't playing (POST agent/play first)");
            return fieldsReply(m_stateView, formValue(req.query, "path"));
        }
        if (req.path == "tuning") return fieldsReply(m_tuningPanel.tuning(), formValue(req.query, "path"));
        if (req.path == "perf") {
            const game::FrameSample& p = m_playSample;
            std::string out = "{\"fps\":" + num(static_cast<f32>(p.fps)) + ",\"frameMs\":" + num(static_cast<f32>(p.frameMs)) +
                              ",\"worstFrameMs\":" + num(static_cast<f32>(p.worstFrameMs)) + ",\"p99FrameMs\":" + num(static_cast<f32>(p.p99FrameMs));
            if (p.hasGame) out += ",\"simMsPerTick\":" + num(static_cast<f32>(p.simMsPerTick)) + ",\"tick\":" + std::to_string(p.tick);
            if (p.hasRenderer) out += ",\"drawCalls\":" + std::to_string(p.drawCalls) + ",\"instances\":" + std::to_string(p.instances);
            return reply(200, out + "}");
        }
        if (req.path == "log") {
            size_t lines = static_cast<size_t>(std::strtoul(formValue(req.query, "lines").c_str(), nullptr, 10));
            if (lines == 0 || lines > 500) lines = 100;
            const std::string level = formValue(req.query, "level"); // "warn": warnings and errors only
            const std::string all = log::recentLines();
            std::vector<std::string> picked;
            size_t pos = 0;
            while (pos < all.size()) {
                size_t end = all.find('\n', pos);
                if (end == std::string::npos) end = all.size();
                const std::string line = all.substr(pos, end - pos);
                pos = end + 1;
                if (line.empty()) continue;
                if (level == "warn" && line.find("[warn]") == std::string::npos && line.find("[error]") == std::string::npos &&
                    line.find("[Warn]") == std::string::npos && line.find("[Error]") == std::string::npos) continue;
                picked.push_back(line);
            }
            const size_t from = picked.size() > lines ? picked.size() - lines : 0;
            std::vector<std::string> items;
            for (size_t i = from; i < picked.size(); ++i) items.push_back(live::jsonString(picked[i]));
            return reply(200, "{\"lines\":" + live::jsonList(items) + "}");
        }
        return fail(404, "not found");
    }
    if (req.method != "POST") return fail(404, "not found");
    if (req.path == "play") {
        if (playing) return fail(409, "already playing");
        if (!m_gameLoaded) return fail(409, "the game code isn't loaded in the editor yet (build it there)");
        m_playRequest = true;
        MEALKIT_INFO("Agent link: play");
        return reply(200, "{\"ok\":true}");
    }
    if (req.path == "stop") {
        if (!playing) return reply(200, "{\"ok\":true,\"mode\":\"edit\"}");
        m_stopRequest = true;
        MEALKIT_INFO("Agent link: stop");
        return reply(200, "{\"ok\":true}");
    }
    if (req.path == "pause" || req.path == "resume" || req.path == "step") {
        if (!playing) return fail(409, "the game isn't playing");
        if (!m_simDebug) return fail(409, "no simulation running yet (the game may still be on its menu screen)");
        if (req.path == "step") {
            if (!m_simDebug->timeline().paused) return fail(409, "pause first");
            m_simDebug->stepOnce();
        } else m_simDebug->setPaused(req.path == "pause");
        const game::Timeline t = m_simDebug->timeline();
        return reply(200, std::string("{\"ok\":true,\"paused\":") + (t.paused ? "true" : "false") + ",\"live\":" + std::to_string(t.live) + "}");
    }
    if (req.path == "capture") {
        std::string name = formValue(req.body, "name");
        if (name.empty()) name = "capture";
        for (char c : name)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return fail(400, "name may contain only letters, digits, _ and -");
        if (!m_renderer) return fail(409, "no renderer");
        const std::string folder = m_project.directory + MEALKIT_SEP "build" MEALKIT_SEP "agent";
        createDirectories(folder);
        const std::string path = folder + MEALKIT_SEP + name + ".png";
        m_renderer->requestCapture(path.c_str());
        return reply(200, "{\"ok\":true,\"path\":" + live::jsonString(path) + ",\"note\":\"written after the next frame\"}");
    }
    return fail(404, "not found");
}

} // namespace mealkit::editor
