// A fragment feature (gpu/fragment/feature.h) that is another one with its text changed, and its place in the registry.
#pragma once

#include "gpu/fragment/emitter.h"
#include "gpu/fragment/feature.h"

#include <vector>

namespace rpi4 {

// Everything is the wrapped feature's; a subclass changes `Emit`.
class FeatureWrapper : public mh4n::gpu::fragment::FeatureModule {
public:
    explicit FeatureWrapper(const FeatureModule& base) : base_(base) {}

    const char* Name() const override { return base_.Name(); }
    void Key(const mh4n::gpu::pica::PicaState& state, const mh4n::gpu::fragment::FragmentKey& key,
             mh4n::gpu::fragment::ReservedWords words) const override {
        base_.Key(state, key, words);
    }
    void FillUniforms(const mh4n::gpu::pica::PicaState& state, mh4n::gpu::fragment::FragmentBlock& block,
                      mh4n::gpu::fragment::UniformDirty& dirty) const override {
        base_.FillUniforms(state, block, dirty);
    }
    void UploadTables(mh4n::gpu::fragment::TableUpload& upload) const override { base_.UploadTables(upload); }
    mh4n::gpu::fragment::Needs NeedsOf(const mh4n::gpu::fragment::FragmentKey& key,
                                       const mh4n::gpu::fragment::DeviceProfile& profile) const override {
        return base_.NeedsOf(key, profile);
    }
    const char* Stubbed(const mh4n::gpu::fragment::FragmentKey& key) const override { return base_.Stubbed(key); }
    void Emit(mh4n::gpu::fragment::Point point, mh4n::gpu::fragment::EmitContext& ctx) const override {
        base_.Emit(point, ctx);
    }

private:
    const FeatureModule& base_;
};

// Puts `with` in the place of `old` in the global registry.
inline void ReplaceFeature(const mh4n::gpu::fragment::FeatureModule& old, const mh4n::gpu::fragment::FeatureModule& with) {
    auto& registry = mh4n::gpu::fragment::FeatureRegistry::Global();
    const std::vector<const mh4n::gpu::fragment::FeatureModule*> all(registry.All().begin(), registry.All().end());
    registry.Clear();
    for (const auto* feature : all) {
        registry.Add(feature == &old ? with : *feature);
    }
}

}  // namespace rpi4
