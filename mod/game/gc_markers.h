#pragma once

#include <span>

#include "vector.h"

namespace gc {

void *loadGameTexture(const char *fileName);

void *buildGroundRing(float radiusM);

void drawGroundRing(void *ring, float x, float y, void *texture);

void *buildGroundOutline(float radiusM);

std::span<V2> getGroundOutlinePoints(void *outline);

}
