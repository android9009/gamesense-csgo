#pragma once
#include <cstdint>

namespace skeet::client {
class ClientRuntimeStorage;
struct EngineRuntimeBindings;
}
namespace skeet::ui {
class RendererBackend;
}
namespace skeet::skins {
// 3D item preview for the skinchanger Item panel: renders the selected
// weapon/knife (with its paintkit) into an engine render target through a
// C_MergedMDL and exposes the target's raw D3D texture to the menu backend.
// Any missing pattern/interface degrades to the flat icon (return -1).
inline constexpr std::int32_t preview_rt_width = 512;
inline constexpr std::int32_t preview_rt_height = 320;

// Called once from menu composition with the canonical runtime storage,
// engine bindings and the menu renderer backend. Resolves interfaces,
// client.dll patterns and the cosmetic entity offsets used to locate a
// live econ view (vtable source) at render time.
void preview_attach(client::ClientRuntimeStorage& storage,
                    const client::EngineRuntimeBindings& engine,
                    ui::RendererBackend& backend);

// Render-thread entry used by the Item panel draw. Returns a backend
// texture index for the current selection, or -1 to draw the icon instead.
std::int32_t preview_texture(std::int32_t definition, std::int32_t paint, float wear,
                             std::int32_t seed);
} // namespace skeet::skins
