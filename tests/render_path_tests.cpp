// Render path: what each launcher choice resolves to per backend and graphics card vendor, the setting and its
// launcher row, and where the runtime applies it. The render target caches run only with a GPU, so the path they
// take is checked through the value handed to them.
// Run: mua_render_path_tests

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "multisampling.h"
#include "render_path.h"

namespace {

int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                 \
  do {                                                              \
    ++g_checks;                                                     \
    if (!(cond)) {                                                  \
      ++g_failures;                                                 \
      std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); \
    }                                                               \
  } while (0)

std::string ReadSource(const char* name) {
  std::ifstream in(std::string(MUA_SRC_DIR) + "/" + name, std::ios::binary);
  std::ostringstream text;
  text << in.rdbuf();
  return text.str();
}

bool Has(const std::string& text, const char* needle) {
  return text.find(needle) != std::string::npos;
}

constexpr uint32_t kNvidia = 0x10DE;
constexpr uint32_t kAmd = 0x1002;
constexpr auto kD3D12 = mua::GraphicsBackend::kDirect3D12;
constexpr auto kVulkan = mua::GraphicsBackend::kVulkan;

void TestParse() {
  std::printf("setting values\n");
  CHECK(mua::ParseRenderPath("auto") == mua::RenderPath::kAuto);
  CHECK(mua::ParseRenderPath("accurate") == mua::RenderPath::kPixelShader);
  CHECK(mua::ParseRenderPath("fast") == mua::RenderPath::kHostRenderTargets);
  // Anything else, including the backends' own path names, is Automatic.
  for (const char* other : {"", "rov", "rtv", "Fast", "0"}) {
    CHECK(mua::ParseRenderPath(other) == mua::RenderPath::kAuto);
  }
}

void TestAutomatic() {
  std::printf("Automatic: host render targets on Intel under Direct3D 12, the configured path elsewhere\n");
  CHECK(mua::RenderTargetPathFor(mua::RenderPath::kAuto, kD3D12, mua::kIntelVendorId, "rov") == "rtv");
  CHECK(mua::RenderTargetPathFor(mua::RenderPath::kAuto, kD3D12, kNvidia, "rov") == "rov");
  CHECK(mua::RenderTargetPathFor(mua::RenderPath::kAuto, kD3D12, kAmd, "rov") == "rov");
  // An unknown card (vendor 0) keeps the configured path too.
  CHECK(mua::RenderTargetPathFor(mua::RenderPath::kAuto, kD3D12, 0, "rov") == "rov");
  CHECK(mua::RenderTargetPathFor(mua::RenderPath::kAuto, kD3D12, kNvidia, "") == "");
  // Vulkan was not measured: Automatic leaves it alone on every vendor.
  CHECK(mua::RenderTargetPathFor(mua::RenderPath::kAuto, kVulkan, mua::kIntelVendorId, "fsi") == "fsi");
  CHECK(mua::RenderTargetPathFor(mua::RenderPath::kAuto, kVulkan, kAmd, "fsi") == "fsi");
  CHECK(mua::PrefersHostRenderTargets(kD3D12, mua::kIntelVendorId));
  CHECK(!mua::PrefersHostRenderTargets(kVulkan, mua::kIntelVendorId));
  CHECK(!mua::PrefersHostRenderTargets(kD3D12, kNvidia));
}

void TestExplicit() {
  std::printf("Accurate and Fast do not depend on the card or the configured path\n");
  for (uint32_t vendor : {mua::kIntelVendorId, kNvidia, kAmd, uint32_t(0)}) {
    for (const char* configured : {"rov", "rtv", ""}) {
      CHECK(mua::RenderTargetPathFor(mua::RenderPath::kPixelShader, kD3D12, vendor, configured) == "rov");
      CHECK(mua::RenderTargetPathFor(mua::RenderPath::kHostRenderTargets, kD3D12, vendor, configured) == "rtv");
      CHECK(mua::RenderTargetPathFor(mua::RenderPath::kPixelShader, kVulkan, vendor, configured) == "fsi");
      CHECK(mua::RenderTargetPathFor(mua::RenderPath::kHostRenderTargets, kVulkan, vendor, configured) == "fbo");
    }
  }
}

void TestMultisamplingFollowsThePath() {
  std::printf("the resolved path decides the Multisampling row and the temporal upscalers\n");
  const auto host = [](mua::RenderPath choice, uint32_t vendor) {
    return mua::HostRenderTargetsUsed(mua::RenderTargetPathFor(choice, kD3D12, vendor, "rov"), true);
  };
  CHECK(host(mua::RenderPath::kAuto, mua::kIntelVendorId));
  CHECK(!host(mua::RenderPath::kAuto, kNvidia));
  CHECK(!host(mua::RenderPath::kPixelShader, mua::kIntelVendorId));
  CHECK(host(mua::RenderPath::kHostRenderTargets, kNvidia));
  // Without rasterizer-ordered views the card runs host render targets whatever the choice.
  CHECK(mua::HostRenderTargetsUsed(mua::RenderTargetPathFor(mua::RenderPath::kPixelShader, kD3D12, kAmd, "rov"), false));
}

void TestLogText() {
  std::printf("startup log line\n");
  CHECK(mua::RenderPathLogText(mua::RenderPath::kAuto, kD3D12, mua::kIntelVendorId, "rtv") ==
        "Render path: Automatic | target=rtv (Intel graphics: host render targets)");
  CHECK(mua::RenderPathLogText(mua::RenderPath::kAuto, kD3D12, kNvidia, "rov") == "Render path: Automatic | target=rov");
  CHECK(mua::RenderPathLogText(mua::RenderPath::kPixelShader, kD3D12, mua::kIntelVendorId, "rov") ==
        "Render path: Accurate | target=rov");
  CHECK(mua::RenderPathLogText(mua::RenderPath::kHostRenderTargets, kVulkan, kAmd, "fbo") ==
        "Render path: Fast | target=fbo");
  CHECK(mua::RenderPathLogText(mua::RenderPath::kAuto, kD3D12, kAmd, "") == "Render path: Automatic | target=default");
}

void TestSetting() {
  std::printf("setting, launcher row and startup\n");
  const std::string settings = ReadSource("settings.cpp");
  CHECK(Has(settings, "REXCVAR_DEFINE_STRING(mua_render_path, \"auto\","));
  CHECK(Has(settings, "      kRenderPathKey,\n") || Has(settings, "      kRenderPathKey,\r\n"));
  CHECK(std::string(mua::kRenderPathKey) == "mua_render_path");
  CHECK(Has(settings, "rex::cvar::SetFlagByName(kBackendSettings.render_target_path, path);"));
  // Shared by the three games, and a change needs no new launcher window.
  const std::size_t scoped = settings.find("kGameScopedKeys[]");
  const std::size_t scoped_end = settings.find("};", scoped);
  CHECK(scoped != std::string::npos &&
        settings.substr(scoped, scoped_end - scoped).find("mua_render_path") == std::string::npos);
  const std::size_t window_keys = settings.find("const std::vector<std::string> kWindowKeys");
  const std::size_t window_keys_end = settings.find("};", window_keys);
  CHECK(window_keys != std::string::npos &&
        settings.substr(window_keys, window_keys_end - window_keys).find("kRenderPathKey") == std::string::npos);

  const std::string launcher = ReadSource("launcher.cpp");
  CHECK(Has(launcher, "ui.Choice(\"Render path\","));
  CHECK(Has(launcher, "{kRenderPathAuto.data(), \"Automatic\"}"));
  CHECK(Has(launcher, "{kRenderPathPixelShader.data(), \"Accurate\"}"));
  CHECK(Has(launcher, "{kRenderPathHostRenderTargets.data(), \"Fast\"}"));
  // The upscaler and Multisampling checks are redone when either the card or the Render path changes.
  CHECK(Has(launcher, "choice != dlss_adapter_") && Has(launcher, "choice != fsr3_adapter_") &&
        Has(launcher, "choice != host_render_targets_adapter_"));

  // The path is set before anything reads it: Multisampling, then DLSS and FSR 3.1.
  const std::string app = ReadSource("marvel_ultimate_alliance_app.h");
  const std::size_t game_branch = app.find("if (!IsLauncher()) {");
  const std::size_t render_path = app.find("mua::ApplyRenderPath();", game_branch);
  const std::size_t multisampling = app.find("mua::ApplyMultisampling();", game_branch);
  const std::size_t dlss = app.find("mua::ApplyDlss(", game_branch);
  CHECK(game_branch != std::string::npos && render_path != std::string::npos && render_path < multisampling &&
        render_path < dlss);
  CHECK(app.find("mua::ApplyGraphicsAdapter();") < render_path);
}

}  // namespace

int main() {
  TestParse();
  TestAutomatic();
  TestExplicit();
  TestMultisamplingFollowsThePath();
  TestLogText();
  TestSetting();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
