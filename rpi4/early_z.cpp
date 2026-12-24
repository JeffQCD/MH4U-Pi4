// The early depth test, asked for by the fragment shaders whose picture cannot change with it.
//
// Mesa's V3D compiler turns the early test on by itself only for a shader with no storage buffer, even one it only reads
// (nir_to_vir.c, `num_ssbos`). The light and fog tables are storage buffers, so every lit shader ran whole for each pixel
// that something nearer already hid. A shader that neither discards nor writes gl_FragDepth, and stores nothing, gives the
// same picture, depth and stencil with the test before it as after: those say `early_fragment_tests`. The lit shader most
// drawn in a hunt, six layers of which five are hidden: 1.8 ms a layer instead of 9.2, the same pixels.
// It does nothing in a pass whose depth clear turned the early test off: depth_clear.cpp.
// MH4U_NO_EARLY_Z=1: upstream's text.
#include "early_z.h"

#include "feature_wrapper.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace rpi4 {
namespace {

using namespace mh4n::gpu::fragment;

constexpr std::string_view kOutput = "layout (location = 0) out vec4 color;\n";  // the generator's, at global scope
constexpr std::string_view kEarly = "layout (early_fragment_tests) in;\n";

// A `discard;` that can happen (the generator writes `if (false) discard;` for an alpha test that always passes).
bool Discards(std::string_view text) {
    constexpr std::string_view kDiscard = "discard;", kNever = "if (false) ";
    for (size_t at = text.find(kDiscard); at != std::string_view::npos; at = text.find(kDiscard, at + 1)) {
        if (!text.substr(0, at).ends_with(kNever)) {
            return true;
        }
    }
    return false;
}

class EarlyZFeature final : public FeatureWrapper {
public:
    using FeatureWrapper::FeatureWrapper;

    void Emit(Point point, EmitContext& ctx) const override {
        FeatureWrapper::Emit(point, ctx);
        // (Output: the last text of `main`, after the alpha test's discard and the depth write)
        if (point != Point::Output || ctx.emitter == nullptr || !ctx.emitter->specialised() ||
            ctx.emitter->pass() != ShaderPass::Normal) {
            return;
        }
        std::string& text = ctx.emitter->text();
        const size_t output = text.find(kOutput);
        if (output == std::string::npos || Discards(text) || text.find("gl_FragDepth =") != std::string::npos) {
            return;
        }
        text.insert(output + kOutput.size(), kEarly);
    }
};

}  // namespace

void SetUpEarlyZ() {
    if (const char* v = std::getenv("MH4U_NO_EARLY_Z"); v != nullptr && *v == '1') {
        return;
    }
    // the last of the registry's order: every other feature has written its text by then
    const auto all = FeatureRegistry::Global().All();
    if (all.empty()) {
        return;
    }
    const FeatureModule& last = *all.back();
    static const EarlyZFeature early(last);
    ReplaceFeature(last, early);
    std::fprintf(stderr, "mh4u-rpi4: early depth test in the shaders that allow it\n");
}

}  // namespace rpi4
