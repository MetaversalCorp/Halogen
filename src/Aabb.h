// Copyright 2026 Jonathan Hale
// SPDX-License-Identifier: MIT

#pragma once

#include <math/vec3.h>

#include <algorithm>
#include <limits>

namespace Halogen {

struct Aabb {
    filament::math::float3 min = {
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max(),
        std::numeric_limits<float>::max()};
    filament::math::float3 max = {
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest(),
        std::numeric_limits<float>::lowest()};

    void extend(filament::math::float3 p)
    {
        min.x = std::min(min.x, p.x);
        min.y = std::min(min.y, p.y);
        min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x);
        max.y = std::max(max.y, p.y);
        max.z = std::max(max.z, p.z);
    }

    filament::math::float3 center() const
    {
        return (min + max) * 0.5f;
    }

    // True when the half-extent is shorter than kMinHalfExtent. Testing
    // against a threshold rather than zero keeps the result independent
    // of how Filament evaluates its own zero-length test.
    bool isDegenerate() const
    {
        const filament::math::float3 half = (max - min) * 0.5f;
        return half.x * half.x + half.y * half.y + half.z * half.z
            < kMinHalfExtent * kMinHalfExtent;
    }

    // Filament aborts when a renderable that culls or takes part in
    // shadows has a zero-length half-extent, so a degenerate box gets a
    // minimal one. It is applied to the half-extent, not to min/max,
    // because at large coordinates a small offset to min/max is lost to
    // float32 rounding.
    filament::math::float3 halfExtent() const
    {
        filament::math::float3 half = (max - min) * 0.5f;
        if (isDegenerate())
            half = {kMinHalfExtent, kMinHalfExtent, kMinHalfExtent};
        return half;
    }

    static constexpr float kMinHalfExtent = 1e-6f;
};

inline Aabb computeAabb(
    const filament::math::float3 *positions, uint32_t count)
{
    Aabb aabb;
    for (uint32_t i = 0; i < count; ++i)
        aabb.extend(positions[i]);
    return aabb;
}

}
