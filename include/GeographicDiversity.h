#pragma once
#include "Biome.h"
#include "Noise.h"

// Climate sampling retains its historical world-space domain.
namespace GeographicDiversity {
struct Coast { float continent, detail; };
Coast coast(const PerlinNoise& noise, float warpedX, float warpedZ);
Coast coastV25(const PerlinNoise& noise, float warpedX, float warpedZ);
Biome habitat(Biome base, float temperature, float humidity, float regional, int height);
}
