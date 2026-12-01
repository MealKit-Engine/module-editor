#pragma once

#include "mealkit/core/Math.h"
#include "mealkit/core/Types.h"

#include <imgui.h>

// Constants shared by the Editor class's source files
namespace mealkit::editor {

inline constexpr f32 kFovY = 60.0f * 3.14159265f / 180.0f;
inline constexpr const char* kSceneWindow = "Viewport###SceneView";
inline constexpr const char* kUiWindow = "UI###UiWorkspace";
inline const Vec3 kSpawnSize{0.8f, 1.8f, 0.8f};
// The 12 edges of an area box: center and half size in object local (scaled) space
inline void areaEdges(Vec3 half, f32 thickness, Vec3 centers[12], Vec3 halves[12]) {
    const f32 t = thickness * 0.5f;
    int n = 0;
    for (int a = -1; a <= 1; a += 2)
        for (int b = -1; b <= 1; b += 2) {
            const f32 fa = static_cast<f32>(a), fb = static_cast<f32>(b);
            centers[n] = {0.0f, fa * half.y, fb * half.z}, halves[n++] = {half.x + t, t, t}; // x direction
            centers[n] = {fa * half.x, 0.0f, fb * half.z}, halves[n++] = {t, half.y + t, t}; // y direction
            centers[n] = {fa * half.x, fb * half.y, 0.0f}, halves[n++] = {t, t, half.z + t}; // z direction
        }
}

} // namespace mealkit::editor
