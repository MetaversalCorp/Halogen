// Copyright 2026 Jonathan Hale
// SPDX-License-Identifier: MIT

#include "Camera.h"

#include "Constants.h"
#include "MathConversions.h"

#include <filament/Camera.h>
#include <filament/Engine.h>
#include <utils/EntityManager.h>

#include <Corrade/Containers/StringStl.h>
#include <Corrade/Containers/StringView.h>

#include <cmath>

using namespace Corrade::Containers::Literals;

ANARI_HALOGEN_TYPEFOR_DEFINITION(Halogen::Camera *);

namespace Halogen {

Camera::Camera(DeviceState *s, const char *subtype)
    : Object(ANARI_CAMERA, s)
    , mSubtype(subtype ? subtype : "perspective")
{
    filament::Engine * const engine = s->engine;
    mEntity = utils::EntityManager::get().create();
    filament::Camera *cam = engine->createCamera(mEntity);
    mCamera = {engine, cam, [engine, e = mEntity]() {
        engine->destroyCameraComponent(e);
        utils::EntityManager::get().destroy(e);
    }};
}

Camera::~Camera() = default;

void Camera::commitParameters()
{
    using float3 = anari::math::float3;
    const float3 position = getParam<float3>(
        "position", float3(0.0f, 0.0f, 0.0f));
    const float3 direction = getParam<float3>(
        "direction", float3(0.0f, 0.0f, -1.0f));
    const float3 up = getParam<float3>("up", float3(0.0f, 1.0f, 0.0f));

    // Add the direction in double, scaled up to the eye's own magnitude: a unit
    // direction added to a camera far from the origin is rounded to the eye's
    // precision (about 1 m at 1e16 m, even in double), which collapses the
    // look-at target or snaps it to a coarse grid of directions.
    const filament::math::double3 eye = toDouble3(position);
    const double eyeLength = std::sqrt(eye.x * eye.x + eye.y * eye.y + eye.z * eye.z);
    const double reach = (eyeLength > 1.0) ? eyeLength : 1.0;
    const filament::math::double3 center = eye + toDouble3(direction) * reach;
    const filament::math::double3 upVec = toDouble3(up);
    mCamera->lookAt(eye, center, upVec);

    const float aspect = getParam<float>("aspect", 1.0f);
    const float near = getParam<float>("near", 0.1f);
    const float far = getParam<float>("far", 1000.0f);

    if (mSubtype == "orthographic"_s) {
        const float height = getParam<float>("height", 1.0f);
        const float halfH = height * 0.5f;
        const float halfW = halfH * aspect;
        mCamera->setProjection(
            filament::Camera::Projection::ORTHO,
            -halfW, halfW, -halfH, halfH, near, far);
    } else if (hasParam("fovAngleLeft") && hasParam("fovAngleRight")
            && hasParam("fovAngleDown") && hasParam("fovAngleUp")) {
        // OpenXR-style off-axis frustum. Angles are radians from center;
        // angleLeft/angleDown are typically negative.
        const float aL = getParam<float>("fovAngleLeft", 0.0f);
        const float aR = getParam<float>("fovAngleRight", 0.0f);
        const float aD = getParam<float>("fovAngleDown", 0.0f);
        const float aU = getParam<float>("fovAngleUp", 0.0f);
        const double dNear = static_cast<double>(near);
        mCamera->setProjection(
            filament::Camera::Projection::PERSPECTIVE,
            dNear * std::tan(static_cast<double>(aL)),
            dNear * std::tan(static_cast<double>(aR)),
            dNear * std::tan(static_cast<double>(aD)),
            dNear * std::tan(static_cast<double>(aU)),
            dNear, static_cast<double>(far));
    } else {
        const float fovy = getParam<float>("fovy", Pi / 3.0f);
        const float fovDegrees = fovy * 180.0f / Pi;
        mCamera->setProjection(fovDegrees, aspect, near, far);
    }

    // Neutral exposure by default so Filament's rendered luminance maps
    // directly to pixel values.  The "exposure" parameter is a Filament
    // extension (not part of standard ANARI).
    const float exposure = getParam<float>("exposure", 1.0f);
    mCamera->setExposure(exposure);

    markCommitted();
}

}
