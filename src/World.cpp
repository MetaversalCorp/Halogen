// Copyright 2026 Jonathan Hale
// SPDX-License-Identifier: MIT

#include "World.h"

#include <filament/Engine.h>
#include <filament/RenderableManager.h>
#include <filament/Scene.h>
#include <filament/TransformManager.h>

#include <helium/array/Array1D.h>
#include <helium/array/ObjectArray.h>

#include <Corrade/Containers/GrowableArray.h>

#include <utils/EntityManager.h>

#include <vector>

ANARI_HALOGEN_TYPEFOR_DEFINITION(Halogen::World *);

namespace Halogen {

World::World(DeviceState *s)
    : Object(ANARI_WORLD, s)
{
    mScene = s->engine->createScene();
}

World::~World()
{
    clearObservers();
    clearInstanceEntities();
    deviceState()->engine->destroy(mScene);
}

void World::clearObservers()
{
    for (const helium::IntrusivePtr<helium::BaseObject> &o : mObserved) {
        if (o.ptr)
            o.ptr->removeChangeObserver(this);
    }
    mObserved.clear();
    mObservedSet.clear();
}

void World::observe(helium::BaseObject *obj)
{
    if (!obj || !mObservedSet.insert(obj).second)
        return;

    obj->addChangeObserver(this);
    mObserved.push_back(helium::IntrusivePtr<helium::BaseObject>{obj});
}

void World::clearInstanceEntities()
{
    // The entities are about to be destroyed; drop the non-owning copies each
    // instance kept for its per-frame transform refresh so a commit between now
    // and the next finalize() cannot touch a stale handle.
    for (const helium::IntrusivePtr<Instance> &inst : mInstances) {
        if (inst.ptr)
            inst.ptr->clearEntities();
    }

    filament::Engine *engine = deviceState()->engine;
    for (utils::Entity e : mInstanceEntities) {
        mScene->remove(e);
        engine->getRenderableManager().destroy(e);
        engine->getTransformManager().destroy(e);
        utils::EntityManager::get().destroy(e);
    }
    mEntityBufferGeneration.clear();
    mInstanceEntities = {};
}

void World::commitParameters()
{
    markCommitted();
}

static size_t countRenderableSurfaces(Instance *inst)
{
    size_t n = 0;
    if (!inst || !inst->group())
        return n;
    for (const helium::IntrusivePtr<Surface> &surf : inst->group()->surfaces()) {
        if (surf && surf->isValid() && surf->geometry() && surf->material())
            ++n;
    }
    return n;
}

void World::observeInstance(Instance *inst)
{
    if (!inst || !inst->group())
        return;
    for (const helium::IntrusivePtr<Surface> &surf : inst->group()->surfaces()) {
        if (!surf || !surf->isValid() || !surf->geometry() || !surf->material())
            continue;
        observe(surf->geometry());
        observe(surf->material());
    }
}

void World::destroyEntitiesForInstance(Instance *inst)
{
    if (!inst || inst->entityCount() == 0)
        return;

    filament::Engine * const engine = deviceState()->engine;
    for (const utils::Entity &e : inst->entities()) {
        mScene->remove(e);
        engine->getRenderableManager().destroy(e);
        engine->getTransformManager().destroy(e);
        utils::EntityManager::get().destroy(e);
        mEntityBufferGeneration.erase(e.getId());
    }
    inst->clearEntities();
}

void World::appendEntitiesForInstance(Instance *inst,
    std::vector<utils::Entity> &aWorldEntity)
{
    if (!inst || !inst->group())
        return;

    const size_t nSkip = inst->entityCount();
    if (countRenderableSurfaces(inst) <= nSkip)
        return;

    filament::Engine * const engine = deviceState()->engine;
    auto &tcm = engine->getTransformManager();
    const filament::math::mat4f &xform = inst->transform();
    std::vector<utils::Entity> aEntity_New;
    size_t nSeen = 0;

    for (const helium::IntrusivePtr<Surface> &surf :
            inst->group()->surfaces()) {
        if (!surf || !surf->isValid())
            continue;

        Geometry *geom = surf->geometry();
        Material *mat = surf->material();
        if (!geom || !mat)
            continue;

        if (nSeen < nSkip) {
            ++nSeen;
            continue;
        }
        ++nSeen;

        // Observe the geometry/material so a rebuild of their buffers
        // re-queues this World to rebuild the instance renderable,
        // rather than leaving it bound to a destroyed VertexBufferInfo.
        observe(geom);
        observe(mat);

        utils::Entity e = utils::EntityManager::get().create();
        aWorldEntity.push_back(e);
        aEntity_New.push_back(e);

        geom->warnIfDegenerateAabb();
        const Aabb &geomAabb = geom->aabb();
        filament::Box box = {
            geomAabb.center(), geomAabb.halfExtent()};
        // Same threshold as Surface::finalize: PCF + 4x MSAA over a skinned
        // VRM crowd TDRs the GPU, after which beginFrame never returns.
        const uint32_t idxCount = geom->indexCount();
        const bool bLine = geom->primitiveKind() == Geometry::kPRIMITIVE_LINES;
        const auto ePrimitive = bLine
            ? filament::RenderableManager::PrimitiveType::LINES
            : filament::RenderableManager::PrimitiveType::TRIANGLES;
        const bool castShadows = !bLine
            && !geom->hasSkinning()
            && idxCount <= 196608u;

        filament::RenderableManager::Builder builder(1);
        builder.geometry(0,
                ePrimitive,
                geom->vertexBuffer(), geom->indexBuffer(),
                0, geom->indexCount())
            .material(0, mat->materialInstance())
            .boundingBox(box)
            .receiveShadows(true)
            .castShadows(castShadows);
        if (geom->hasSkinning())
        {
            // Bones stay in model space; the instance transform (Y-up
            // convert, node TRS, dRenderScale) stays on the entity.
            // Folding that matrix into the palette and leaving the
            // entity at identity dropped dRenderScale, so a scale-1
            // node drew at metre size in a render-unit camera.
            size_t nBone = inst->boneCount();
            if (nBone == 0)
                nBone = 1;
            if (nBone > 255)
                nBone = 255;
            if (inst->bones() && inst->boneCount() > 0)
                builder.skinning(nBone, inst->bones());
            else
                builder.skinning(nBone);
            // Rest-pose AABB is object-space; a scaled or posed skin
            // can sit outside it. Keep the draw even if the box misses.
            builder.culling(false);
        }
        builder.build(*engine, e);
        mEntityBufferGeneration[e.getId()] = geom->bufferGeneration();

        tcm.create(e);
        auto ti = tcm.getInstance(e);
        tcm.setTransform(ti, xform);

        mScene->addEntity(e);

        // Each skinned Builder.skinning(N, bones) copies N matrices
        // into Filament's command buffer. Flush often enough that a
        // crowd of high-bone VRMs cannot overflow the arena.
        if ((aEntity_New.size() % 16) == 0)
            engine->flush();
    }

    if (aEntity_New.empty())
        return;

    Corrade::Containers::Array<utils::Entity> aEntity{
        Corrade::NoInit, aEntity_New.size()};
    for (size_t k = 0; k < aEntity_New.size(); ++k)
        new (&aEntity[k]) utils::Entity{aEntity_New[k]};
    inst->appendEntities(std::move(aEntity));
}

void World::rebindChangedGeometry(Instance *inst)
{
    if (!inst || !inst->group() || inst->entityCount() == 0)
        return;

    filament::Engine * const engine = deviceState()->engine;
    auto &rcm = engine->getRenderableManager();
    const Corrade::Containers::Array<utils::Entity> &aEntity = inst->entities();
    size_t k = 0;

    // Same walk order as appendEntitiesForInstance: one entity per renderable
    // surface, in group order.
    for (const helium::IntrusivePtr<Surface> &surf : inst->group()->surfaces()) {
        if (!surf || !surf->isValid())
            continue;
        Geometry *geom = surf->geometry();
        Material *mat = surf->material();
        if (!geom || !mat)
            continue;
        if (k >= aEntity.size())
            break;

        const utils::Entity e = aEntity[k++];
        auto it = mEntityBufferGeneration.find(e.getId());
        if (it == mEntityBufferGeneration.end() || it->second == geom->bufferGeneration())
            continue;

        auto ri = rcm.getInstance(e);
        if (!ri)
            continue;

        const auto ePrimitive = geom->primitiveKind() == Geometry::kPRIMITIVE_LINES
            ? filament::RenderableManager::PrimitiveType::LINES
            : filament::RenderableManager::PrimitiveType::TRIANGLES;
        rcm.setGeometryAt(ri, 0,
            ePrimitive,
            geom->vertexBuffer(), geom->indexBuffer(), 0, geom->indexCount());
        geom->warnIfDegenerateAabb();
        const Aabb &geomAabb = geom->aabb();
        rcm.setAxisAlignedBoundingBox(ri,
            filament::Box{geomAabb.center(), geomAabb.halfExtent()});
        it->second = geom->bufferGeneration();
    }
}

void World::finalize()
{
    filament::Engine * const engine = deviceState()->engine;

    for (const helium::IntrusivePtr<Surface> &surf : mSurfaces) {
        if (surf && surf->isValid())
            mScene->remove(surf->entity());
    }
    for (const helium::IntrusivePtr<Light> &light : mLights)
        mScene->remove(light->entity());

    mSurfaces = {};
    mLights = {};

    // Direct surfaces
    helium::ObjectArray *surfaceArray =
        getParamObject<helium::ObjectArray>("surface");
    if (surfaceArray) {
        helium::BaseObject ** const handles = surfaceArray->handlesBegin();
        const size_t total = surfaceArray->totalSize();

        size_t validCount = 0;
        for (size_t i = 0; i < total; ++i) {
            Surface *s = static_cast<Surface *>(handles[i]);
            if (s && s->isValid())
                ++validCount;
        }

        mSurfaces = Corrade::Containers::Array<helium::IntrusivePtr<Surface>>{
            Corrade::NoInit, validCount};
        size_t idx = 0;
        for (size_t i = 0; i < total; ++i) {
            Surface *s = static_cast<Surface *>(handles[i]);
            if (s && s->isValid()) {
                new (&mSurfaces[idx++]) helium::IntrusivePtr<Surface>{s};
                mScene->addEntity(s->entity());
            }
        }
    }

    // Instances, diffed by identity. An instance that stays in the list keeps
    // its entities; only instances that left lose theirs and only new ones
    // get entities. Rebuilding every entity whenever the list changed other
    // than by appending made hiding or streaming one instance O(world) -- a
    // crowd or a culled solar system churned every renderable on each rebind.
    helium::ObjectArray *instanceArray =
        getParamObject<helium::ObjectArray>("instance");
    std::vector<Instance *> aWant;
    std::unordered_set<Instance *> setWant;
    if (instanceArray) {
        helium::BaseObject ** const handles = instanceArray->handlesBegin();
        const size_t total = instanceArray->totalSize();
        aWant.reserve(total);
        setWant.reserve(total);
        for (size_t i = 0; i < total; ++i) {
            Instance *inst = static_cast<Instance *>(handles[i]);
            if (inst && inst->group() && setWant.insert(inst).second)
                aWant.push_back(inst);
        }
    }

    bool bDestroyed = false;
    for (const helium::IntrusivePtr<Instance> &inst : mInstances) {
        if (inst.ptr && setWant.find(inst.ptr) == setWant.end()) {
            destroyEntitiesForInstance(inst.ptr);
            bDestroyed = true;
        }
    }

    // Group-surface growth (first VRM filling in unique draws) appends to the
    // instance's entities; a group that lost surfaces cannot keep a prefix of
    // them, so that one instance is rebuilt.
    for (Instance *inst : aWant) {
        if (countRenderableSurfaces(inst) < inst->entityCount()) {
            destroyEntitiesForInstance(inst);
            bDestroyed = true;
        }
    }

    // The observer list holds references, so it is rebuilt from the kept
    // instances after a removal; otherwise a departed instance's geometry and
    // material would stay alive. New entities observe their own.
    if (bDestroyed) {
        clearObservers();
        for (Instance *inst : aWant)
            observeInstance(inst);
        engine->flush();
    }

    bool bCreated = false;
    size_t nEntity = 0;
    for (Instance *inst : aWant) {
        rebindChangedGeometry(inst);
        std::vector<utils::Entity> aEntity_New;
        appendEntitiesForInstance(inst, aEntity_New);
        if (!aEntity_New.empty())
            bCreated = true;
        nEntity += inst->entityCount();
    }

    mInstances = Corrade::Containers::Array<helium::IntrusivePtr<Instance>>{
        Corrade::NoInit, aWant.size()};
    for (size_t i = 0; i < aWant.size(); ++i)
        new (&mInstances[i]) helium::IntrusivePtr<Instance>{aWant[i]};

    mInstanceEntities = Corrade::Containers::Array<utils::Entity>{
        Corrade::NoInit, nEntity};
    size_t nAt = 0;
    for (Instance *inst : aWant) {
        for (const utils::Entity &e : inst->entities())
            new (&mInstanceEntities[nAt++]) utils::Entity{e};
    }

    if (bCreated)
        engine->flush();

    // Lights
    helium::ObjectArray *lightArray =
        getParamObject<helium::ObjectArray>("light");
    if (lightArray) {
        helium::BaseObject **handles = lightArray->handlesBegin();
        size_t total = lightArray->totalSize();

        size_t validCount = 0;
        for (size_t i = 0; i < total; ++i) {
            if (handles[i])
                ++validCount;
        }

        mLights = Corrade::Containers::Array<helium::IntrusivePtr<Light>>{
            Corrade::NoInit, validCount};
        size_t idx = 0;
        for (size_t i = 0; i < total; ++i) {
            Light *l = static_cast<Light *>(handles[i]);
            if (l) {
                new (&mLights[idx++]) helium::IntrusivePtr<Light>{l};
                mScene->addEntity(l->entity());
            }
        }
    }
}

}
