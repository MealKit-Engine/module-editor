#include "mealkit/editor/app/Editor.h"
#include "mealkit/editor/builds/SharedBuild.h"
#include "mealkit/editor/app/EditorColors.h"
#include "mealkit/core/Log.h"
#include "mealkit/core/Memory.h"
#include "mealkit/core/Profile.h"
#include "mealkit/core/Version.h"
#include "mealkit/editor/play/CodeLink.h"
#include "mealkit/editor/FieldEditor.h"
#include "mealkit/editor/ImGuiLayer.h"
#include "mealkit/editor/Strings.h"
#include "mealkit/game/InputRecord.h"
#include "mealkit/game/Scenario.h"
#include "mealkit/platform/FileDialog.h"
#include "mealkit/platform/Paths.h"
#include "mealkit/platform/Process.h"
#include "mealkit/platform/System.h"
#include "mealkit/platform/Window.h"
#include "mealkit/render/Environment.h"
#include "mealkit/render/ModelDraw.h"
#include "mealkit/render/SceneLights.h"
#include "mealkit/rhi/GpuCapture.h"
#include "mealkit/render/ModelDraw.h" // asset::ModelCache + its drawing
#include "mealkit/editor/app/EditorShared.h"

#include <algorithm>
#include <functional>
#include <cctype>
#include <filesystem>
#include <cmath>
#include <cstring>
#include <unordered_map>
#include <imgui.h>
#include <imgui_internal.h>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <ImGuizmo.h>

// The scene view: its window, tool bar, camera, pixel inspector, picking and the [UI] tab beside it
namespace mealkit::editor {
namespace {

using scene::Entity;

constexpr f32 kAreaEdgePick = 0.6f;   // clickable thickness of area edges (m)

// Intersection distance of a ray and a rotated box (center ± half in entity local space). Negative if it misses.
f32 rayBox(Vec3 origin, Vec3 dir, const scene::Transform& e, Vec3 center, Vec3 half) {
    const Quat inv{-e.rotation.x, -e.rotation.y, -e.rotation.z, e.rotation.w};
    const Vec3 o = rotate(inv, origin - e.position) - center;
    const Vec3 d = rotate(inv, dir);
    const f32 oa[3] = {o.x, o.y, o.z}, da[3] = {d.x, d.y, d.z}, ha[3] = {half.x, half.y, half.z};
    f32 tMin = -1e30f, tMax = 1e30f;
    for (int i = 0; i < 3; ++i) {
        if (std::fabs(da[i]) < 1e-8f) {
            if (oa[i] < -ha[i] || oa[i] > ha[i]) return -1.0f;
            continue;
        }
        f32 t1 = (-ha[i] - oa[i]) / da[i], t2 = (ha[i] - oa[i]) / da[i];
        if (t1 > t2) std::swap(t1, t2);
        tMin = std::max(tMin, t1);
        tMax = std::min(tMax, t2);
        if (tMin > tMax) return -1.0f;
    }
    if (tMax < 0.0f) return -1.0f;
    return tMin >= 0.0f ? tMin : 0.0f;
}

// Play view sizes (the Unity Game view's aspect list): the game gets the largest rectangle of that shape that fits the tab,
// centred, with black bars around it. A resolution keeps its shape and shows the scale it is drawn at
struct GameAspect {
    const char* label; // the first is "Free Aspect" (translated where shown)
    f32 w, h;          // 0: fill the tab
    bool resolution;
};

const GameAspect kGameAspects[] = {{"Free Aspect", 0, 0, false},   {"16:9", 16, 9, false},          {"16:10", 16, 10, false},
                                   {"4:3", 4, 3, false},           {"21:9", 21, 9, false},          {"1920x1080", 1920, 1080, true},
                                   {"1280x720", 1280, 720, true},  {"2560x1440", 2560, 1440, true}, {"1080x1920", 1080, 1920, true}};

constexpr u32 kGameAspectCount = sizeof(kGameAspects) / sizeof(kGameAspects[0]);

} // namespace

// The scene view is a dock tab with a clear background: the 3D picture stays on the back buffer (offscreen targets have no shadows) and fits this window's area.
// Docked windows are opaque, so it only works docked: let go while floating, it returns to the center.
void Editor::drawSceneWindow(unsigned int dockId) {
    ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockId);
    if (!m_sceneOpen) {
        // Closed: its dock space stays, and the 3D picture still on the back buffer is covered
        m_sceneVisible = m_sceneHovered = false;
        const ImVec2 min = central ? central->Pos : ImVec2(m_viewport.x, m_viewport.y);
        const ImVec2 max = central ? ImVec2(central->Pos.x + central->Size.x, central->Pos.y + central->Size.y) : ImVec2(m_viewport.x + m_viewport.width, m_viewport.y + m_viewport.height);
        ImGui::GetBackgroundDrawList()->AddRectFilled(min, max, ImGui::GetColorU32(ImGuiCol_MenuBarBg));
        return;
    }
    const ImGuiWindowFlags sceneFlags = ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
                                        ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoNavInputs; // with nav inputs, focus here would make ImGui claim the keyboard from the game
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    if (m_sceneMaximized) {
        // Maximized (Unity: double-click the tab): a window over the whole work area in place of the docked tab, which
        // stays in its node while the dock space shows nothing
        const ImGuiViewport* main = ImGui::GetMainViewport();
        ImGui::SetNextWindowPos(main->WorkPos);
        ImGui::SetNextWindowSize(main->WorkSize);
        ImGui::SetNextWindowViewport(main->ID);
        // In front of the full-screen dock-space host (which would otherwise take every click and the keyboard focus),
        // focused when it first appears so the game gets the keys
        const ImGuiWindow* shown = ImGui::FindWindowByName("##SceneMaximized");
        if (!shown || !shown->WasActive) ImGui::SetNextWindowFocus();
        m_sceneVisible = ImGui::Begin("##SceneMaximized", nullptr, sceneFlags | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking |
                                                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    } else {
        if (central) {
            const ImGuiWindow* existing = ImGui::FindWindowByName(kSceneWindow);
            if (!existing || (!existing->DockIsActive && !ImGui::IsMouseDown(ImGuiMouseButton_Left))) ImGui::SetNextWindowDockID(central->ID, ImGuiCond_Always);
        }
        if (m_sceneFrontFrames > 0) {
            --m_sceneFrontFrames;
            ImGui::SetNextWindowFocus();
        }
        m_sceneVisible = ImGui::Begin(iconTitle(icon::kCube, kSceneWindow).c_str(), m_mode == Mode::Edit ? &m_sceneOpen : nullptr, sceneFlags);
        // A double click on the tab maximizes the viewport (after Begin the last item is the window's tab)
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) m_sceneMaximized = true;
    }
    ImGui::PopStyleVar();
    m_sceneHovered = m_sceneVisible && ImGui::IsWindowHovered();
    if (m_sceneVisible) { // behind another tab it keeps its last size, so a playing game doesn't resize
        ImVec2 pos = ImGui::GetCursorScreenPos(), size = ImGui::GetContentRegionAvail();
        // The tool bar is one row along the top of the tab and the 3D picture starts below it. The row stays during play
        // (holding the play status) so starting and stopping don't resize the picture
        m_toolbarHeight = 0.0f;
        if (size.y > ImGui::GetFrameHeight() * 6.0f) {
            m_toolbarHeight = std::floor(ImGui::GetFrameHeight() + 8.0f);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            draw->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + m_toolbarHeight), ImGui::GetColorU32(ImGuiCol_WindowBg));
            // Maximize / restore at the row's right end; a double click on the row's empty part restores too
            const f32 toggleWidth = ImGui::GetFrameHeight();
            {
                const ImVec2 back = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos(ImVec2(pos.x + size.x - toggleWidth - 6.0f, pos.y + (m_toolbarHeight - ImGui::GetFrameHeight()) * 0.5f));
                if (iconButton(m_sceneMaximized ? icon::kRestore : icon::kMaximize,
                               m_sceneMaximized ? tr("Restore the layout (double-click the bar)") : tr("Maximize the viewport (double-click its tab)")))
                    m_sceneMaximized = !m_sceneMaximized;
                ImGui::SetCursorScreenPos(back);
                const ImVec2 mouse = ImGui::GetMousePos();
                if (m_sceneMaximized && ImGui::IsWindowHovered() && !ImGui::IsAnyItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) &&
                    mouse.y >= pos.y && mouse.y < pos.y + m_toolbarHeight)
                    m_sceneMaximized = false;
            }
            if (m_mode == Mode::Play) {
                // The play view size at the row's right end
                if (m_prefs.gameAspect >= kGameAspectCount) m_prefs.gameAspect = 0;
                const GameAspect& now = kGameAspects[m_prefs.gameAspect];
                const f32 comboWidth = ImGui::GetFontSize() * 8.0f;
                const ImVec2 back = ImGui::GetCursorScreenPos();
                ImGui::SetCursorScreenPos(ImVec2(pos.x + size.x - toggleWidth - comboWidth - 14.0f, pos.y + (m_toolbarHeight - ImGui::GetFrameHeight()) * 0.5f));
                ImGui::SetNextItemWidth(comboWidth);
                if (ImGui::BeginCombo("##gameAspect", m_prefs.gameAspect == 0 ? tr("Free Aspect") : now.label)) {
                    for (u32 i = 0; i < kGameAspectCount; ++i) {
                        const GameAspect& a = kGameAspects[i];
                        if (ImGui::Selectable(i == 0 ? tr("Free Aspect") : a.label, i == m_prefs.gameAspect)) {
                            m_prefs.gameAspect = i;
                            savePreferences(m_prefs);
                        }
                    }
                    ImGui::EndCombo();
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tr("Play view size: the game gets this shape, centred in the tab"));
                ImGui::SetCursorScreenPos(back);
                draw->AddText(ImVec2(pos.x + 10.0f, pos.y + (m_toolbarHeight - ImGui::GetFontSize()) * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled),
                              m_playStatus.empty() ? tr("Playing") : m_playStatus.c_str());
            }
            pos.y += m_toolbarHeight;
            size.y -= m_toolbarHeight;
        }
        // Play: the chosen shape, centred, black bars around it (the 3D picture and the game UI use only this rectangle)
        if (m_mode == Mode::Play && m_prefs.gameAspect > 0 && m_prefs.gameAspect < kGameAspectCount && size.x > 1.0f && size.y > 1.0f) {
            const GameAspect& a = kGameAspects[m_prefs.gameAspect];
            const f32 want = a.w / a.h;
            ImVec2 fit = size;
            if (size.x / size.y > want) fit.x = std::floor(size.y * want);
            else fit.y = std::floor(size.x / want);
            const ImVec2 at(std::floor(pos.x + (size.x - fit.x) * 0.5f), std::floor(pos.y + (size.y - fit.y) * 0.5f));
            ImDrawList* bars = ImGui::GetWindowDrawList();
            const ImU32 black = IM_COL32(0, 0, 0, 255);
            bars->AddRectFilled(pos, ImVec2(pos.x + size.x, at.y), black);
            bars->AddRectFilled(ImVec2(pos.x, at.y + fit.y), ImVec2(pos.x + size.x, pos.y + size.y), black);
            bars->AddRectFilled(ImVec2(pos.x, at.y), ImVec2(at.x, at.y + fit.y), black);
            bars->AddRectFilled(ImVec2(at.x + fit.x, at.y), ImVec2(pos.x + size.x, at.y + fit.y), black);
            if (a.resolution) { // the scale a fixed resolution is drawn at
                char scale[32];
                snprintf(scale, sizeof(scale), "%.2fx", static_cast<f64>(fit.x / a.w));
                bars->AddText(ImVec2(at.x + 6.0f, at.y + 4.0f), IM_COL32(255, 255, 255, 160), scale);
            }
            pos = at;
            size = fit;
        }
        m_viewport = {pos.x, pos.y, std::max(size.x, 1.0f), std::max(size.y, 1.0f)};
        // A 1 px border softens the edge between the bright 3D picture and the dark panels (play mode has its own orange frame)
        if (m_mode != Mode::Play)
            ImGui::GetWindowDrawList()->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), ImGui::GetColorU32(ImGuiCol_Border), 0.0f, 0,
                                                std::max(1.0f, ImGui::GetStyle().FontScaleDpi));
        ImGuizmo::SetAlternativeWindow(ImGui::FindWindowByName(m_sceneMaximized ? "##SceneMaximized" : kSceneWindow)); // GetCurrentWindow reads DLL data
    }
    ImGui::End();
}

// [UI] tab beside the viewport: the project's screens with "Open in MkUI" (the Designer edits them), and while playing the game's open
// screens with their values and binding errors (the ui module's panel)
void Editor::drawUiWorkspace() {
    m_uiPanelOpen = false;
    if (!m_uiPanel || !m_uiWorkspaceOpen) return;
    if (const ImGuiWindow* scene = ImGui::FindWindowByName(kSceneWindow); scene && scene->DockId)
        ImGui::SetNextWindowDockID(scene->DockId, ImGuiCond_FirstUseEver); // layouts saved before the tab existed
    if (m_uiFrontFrames > 0) { // asked to come to the front: keep asking until the tab shows (the dock node may not exist yet)
        --m_uiFrontFrames;
        m_sceneFrontFrames = 0;
        ImGui::SetNextWindowFocus();
    }
    const bool visible = ImGui::Begin(iconTitle(icon::kPreview, kUiWindow).c_str(), &m_uiWorkspaceOpen, ImGuiWindowFlags_NoCollapse);
    if (const ImGuiWindow* w = ImGui::FindWindowByName(kUiWindow); visible && m_uiFrontFrames > 0 && w && w->DockTabIsVisible) m_uiFrontFrames = 0; // GetCurrentWindow reads DLL data
    if (visible) {
        m_uiPanelOpen = true;
        m_uiPanel->draw(m_mode == Mode::Edit ? nullptr : m_gameUi);
    }
    ImGui::End();
}

// The mouse is on a window other than the scene view
bool Editor::sceneMouseBlocked() const { return ImGui::GetIO().WantCaptureMouse && !m_sceneHovered; }

// Toolbar overlaid on the viewport (top left) and axis gizmo (top right; clicking an axis views from that side)
void Editor::drawViewportToolbar() {
    if (m_viewport.width < 200.0f || m_viewport.height < 120.0f || m_toolbarHeight <= 0.0f) return;
    // One row docked along the top of the scene tab (drawSceneWindow reserves it), the 3D picture below. A narrow tab clips the end of the row
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoDocking |
                                   ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
    const f32 cubeSize = std::floor(ImGui::GetFrameHeight() * 3.0f); // axis gizmo in the picture's top right corner
    ImGui::SetNextWindowPos(ImVec2(m_viewport.x, m_viewport.y - m_toolbarHeight));
    ImGui::SetNextWindowSize(ImVec2(m_viewport.width - ImGui::GetFrameHeight() - 12.0f, m_toolbarHeight)); // the maximize button at the end
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    if (ImGui::Begin("##ViewportToolbar", nullptr, flags)) {
        auto tip = [](const char* text) {
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", text);
        };
        const f32 gap = ImGui::GetFontSize();
        const auto beginGroup = [&](int g) {
            if (g > 0) {
                ImGui::SameLine(0.0f, gap * 0.5f);
                const ImVec2 p = ImGui::GetCursorScreenPos();
                const f32 h = ImGui::GetFrameHeight();
                ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + h * 0.2f), ImVec2(p.x, p.y + h * 0.8f), ImGui::GetColorU32(ImGuiCol_Separator));
                ImGui::Dummy(ImVec2(1.0f, h));
                ImGui::SameLine(0.0f, gap * 0.5f);
            }
            ImGui::BeginGroup();
        };
        const auto endGroup = [](int) { ImGui::EndGroup(); };

        beginGroup(1);
        if (iconButton(icon::kArea, tr("Grid"), m_showGrid)) m_showGrid = !m_showGrid;
        endGroup(1);

        beginGroup(2);
        if (iconButton(m_ortho ? icon::kOrtho : icon::kPerspective, tr("Switch between perspective and orthographic (wheel zooms in orthographic)"))) m_ortho = !m_ortho;
        ImGui::SameLine(0, 2);
        const char* views[] = {tr("Lit"), tr("Wireframe"), tr("Normals"), tr("LOD Level"), tr("Overdraw"),
                               tr("Over Budget"), tr("Material Features"), tr("Base Color"), tr("Roughness"), tr("Metallic"),
                               tr("Emissive"), tr("Sun Only"), tr("Ambient Only"), tr("Reflections Only"), tr("Shadow Cascades"),
                               tr("Mip Level"), tr("Texel Density")};
        static_assert(sizeof(views) / sizeof(views[0]) == static_cast<size_t>(render::DebugView::Count), "one name per DebugView");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 7.0f);
        if (beginCombo("##viewMode", views[static_cast<int>(m_debugView)])) {
            for (u32 i = 0; i < static_cast<u32>(render::DebugView::Count); ++i) {
                const auto view = static_cast<render::DebugView>(i);
                ImGui::BeginDisabled(!m_renderer->supportsDebugView(view));
                if (ImGui::Selectable(views[i], m_debugView == view)) m_debugView = view;
                ImGui::EndDisabled();
            }
            ImGui::Separator();
            if (m_lookdev) {
                if (ImGui::Selectable(tr("Pixel Inspector"), m_lookdev->pixelInspect(), ImGuiSelectableFlags_NoAutoClosePopups)) m_lookdev->setPixelInspect(!m_lookdev->pixelInspect());
                ImGui::SetItemTooltip("%s", tr("Click the view to read a pixel: HDR value, luminance and final color"));
            }
            ImGui::EndCombo();
        }
        tip(tr("View Mode"));
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 4.5f);
        ImGui::DragFloat("##camSpeed", &m_cameraSpeed, 0.01f, 1.0f, 400.0f, "%.0f m/s", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
        tip(tr("Camera speed"));
        endGroup(2);

        beginGroup(4);
        if (iconButton(icon::kPerformance, tr("Viewport statistics (fps, draw calls, tick time)"), m_showStats)) m_showStats = !m_showStats;
        endGroup(4);

        // Game code: build button + state dot (green up to date, yellow sources changed / building, red failed; red opens the build log)
        beginGroup(3);
        const bool building = m_buildPanel.running() && m_buildPanel.kind() == BuildKind::GameCode;
        ImGui::BeginDisabled(m_project.directory.empty() || m_mode != Mode::Edit);
        if (iconButton(icon::kBuild, m_codeBuildFailed ? tr("Game code build failed: show the build log") : tr("Build Game Code (Hot Reload)"))) {
            if (m_codeBuildFailed && !building) showBuildOutput();
            else startBuild(BuildKind::GameCode);
        }
        ImGui::EndDisabled();
        ImVec4 dot = ImVec4(0.45f, 0.85f, 0.5f, 1.0f);
        const char* dotTip = tr("Game code is up to date");
        if (building) {
            dot = ImVec4(0.95f, 0.80f, 0.35f, 0.5f + 0.5f * std::sin(static_cast<f32>(m_time) * 6.0f));
            dotTip = tr("Building game code...");
        } else if (m_codeBuildFailed) {
            dot = ImVec4(1.0f, 0.45f, 0.4f, 1.0f);
            dotTip = tr("Game code build failed");
        } else if (m_codeStale) {
            dot = ImVec4(0.95f, 0.80f, 0.35f, 1.0f);
            dotTip = tr("Sources are newer than the game code: build needed");
        }
        ImGui::SameLine(0, 4);
        {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const f32 r = ImGui::GetFontSize() * 0.3f;
            ImGui::Dummy(ImVec2(r * 2.0f, ImGui::GetFrameHeight()));
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + r, p.y + ImGui::GetFrameHeight() * 0.5f), r, ImGui::GetColorU32(dot));
            tip(dotTip);
        }
        endGroup(3);
    }
    ImGui::End();
    ImGui::PopStyleVar(2);

    if (m_showStats) {
        const game::FrameSample s = m_perf.sample();
        ImGui::SetNextWindowPos(ImVec2(m_viewport.x + 8.0f, m_viewport.y + 8.0f));
        ImGui::SetNextWindowBgAlpha(0.6f);
        const ImGuiWindowFlags statFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                           ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking |
                                           ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoInputs;
        if (ImGui::Begin("##ViewportStats", nullptr, statFlags)) {
            ImGui::Text("%.0f fps  %.2f ms", s.fps, s.frameMs);
            if (s.hasRenderer) ImGui::Text("%s %u", tr("Draw calls"), s.drawCalls);
            if (s.hasGame) ImGui::Text("%s %.2f ms  #%u", tr("Tick"), s.simMsPerTick, s.tick);
        }
        ImGui::End();
    }

    // Axis gizmo: when ImGuizmo rotates the view matrix, convert back to camera angles/position
    const f32 size = cubeSize;
    Mat4 view = m_view;
    const f32 pivot = 10.0f; // orbits around the point this far ahead
    ImGuizmo::ViewManipulate(&view.m[0][0], pivot, ImVec2(m_viewport.x + m_viewport.width - size - 8.0f, m_viewport.y + 8.0f),
                             ImVec2(size, size), IM_COL32(0, 0, 0, 0));
    if (ImGuizmo::IsUsingViewManipulate() || std::memcmp(&view, &m_view, sizeof(view)) != 0) {
        // Row vector view matrix: column 2 is forward, camera position = -t * R^T
        const Vec3 forward = normalize(Vec3{view.m[0][2], view.m[1][2], view.m[2][2]});
        const Vec3 t{view.m[3][0], view.m[3][1], view.m[3][2]};
        m_cameraPos = {-(t.x * view.m[0][0] + t.y * view.m[0][1] + t.z * view.m[0][2]),
                       -(t.x * view.m[1][0] + t.y * view.m[1][1] + t.z * view.m[1][2]),
                       -(t.x * view.m[2][0] + t.y * view.m[2][1] + t.z * view.m[2][2])};
        m_cameraYaw = std::atan2(forward.x, forward.z);
        m_cameraPitch = std::clamp(std::asin(std::clamp(forward.y, -1.0f, 1.0f)), -1.55f, 1.55f);
        m_view = view;
    }
}

// Floor (y = 0) grid: only around under the camera, spaced by the snap move unit. Drawn as thin boxes so it has depth
void Editor::addGrid(render::DrawList& out) const {
    f32 cell = m_prefs.snapMove; // snap move unit; grouped if too dense
    while (cell < 0.25f) cell *= 2.0f;
    const int half = 40;
    const f32 cx = std::round(m_cameraPos.x / cell) * cell, cz = std::round(m_cameraPos.z / cell) * cell;
    const f32 length = cell * half * 2.0f, thick = cell * 0.025f;
    const render::MeshId box = m_models->boxMesh();
    for (int i = -half; i <= half; ++i) {
        const bool major = (static_cast<int>(std::round((cx + i * cell) / cell)) % 10) == 0;
        render::InstanceData line;
        line.color = major ? 0xFF303030 : 0xFF585858;
        line.position = {cx + i * cell, 0.01f, cz};
        line.scale = {major ? thick * 2.0f : thick, 0.004f, length};
        out.add(box, line);
        const bool majorZ = (static_cast<int>(std::round((cz + i * cell) / cell)) % 10) == 0;
        line.color = majorZ ? 0xFF303030 : 0xFF585858;
        line.position = {cx, 0.01f, cz + i * cell};
        line.scale = {length, 0.004f, majorZ ? thick * 2.0f : thick};
        out.add(box, line);
    }
}

// ---------------------------------------------------------------- Input

Vec3 Editor::cameraForward() const {
    return {std::sin(m_cameraYaw) * std::cos(m_cameraPitch), std::sin(m_cameraPitch),
            std::cos(m_cameraYaw) * std::cos(m_cameraPitch)};
}

// Pixel inspector (ROADMAP T2): with the switch on (View Mode list), the left button over the scene view reads the pixel under it and dragging keeps reading
// (Alt + left still orbits). The values come from Renderer::pixelInspect(): the HDR color before post, after exposure, luminance and the final sRGB.
// The same switch makes the [Look Dev] image read its own pixels (the render module's panel)
void Editor::drawPixelInspector() {
    if (!m_lookdev || !m_lookdev->pixelInspect() || !m_renderer || m_viewport.width < 200.0f || m_viewport.height < 120.0f) return;
    ImGuiIO& io = ImGui::GetIO();
    const f32 scale = io.DisplayFramebufferScale.x; // ImGui points to pixels
    const auto read = [&](f32 x, f32 y) {
        m_renderer->inspectPixel(static_cast<u32>(std::max(0.0f, x * scale)), static_cast<u32>(std::max(0.0f, y * scale)));
        m_pixelRead = true;
        m_pixelPointX = x;
        m_lookdev->forgetPixel();
    };
    const ImVec2 mouse = io.MousePos;
    const bool inViewport = mouse.x >= m_viewport.x && mouse.y >= m_viewport.y && mouse.x < m_viewport.x + m_viewport.width && mouse.y < m_viewport.y + m_viewport.height;
    if (m_pixelAutoX >= 0) read(static_cast<f32>(m_pixelAutoX) / scale, static_cast<f32>(m_pixelAutoY) / scale);
    else if (inViewport && !sceneMouseBlocked() && !io.KeyAlt && !m_orbiting && ImGui::IsMouseDown(ImGuiMouseButton_Left)) read(mouse.x, mouse.y);
    if (m_lookdev->pixelAsked()) return; // the last read was in the Look Dev image, which shows it
    // On the side away from the pixel read last, so the readout does not cover it (the final color includes what is drawn over the scene)
    const bool right = m_pixelPointX < m_viewport.x + m_viewport.width * 0.5f;
    ImGui::SetNextWindowPos(ImVec2(right ? m_viewport.x + m_viewport.width - 8.0f : m_viewport.x + 8.0f, m_viewport.y + m_viewport.height - 8.0f), ImGuiCond_Always,
                            ImVec2(right ? 1.0f : 0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.82f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                                   ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("##PixelReadout", nullptr, flags)) m_lookdev->drawReadout(m_pixelRead ? m_renderer->pixelInspect() : render::PixelInspect{});
    ImGui::End();
}

void Editor::updateCamera(f64 dt) {
    ImGuiIO& io = ImGui::GetIO();
    if (m_mode != Mode::Edit) {
        m_looking = false;
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        return;
    }
    const ImVec2 mouse = io.MousePos;
    const bool inViewport = mouse.x >= m_viewport.x && mouse.y >= m_viewport.y &&
                            mouse.x < m_viewport.x + m_viewport.width && mouse.y < m_viewport.y + m_viewport.height;

    // 2D projects (mealkit.project view2d): always orthographic, looking along +z at the XY plane; no turning
    const bool flat = m_project.settings.view2d;
    if (flat) {
        m_ortho = true;
        m_cameraYaw = 0.0f;
        m_cameraPitch = 0.0f;
        m_orbiting = false;
    }
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && inViewport && !sceneMouseBlocked()) m_looking = true;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) m_looking = false;
    m_window->setCursorCaptured(m_looking);

    const Vec3 forward = cameraForward();
    const Vec3 right = normalize(cross({0, 1, 0}, forward));
    const Vec3 up = cross(forward, right);
    Input& input = m_window->input();

    if (m_looking) {
        io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
        if (!flat) {
            m_cameraYaw += input.mouseDeltaX() * 0.0035f;
            m_cameraPitch = std::clamp(m_cameraPitch - input.mouseDeltaY() * 0.0035f, -1.55f, 1.55f);
        }
        if (io.MouseWheel != 0.0f)
            m_cameraSpeed = std::clamp(m_cameraSpeed * std::pow(1.25f, io.MouseWheel), 1.0f, 400.0f);
        Vec3 move{};
        const Vec3 ahead = flat ? Vec3{0, 1, 0} : forward; // 2D: W/S move up and down on the plane
        if (ImGui::IsKeyDown(ImGuiKey_W)) move += ahead;
        if (ImGui::IsKeyDown(ImGuiKey_S)) move -= ahead;
        if (ImGui::IsKeyDown(ImGuiKey_D)) move += right;
        if (ImGui::IsKeyDown(ImGuiKey_A)) move -= right;
        if (ImGui::IsKeyDown(ImGuiKey_E)) move += Vec3{0, 1, 0};
        if (ImGui::IsKeyDown(ImGuiKey_Q)) move -= Vec3{0, 1, 0};
        const f32 speed = m_cameraSpeed * (io.KeyShift ? 3.0f : 1.0f);
        m_cameraPos += normalize(move) * (speed * static_cast<f32>(dt));
    } else {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        // Alt + left drag: orbit around the selected object (or 10 m ahead if none)
        if (!flat && io.KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && inViewport && !sceneMouseBlocked()) {
            const Entity* e = selected();
            m_orbitPivot = e ? scene::worldTransform(m_scene, *e).position : m_cameraPos + forward * 10.0f;
            m_orbiting = true;
        }
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_orbiting = false;
        if (m_orbiting) {
            const f32 dist = length(m_orbitPivot - m_cameraPos);
            m_cameraYaw += io.MouseDelta.x * 0.006f;
            m_cameraPitch = std::clamp(m_cameraPitch - io.MouseDelta.y * 0.006f, -1.55f, 1.55f);
            m_cameraPos = m_orbitPivot - cameraForward() * dist;
        } else if (inViewport && !sceneMouseBlocked()) {
            if (io.MouseWheel != 0.0f) {
                if (m_ortho) { // orthographic: screen size
                    m_orthoHalfHeight = std::clamp(m_orthoHalfHeight * std::pow(0.85f, io.MouseWheel), 0.5f, 500.0f);
                } else { // toward where the mouse points (15% of the distance at a time if it hits an object)
                    Vec3 origin, dir;
                    mouseRay(mouse.x, mouse.y, &origin, &dir);
                    f32 hit = 0.0f;
                    const f32 step = raycast(origin, dir, &hit) ? std::max(0.5f, hit * 0.15f) : 3.0f;
                    m_cameraPos += dir * (io.MouseWheel * step);
                }
            }
            if (ImGui::IsMouseDown(ImGuiMouseButton_Middle)) { // middle button drag: pan
                const f32 scale = m_ortho ? m_orthoHalfHeight * 2.0f / std::max(m_viewport.height, 1.0f) : 0.03f;
                m_cameraPos += (right * -input.mouseDeltaX() + up * input.mouseDeltaY()) * scale;
            }
        }
    }
}

Mat4 Editor::projection(f32 aspect) const {
    if (!m_ortho) return perspectiveReversedZ(kFovY, aspect, 0.1f, 2000.0f);
    // zNear -500 so objects behind the camera are visible too
    return orthographicReversedZ(m_orthoHalfHeight, aspect, -500.0f, 2000.0f);
}

void Editor::mouseRay(f32 mouseX, f32 mouseY, Vec3* origin, Vec3* dir) const {
    const f32 nx = (mouseX - m_viewport.x) / std::max(m_viewport.width, 1.0f) * 2.0f - 1.0f;
    const f32 ny = 1.0f - (mouseY - m_viewport.y) / std::max(m_viewport.height, 1.0f) * 2.0f;
    const f32 aspect = m_viewport.width / std::max(m_viewport.height, 1.0f);
    const Vec3 forward = cameraForward();
    const Vec3 right = normalize(cross({0, 1, 0}, forward));
    const Vec3 up = cross(forward, right);
    if (m_ortho) {
        *origin = m_cameraPos + right * (nx * m_orthoHalfHeight * aspect) + up * (ny * m_orthoHalfHeight) - forward * 500.0f;
        *dir = forward;
        return;
    }
    const f32 tanHalf = std::tan(kFovY * 0.5f);
    *origin = m_cameraPos;
    *dir = normalize(forward + right * (nx * tanHalf * aspect) + up * (ny * tanHalf));
}

// Number keys 1~9: go to a saved camera position; Ctrl+number: save the current position (per scene in build\editor\<scene>.view)
void Editor::handleBookmarks() {
    const ImGuiIO& io = ImGui::GetIO();
    if (m_mode != Mode::Edit || io.WantTextInput || m_looking || io.KeyAlt || io.KeyShift) return;
    for (int i = 0; i < 9; ++i) {
        if (!ImGui::IsKeyPressed(static_cast<ImGuiKey>(ImGuiKey_1 + i), false)) continue;
        CameraBookmark& b = m_bookmarks[i];
        if (io.KeyCtrl) {
            b = {true, m_cameraPos, m_cameraYaw, m_cameraPitch};
            saveViewState();
            setStatus(trf("Camera bookmark %d saved", i + 1));
        } else if (b.set) {
            m_cameraPos = b.position;
            m_cameraYaw = b.yaw;
            m_cameraPitch = b.pitch;
        } else {
            setStatus(trf("No camera bookmark %d (Ctrl+%d saves one)", i + 1, i + 1));
        }
    }
}

// Terrain of a terrain object (its heightmap from the model cache; edited in MkRender)
asset::Terrain* Editor::terrainOf(const scene::Entity& e) const {
    return e.is(scene::kTypeTerrain) ? m_models->terrain(scene::terrainFile(e)) : nullptr;
}

u32 Editor::raycast(Vec3 origin, Vec3 dir, f32* distance, const std::vector<u32>& skip) const {
    u32 best = 0;
    f32 bestT = 1e30f;
    for (const Entity& e : m_scene.entities) {
        if (isLocked(e) || isHidden(e) || std::find(skip.begin(), skip.end(), e.id) != skip.end()) continue;
        const scene::Transform w = scene::worldTransform(m_scene, e);
        if (isArea(e)) { // areas are selected by clicking edges (clicking inside selects objects inside)
            Vec3 centers[12], halves[12];
            areaEdges(w.scale * 0.5f, kAreaEdgePick, centers, halves);
            for (int i = 0; i < 12; ++i) {
                const f32 t = rayBox(origin, dir, w, centers[i], halves[i]);
                if (t >= 0.0f && t < bestT) {
                    bestT = t;
                    best = e.id;
                }
            }
            continue;
        }
        if (e.is(scene::kTypeScatter)) continue; // selected from the scene tree (instances aren't pickable)
        if (const asset::Terrain* terrain = terrainOf(e)) { // the surface, not its box (objects above stay clickable)
            const f32 t = asset::raycastTerrain(terrain->map, w.position, w.scale, origin, dir, bestT);
            if (t >= 0.0f && t < bestT) {
                bestT = t;
                best = e.id;
            }
            continue;
        }
        Vec3 center, half;
        pickBounds(e, w, &center, &half);
        const f32 t = rayBox(origin, dir, w, center, half);
        if (t >= 0.0f && t < bestT) {
            bestT = t;
            best = e.id;
        }
    }
    *distance = bestT;
    return best;
}

// Box used for picking/snapping to the floor (object-relative, before rotation): models use their bounding box, markers a small box
void Editor::pickBounds(const Entity& e, const scene::Transform& w, Vec3* center, Vec3* half) const {
    *center = {};
    *half = (isMarker(e) ? kSpawnSize : w.scale) * 0.5f;
    if (const asset::Model* model = e.model.empty() ? nullptr : m_models->get(e.model)) {
        const Vec3 c = (model->boundsMin + model->boundsMax) * 0.5f, h = (model->boundsMax - model->boundsMin) * 0.5f;
        *center = {c.x * w.scale.x, c.y * w.scale.y, c.z * w.scale.z};
        *half = {std::fabs(h.x * w.scale.x), std::fabs(h.y * w.scale.y), std::fabs(h.z * w.scale.z)};
    }
}

bool Editor::isSelected(u32 id) const {
    return id && (id == m_selected || std::find(m_multi.begin(), m_multi.end(), id) != m_multi.end());
}

void Editor::drawPlayFrame() {
    if (m_mode != Mode::Play) return;
    const ImVec2 a(m_viewport.x, m_viewport.y), b(m_viewport.x + m_viewport.width, m_viewport.y + m_viewport.height);
    ImGui::GetBackgroundDrawList()->AddRect(a, b, ImGui::GetColorU32(color::kPlay), 0.0f, 0, 4.0f);
}

void Editor::drawEmptyViewport() {
    // A small card at the top of the picture, under every other window, that the user can close (the status bar keeps the game code status)
    if (m_mode != Mode::Edit || m_gameLoaded || m_project.directory.empty() || m_noGameHintClosed || !m_sceneVisible) return;
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings |
                                   ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;
    ImGui::SetNextWindowPos(ImVec2(m_viewport.x + m_viewport.width * 0.5f, m_viewport.y + 12.0f), ImGuiCond_Always, ImVec2(0.5f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.9f);
    if (ImGui::Begin("##NoGameCode", nullptr, flags)) {
        // Close at the right end of the first row; it stays closed until the project is opened again
        const auto closeButton = [this] {
            ImGui::SameLine();
            if (iconButton(icon::kClose, tr("Hide"))) m_noGameHintClosed = true;
        };
        if (!projectHas("game")) { // kernel-only or without the game module: there is no game for the editor to load
            ImGui::TextUnformatted(tr("This project has no game module, so there is nothing to play here."));
            closeButton();
            ImGui::TextDisabled("%s", tr("Add engine modules in Window > Modules."));
            if (ImGui::Button(tr("Modules"))) m_modulesOpen = true;
            ImGui::End();
            return;
        }
        if (!hasCompiler()) {
            ImGui::TextUnformatted(m_gameStatus.c_str());
            closeButton();
            ImGui::End();
            return;
        }
        ImGui::TextUnformatted(tr("The game code is not built yet. Build it to play."));
        closeButton();
        ImGui::BeginDisabled(m_buildPanel.running());
        if (iconButton(icon::kBuild, tr("Build Game Code"))) startBuild(BuildKind::GameCode);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (iconButton(icon::kLog, tr("Build Output"))) showBuildOutput();
    }
    ImGui::End();
}

} // namespace mealkit::editor
