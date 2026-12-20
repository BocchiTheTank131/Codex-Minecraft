#include "GeographicDiversity.h"
#include <algorithm>
#include <cmath>

namespace GeographicDiversity {
Coast coast(const PerlinNoise& noise, float x, float z) {
    // Two existing octave groups at shorter geographical wavelengths. The
    // subordinate coastal field bends straits/bays without per-column jitter.
    const float broad = noise.fractal3D(x*.00032f+.371f,.371f,z*.00032f-.613f,2,2.f,.23f);
    const float detail = noise.fractal2D(x*.00090f+91.417f,z*.00090f-37.283f,2,2.f,.25f);
    return {broad*.68f+detail*.32f-.025f, detail};
}

Coast coastV25(const PerlinNoise& noise, float x, float z) {
    // Smaller continental cores and ocean basins than V22-V24, with rotated
    // regional and near-shore fields that carve bays, straits, and peninsulas
    // without aligning to the noise lattice.
    const float along = .9363292f * x + .3511234f * z;
    const float across = -.3511234f * x + .9363292f * z;
    const float bayU = .5299193f * x - .8480481f * z;
    const float bayV = .8480481f * x + .5299193f * z;
    const float broad = noise.fractal3D(x * .00066f + .371f, .371f,
                                        z * .00066f - .613f, 2, 2.f, .23f);
    const float shelf = noise.fractal3D(along * .00172f + 91.417f, .517f,
                                        across * .00172f - 37.283f, 2, 2.f, .29f);
    const float base = broad * .64f + shelf * .36f + .024f;
    const float bays = noise.noise(bayU * .0040f - 167.29f, .713f, bayV * .0040f + 53.81f);
    const float coastal = std::clamp(1.f - std::abs(base + .038f) / .15f, 0.f, 1.f);
    float continent = base + bays * .082f * coastal * coastal;
    // Monotonic C1 shaping keeps ocean basins deep for seafloor/island habitats
    // while preventing the higher land share from inflating inland relief.
    if (continent < -.04f) {
        const float depth = -.04f - continent;
        continent -= .25f * depth * depth / (depth + .10f);
    } else if (continent > .04f) {
        const float rise = continent - .04f;
        continent -= .26f * rise * rise / (rise + .10f);
    }
    return {continent, shelf};
}

Biome habitat(Biome base,float t,float h,float regional,int height) {
    const float effective=altitudeTemperature(t,float(height-16));
    // Continuous habitat patches inside a climate family; special geographical
    // biomes, extreme climates and rare-biome eligibility are never overridden.
    switch(base) {
    case Biome::Jungle:case Biome::SparseJungle:
        if(regional<-.12f) return Biome::Forest;
        return regional<.09f?Biome::SparseJungle:Biome::Jungle;
    case Biome::DarkForest:
        return regional<-.10f?Biome::Forest:regional>.20f?Biome::BirchForest:base;
    case Biome::Forest:case Biome::Plains:case Biome::BirchForest:case Biome::Meadow:
        if(regional<-.15f) return height>100&&h>.40f?Biome::Meadow:Biome::Plains;
        if(h>.40f&&regional>.18f) return Biome::BirchForest;
        return h>.30f&&regional>-.06f?Biome::Forest:base;
    case Biome::Taiga:case Biome::OldGrowthTaiga:
        if(effective>=.27f&&regional<-.14f) return Biome::Forest;
        if(h>.65f&&regional>.24f) return Biome::OldGrowthTaiga;
        return regional<-.22f?Biome::WindsweptHills:Biome::Taiga;
    default:return base;
    }
}
}
