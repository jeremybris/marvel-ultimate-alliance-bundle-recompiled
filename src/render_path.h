#pragma once

#include <cstdint>
#include <string>
#include <string_view>

#include "graphics_backend.h"

namespace mua {

// The launcher's Render path choice (mua_render_path): where the console's render targets (EDRAM) are drawn.
//   Accurate: in pixel shaders, with rasterizer-ordered views (Direct3D 12 "rov") or fragment shader interlock
//             (Vulkan "fsi"). AMD FSR 3.1 and NVIDIA DLSS need it.
//   Fast:     in host render targets (Direct3D 12 "rtv", Vulkan "fbo").
//   Automatic: Fast on Intel graphics under Direct3D 12, otherwise what marvel_ultimate_alliance.toml sets.
// Measured on an Intel Arc B390 (driver 32.0.101.9175), Gold Edition at 2560x1440, the same saved game: 26 fps
// Accurate, 55 fps Fast; at 1280x720, 34 fps against a CPU-limited 149 fps.
enum class RenderPath { kAuto, kPixelShader, kHostRenderTargets };

inline constexpr char kRenderPathKey[] = "mua_render_path";
inline constexpr std::string_view kRenderPathAuto = "auto";
inline constexpr std::string_view kRenderPathPixelShader = "accurate";
inline constexpr std::string_view kRenderPathHostRenderTargets = "fast";

inline constexpr uint32_t kIntelVendorId = 0x8086;

// Anything but the two explicit choices is Automatic, so a damaged or older setting falls back to it.
inline RenderPath ParseRenderPath(std::string_view setting) {
  if (setting == kRenderPathPixelShader) {
    return RenderPath::kPixelShader;
  }
  if (setting == kRenderPathHostRenderTargets) {
    return RenderPath::kHostRenderTargets;
  }
  return RenderPath::kAuto;
}

// Whether Automatic picks host render targets for this graphics card.
inline bool PrefersHostRenderTargets(GraphicsBackend backend, uint32_t vendor_id) {
  return backend == GraphicsBackend::kDirect3D12 && vendor_id == kIntelVendorId;
}

// The backend's render_target_path_* value for the choice. `configured` is the value the configuration files set,
// which Automatic keeps on every graphics card it has no preference for.
inline std::string RenderTargetPathFor(RenderPath choice, GraphicsBackend backend, uint32_t vendor_id,
                                       std::string_view configured) {
  const bool d3d12 = backend == GraphicsBackend::kDirect3D12;
  switch (choice) {
    case RenderPath::kPixelShader:
      return d3d12 ? "rov" : "fsi";
    case RenderPath::kHostRenderTargets:
      return d3d12 ? "rtv" : "fbo";
    case RenderPath::kAuto:
      break;
  }
  return PrefersHostRenderTargets(backend, vendor_id) ? std::string("rtv") : std::string(configured);
}

// The startup log line for the choice and the path it resolved to.
inline std::string RenderPathLogText(RenderPath choice, GraphicsBackend backend, uint32_t vendor_id,
                                     std::string_view path) {
  const std::string_view label = choice == RenderPath::kPixelShader         ? "Accurate"
                                 : choice == RenderPath::kHostRenderTargets ? "Fast"
                                                                            : "Automatic";
  std::string text = "Render path: " + std::string(label) + " | target=" + std::string(path.empty() ? "default" : path);
  if (choice == RenderPath::kAuto && PrefersHostRenderTargets(backend, vendor_id)) {
    text += " (Intel graphics: host render targets)";
  }
  return text;
}

}  // namespace mua
