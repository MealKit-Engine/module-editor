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

// What the 3D view draws: environment, scene objects, look dev and camera previews
namespace mealkit::editor {
namespace {

using scene::Entity;

constexpr f32 kAreaEdgeDraw = 0.0025f; // area edge thickness (fraction of camera distance, so it's visible from afar)

} // namespace

void Editor::renderUi(bool frameActive) { m_imgui.render(*m_renderer, frameActive); }

void Editor::fillEnvironment(render::FrameParams& frame) const {
    const scene::Environment& env = m_scene.environment;
    frame.sunDirection = env.sunDirection;
    frame.sunColor = env.sunColor;
    frame.skyColor = env.skyColor;
    frame.groundColor = env.groundColor;
    frame.fogColor = env.fogColor;
    frame.fogDensity = env.fogDensity;
    frame.environment = m_models->environment(env.hdri);
    frame.environmentIntensity = env.hdriIntensity;
    frame.environmentRotation = env.hdriRotation * (3.14159265f / 180.0f);
    frame.post = render::postParams(*m_models, env.post);
    m_lightList.clear();
    render::addSceneLights(m_scene, m_lightList);
    frame.lights = m_lightList.data();
    frame.lightCount = static_cast<u32>(m_lightList.size());
}

u32 Editor::probeMaxCount() const { return std::clamp<u32>(m_project.settings.probeMaxCount, 1, render::kMaxReflectionProbes); }

void Editor::buildSceneView(render::FrameParams& frame, render::DrawList& out) const {
    frame.viewport = m_viewport;
    frame.viewProj = m_view * m_proj;
    frame.cameraPos = previewing() ? m_previewPose.position : m_cameraPos;
    fillEnvironment(frame);
    render::probes(*m_models, m_scene, m_probeList);
    frame.probes = m_probeList.data();
    frame.probeCount = static_cast<u32>(m_probeList.size());
    frame.debugView = m_debugView;
    addSceneObjects(out, m_cameraPos, false);
    if (m_showGrid && m_mode == Mode::Edit && !m_automated) addGrid(out); // automated captures/golden images have no grid
}

void Editor::addSceneObjects(render::DrawList& out, Vec3 eye, bool gameView) const {
    const render::MeshId box = m_models->boxMesh();
    for (const Entity& e : m_scene.entities) {
        if (gameView && !scene::visibleInGame(e, m_gameTypes)) continue;
        if (!gameView && isHidden(e)) continue;
        const scene::Transform world = scene::worldTransform(m_scene, e);
        if (isArea(e)) { // invisible area: only edges, so the inside isn't hidden
            Vec3 centers[12], halves[12];
            const f32 thickness = std::max(0.05f, length(world.position - eye) * kAreaEdgeDraw);
            areaEdges(world.scale * 0.5f, thickness, centers, halves);
            for (int i = 0; i < 12; ++i) {
                render::InstanceData edge;
                edge.position = world.position + rotate(world.rotation, centers[i]);
                edge.rotation = world.rotation;
                edge.scale = halves[i] * 2.0f;
                edge.color = e.color;
                edge.flags = isSelected(e.id) ? render::kInstanceHighlight : 0u;
                out.add(box, edge);
            }
            continue;
        }
        if (e.is(scene::kTypeScatter)) { // instances only (the layer object itself has no shape)
            render::addScatter(out, *m_models, e, eye, !gameView && isSelected(e.id) ? render::kInstanceHighlight : 0u);
            continue;
        }
        if (e.is(scene::kTypeSprite)) { // image quad (render/Sprites.h)
            if (m_sprites) render::addSprite(out, *m_sprites, e, world);
            continue;
        }
        if (e.is(scene::kTypeTilemap)) { // painted grid of sheet cells; the whole grid (up to kMaxSpritesPerFrame) when no view rect is known
            if (m_sprites) render::addTilemap(out, *m_sprites, e, world);
            continue;
        }
        if (e.is(scene::kTypeTerrain)) { // axis-aligned, rotation ignored (like the collision)
            if (asset::Terrain* terrain = terrainOf(e))
                render::addTerrain(out, *m_models, *terrain, world.position, world.scale, e.color,
                                     !gameView && isSelected(e.id) ? render::kInstanceHighlight : 0u, eye);
            continue;
        }
        render::InstanceData inst;
        inst.position = world.position;
        inst.rotation = world.rotation;
        inst.scale = isMarker(e) ? kSpawnSize : world.scale;
        inst.color = e.color;
        inst.flags = e.flags;
        if (e.is(scene::kTypePointLight)) { // point light: a small box in the light's color (so it doesn't block the light)
            inst.scale = {0.2f, 0.2f, 0.2f};
            inst.color = scene::readObject<scene::PointLightFields>(e).color.value;
        }
        if (!gameView && isSelected(e.id)) inst.flags |= render::kInstanceHighlight;
        const asset::Model* model = e.model.empty() ? nullptr : m_models->get(e.model);
        const render::MeshId mesh = model ? m_models->pickLod(*model, eye, world.position, world.scale) : box;
        if (model && m_debugView != render::DebugView::None && !gameView) { // view modes: drawn LOD level, over budget
            for (u32 lod = 0; lod < model->lodCount; ++lod)
                if (model->lods[lod] == mesh) inst.flags |= lod << render::kInstanceLodShift;
            if (!model->budgetProblems.empty()) inst.flags |= render::kInstanceOverBudget;
        }
        if (model) render::addModel(out, *model, mesh, inst, scene::animField(e), m_animTime); // skinned models use the clip from the anim field
        else out.add(mesh, inst);
    }
}

void Editor::renderLookdev(render::Renderer& renderer, f64 dt) {
    if (m_models) m_thumbnails.render(renderer, *m_models);
    if (!m_lookdev || !m_lookdevOpen || !m_models) return;
    // Follows the model picked in [Assets] (picking another kind of file keeps the previous model)
    const size_t extDot = m_assetSelected.find_last_of('.'); // a file without an extension (or a folder) has none
    const std::string ext = extDot != std::string::npos ? m_assetSelected.substr(extDot) : std::string();
    if (ext == ".glb" || ext == ".gltf") m_lookdev->setModel(m_assetSelected);
    m_lookdev->render(renderer, *m_models, static_cast<render::LightingModel>(m_project.settings.lightingModel), dt);
}

bool Editor::previewCutscene(const std::string& name) {
    if (m_previewCutscenes.count() == 0) m_previewCutscenes.load();
    m_previewBrain.load(scene::Scene{});
    if (!m_previewBrain.playCutscene(m_previewCutscenes, name)) {
        setStatus(trf("Cutscene '%s' has no playable camera clip (see the log)", name.c_str()), true);
        return false;
    }
    m_lookThrough = 0;
    m_cutscenePreview = name;
    m_previewSeconds = 0.0f;
    return true;
}

void Editor::updateCameraPreview(f64 dt, f32 aspect) {
    if (m_mode != Mode::Edit || m_looking || ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        m_lookThrough = 0;
        m_cutscenePreview.clear();
    }
    if (m_lookThrough && !m_scene.find(m_lookThrough)) m_lookThrough = 0;
    if (!previewing()) return;
    camera::BrainInput in;
    in.defaultFov = kFovY * (180.0f / 3.14159265f);
    if (!m_cutscenePreview.empty()) {
        in.dt = static_cast<f32>(std::min(dt, 0.1));
        std::vector<std::string> events;
        m_previewBrain.update(in, &events);
        m_previewSeconds += in.dt;
        if (m_feedback)
            for (const std::string& row : events) m_feedback->play(row, m_previewBrain.pose().position);
        if (!m_previewBrain.cutscenePlaying()) m_cutscenePreview.clear(); // the end: back to the editor camera
    } else {
        // Only this camera active, in a flattened copy (edits to its fields show at once)
        scene::Scene flat = scene::flattened(m_scene);
        for (scene::Entity& e : flat.entities) {
            if (!e.is(scene::kTypeVirtualCamera)) continue;
            std::erase_if(e.fields, [](const auto& f) { return f.first == "active"; });
            e.fields.emplace_back("active", e.id == m_lookThrough ? "true" : "false");
        }
        m_previewBrain.load(flat);
        m_previewBrain.update(in);
    }
    if (!previewing()) return;
    m_previewPose = m_previewBrain.pose();
    const Vec3 forward = m_previewPose.forward();
    m_view = lookAtLH(m_previewPose.position, m_previewPose.position + forward, rotate(m_previewPose.rotation, Vec3{0, 1, 0}));
    m_proj = perspectiveReversedZ(m_previewPose.fovDegrees * (3.14159265f / 180.0f), aspect, 0.1f, 2000.0f);
    drawCameraPreviewLabel();
}

void Editor::drawCameraPreviewLabel() {
    if (m_automated) return; // captures show only the camera's picture
    char text[200];
    if (!m_cutscenePreview.empty())
        std::snprintf(text, sizeof(text), tr("Cutscene %s  %.1f s  (Esc stops)"), m_cutscenePreview.c_str(),
                      static_cast<double>(m_previewSeconds));
    else {
        const scene::Entity* e = m_scene.find(m_lookThrough);
        std::snprintf(text, sizeof(text), tr("Looking through %s  (Esc stops)"), e ? e->name.c_str() : "?");
    }
    ImGui::GetForegroundDrawList()->AddText(ImVec2(m_viewport.x + 12.0f, m_viewport.y + 40.0f), IM_COL32(255, 220, 90, 255), text);
}

} // namespace mealkit::editor
