// Copyright 2026 Jonathan Hale
// SPDX-License-Identifier: MIT

#pragma once

#include "Aabb.h"
#include "Object.h"

#include <Corrade/Containers/String.h>

namespace filament {
class VertexBuffer;
class IndexBuffer;
}

namespace Halogen {

struct Geometry : public Object
{
    Geometry(DeviceState *s, const char *subtype);
    ~Geometry() override;

    void commitParameters() override;

    filament::VertexBuffer *vertexBuffer() const { return mVertexBuffer; }
    filament::IndexBuffer *indexBuffer() const { return mIndexBuffer; }
    uint32_t indexCount() const { return mIndexCount; }
    // 0 = triangles, 1 = Filament LINES. Surface and World read this when
    // they bind the renderable; every other subtype stays triangles.
    static constexpr uint8_t kPRIMITIVE_TRIANGLES = 0;
    static constexpr uint8_t kPRIMITIVE_LINES = 1;
    uint8_t primitiveKind() const { return mPrimitiveKind; }
    // Bumped every time the buffers are regenerated. Pointer identity cannot
    // detect a regeneration: the freed buffer's address is often reused.
    uint64_t bufferGeneration() const { return mBufferGeneration; }
    bool hasVertexColors() const { return mHasColors; }
    bool hasUV0() const { return mHasUV0; }
    bool hasUV1() const { return mHasUV1; }
    bool hasSkinning() const { return mHasSkinning; }

    const Aabb &aabb() const { return mAabb; }

    // Called wherever the box is handed to Filament. A degenerate box is
    // widened by Aabb::halfExtent(); this reports it, once per geometry.
    void warnIfDegenerateAabb();

private:
    void commitTriangle();
    void commitSphere();
    void commitCylinder();
    void commitCurve();
    void commitQuad();
    void commitCone();
    void commitLine();
    void fillDefaultAttributes(filament::Engine *engine, uint32_t vertexCount,
        uint8_t colorBuffer, uint8_t uv0Buffer, uint8_t uv1Buffer);

    // Defer destruction of the current buffers by one commit generation so a
    // renderable that still references them survives the one-flush lag before
    // its Surface re-finalizes against the rebuilt buffers.
    void retireBuffers();

    Corrade::Containers::String mSubtype;
    filament::VertexBuffer *mVertexBuffer = nullptr;
    filament::IndexBuffer *mIndexBuffer = nullptr;
    filament::VertexBuffer *mPrevVertexBuffer = nullptr;
    filament::IndexBuffer *mPrevIndexBuffer = nullptr;
    uint64_t mBufferGeneration = 0;
    uint32_t mIndexCount = 0;
    uint8_t mPrimitiveKind = kPRIMITIVE_TRIANGLES;
    bool mHasColors = false;
    bool mHasUV0 = false;
    bool mHasUV1 = false;
    bool mHasSkinning = false;
    bool mDegenerateAabbWarned = false;
    Aabb mAabb;
};

}

ANARI_HALOGEN_TYPEFOR_SPECIALIZATION(
    Halogen::Geometry *, ANARI_GEOMETRY);
