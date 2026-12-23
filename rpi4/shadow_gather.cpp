// The Shadow2D lookup of the lit shaders with textureGather, through the fragment features' own registry
// (gpu/fragment/feature.h): the shadow feature is wrapped by one that changes the text of `shadowTexture` and nothing else.
//
// Upstream fetches the four texels around the coordinate one by one, each with its own test for being outside the map. On
// V3D 4.2 each fetch is a TMU request of its own: one gather gives the same four texels, 584 instructions instead of 662 in
// the lit shader most drawn in a hunt, 9.2 ms instead of 10.9 for a screen of it, the same pixels. The gather is asked for at
// the corner the four texels share, half a texel from any other choice, so the sampler's rounding cannot change them; a texel
// outside the map is lit (1.0) as upstream's, whatever the sampler's wrap mode gave for it.
// MH4U_NO_SHADOW_GATHER=1: upstream's text.
#include "shadow_gather.h"

#include "gpu/fragment/emitter.h"
#include "gpu/fragment/feature.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace rpi4 {
namespace {

using namespace mh4n::gpu::fragment;
namespace pica = mh4n::gpu::pica;

// What is replaced: from the first line to the second, which stays.
constexpr std::string_view kFrom = "    vec2 coord = vec2(textureSize(tex0_shadow, 0)) * uv - vec2(0.5);\n";
constexpr std::string_view kTo = "    return vec4(mix2(s, f));\n";

// textureGather gives (0,1) (1,1) (1,0) (0,0); mix2 takes (0,0) (1,0) (0,1) (1,1).
constexpr std::string_view kGather = R"(    ivec2 size = textureSize(tex0_shadow, 0);
    vec2 coord = vec2(size) * uv - vec2(0.5);
    vec2 coord_floor = floor(coord);
    vec2 f = coord - coord_floor;
    ivec2 i = ivec2(coord_floor);
    uvec4 t = textureGather(usampler2D(tex0_shadow, samp0), (coord_floor + vec2(1.0)) / vec2(size)).wzxy;
    vec4 s = mix(vec4(0.0), vec4(t & 0xFFu) * (1.0 / 255.0), greaterThanEqual(ivec4(t >> 8), ivec4(z)));
    bvec2 lo = lessThan(i, ivec2(0)), hi = greaterThanEqual(i + 1, size);
    bvec2 lo1 = lessThan(i + 1, ivec2(0)), hi0 = greaterThanEqual(i, size);
    bvec2 o0 = bvec2(lo.x || hi0.x, lo.y || hi0.y), o1 = bvec2(lo1.x || hi.x, lo1.y || hi.y);
    s = mix(s, vec4(1.0), bvec4(o0.x || o0.y, o1.x || o0.y, o0.x || o1.y, o1.x || o1.y));
)";

class GatherShadowFeature final : public FeatureModule {
public:
    explicit GatherShadowFeature(const FeatureModule& base) : base_(base) {}

    const char* Name() const override { return base_.Name(); }
    void Key(const pica::PicaState& state, const FragmentKey& key, ReservedWords words) const override {
        base_.Key(state, key, words);
    }
    void FillUniforms(const pica::PicaState& state, FragmentBlock& block, UniformDirty& dirty) const override {
        base_.FillUniforms(state, block, dirty);
    }
    void UploadTables(TableUpload& upload) const override { base_.UploadTables(upload); }
    Needs NeedsOf(const FragmentKey& key, const DeviceProfile& profile) const override { return base_.NeedsOf(key, profile); }
    const char* Stubbed(const FragmentKey& key) const override { return base_.Stubbed(key); }

    void Emit(Point point, EmitContext& ctx) const override {
        const size_t start = ctx.emitter != nullptr ? ctx.emitter->text().size() : 0;
        base_.Emit(point, ctx);
        if (point != Point::Declarations || ctx.emitter == nullptr) {
            return;
        }
        std::string& text = ctx.emitter->text();
        const size_t from = text.find(kFrom, start);  // (none: a shader with no Shadow2D unit)
        const size_t to = from != std::string::npos ? text.find(kTo, from) : std::string::npos;
        if (to != std::string::npos) {
            text.replace(from, to - from, kGather);
        }
    }

private:
    const FeatureModule& base_;
};

}  // namespace

void SetUpShadowGather() {
    if (const char* v = std::getenv("MH4U_NO_SHADOW_GATHER"); v != nullptr && *v == '1') {
        return;
    }
    FeatureRegistry& registry = FeatureRegistry::Global();
    const FeatureModule* base = registry.Find("shadow");
    if (base == nullptr) {
        return;
    }
    static const GatherShadowFeature gather(*base);
    const std::vector<const FeatureModule*> all(registry.All().begin(), registry.All().end());
    registry.Clear();
    for (const FeatureModule* feature : all) {
        registry.Add(feature == base ? gather : *feature);
    }
    std::fprintf(stderr, "mh4u-rpi4: shadow lookups with textureGather\n");
}

}  // namespace rpi4
