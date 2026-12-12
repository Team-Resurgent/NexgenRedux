#include "base/json_value.h"
#include "base/math.h"
#include "bindings/script_refs.h"
#include "scene/hulls.h"

#include <scriptarray/scriptarray.h>

#include <math.h>

namespace nx
{
    namespace
    {
        constexpr float kDegrees = 3.14159265f / 180.0f;

        Space& space()
        {
            return services().world->space();
        }

        Spatial* spatialOf(const EntityRef* e) { return e->world ? e->world->space().spatial(e->id) : nullptr; }
        const Spatial* someSpatial(const EntityRef* e) { return e->world ? e->world->space().getSpatial(e->id) : nullptr; }
        Appearance* lookOf(const EntityRef* e) { return e->world ? e->world->space().appearance(e->id) : nullptr; }
        Body3* bodyOf(const EntityRef* e) { return e->world ? e->world->space().body(e->id) : nullptr; }
        const Body3* someBody(const EntityRef* e) { return e->world ? e->world->space().getBody(e->id) : nullptr; }

        // --- Meshes ---

        CustomMesh* makeMesh()
        {
            CustomMesh* m = create<CustomMesh>(MemTag::Script);
            if (m)
            {
                m->device = services().device;
            }
            return m;
        }
        void meshFull() { scriptError("a mesh has up to 65536 vertices"); }
        bool room(CustomMesh* m, u32 vertices)
        {
            m->changed = true;
            if (m->data.vertices.count() + vertices > 65536)
            {
                meshFull();
                return false;
            }
            return true;
        }
        u32 roundness(u32 around) { return around < 3 ? 3 : around > 64 ? 64 : around; }
        u32 meshVertices(const CustomMesh* m) { return m->data.vertices.count(); }
        u32 meshTriangles(const CustomMesh* m) { return m->data.indices.count() / 3; }
        u32 meshAdd(const Vec3& place, const Vec3& normal, const Color& color, float u, float v, CustomMesh* m)
        {
            if (room(m, 1))
            {
                m->data.vertex(place, normal, color, u, v);
            }
            return m->data.vertices.count() - 1;
        }
        void meshTriangle(u32 a, u32 b, u32 c, CustomMesh* m)
        {
            const u32 count = m->data.vertices.count();
            if (a >= count || b >= count || c >= count)
            {
                scriptError("there is no such vertex");
                return;
            }
            m->changed = true;
            m->data.triangle(a, b, c);
        }
        void meshQuad(const Vec3& a, const Vec3& b, const Vec3& c, const Vec3& d, const Color& color, CustomMesh* m) { if (room(m, 4)) m->data.quad(a, b, c, d, color); }
        void meshBox(const Vec3& middle, const Vec3& size, const Color& color, CustomMesh* m) { if (room(m, 24)) m->data.box(middle, size * 0.5f, color); }
        void meshSphere(const Vec3& middle, float radius, const Color& color, u32 around, CustomMesh* m) { if (room(m, 2300)) m->data.sphere(middle, radius, roundness(around), color); }
        void meshCylinder(const Vec3& bottom, float height, float low, float high, const Color& color, u32 around, CustomMesh* m) { if (room(m, 300)) m->data.cylinder(bottom, height, low, high, roundness(around), color); }
        void meshTorus(float ring, float tube, const Color& color, u32 around, CustomMesh* m) { if (room(m, 4300)) m->data.torus(ring, tube, roundness(around), color); }
        void meshPlane(float width, float depth, u32 squares, const Color& color, CustomMesh* m)
        {
            squares = squares < 1 ? 1 : squares > 200 ? 200 : squares;
            if (room(m, (squares + 1) * (squares + 1)))
            {
                m->data.plane(width * 0.5f, depth * 0.5f, squares, color);
            }
        }
        // --- Its vertices, changed where they are ---
        gpu::MeshVertex* vertexOf(u32 index, CustomMesh* m)
        {
            if (index >= m->data.vertices.count())
            {
                scriptError("there is no such vertex");
                return nullptr;
            }
            m->moved = true;
            return &m->data.vertices[index];
        }
        const gpu::MeshVertex* someVertex(u32 index, const CustomMesh* m) { return index < m->data.vertices.count() ? &m->data.vertices[index] : nullptr; }
        Vec3 meshPlace(u32 i, const CustomMesh* m) { const gpu::MeshVertex* v = someVertex(i, m); return v ? Vec3(v->x, v->y, v->z) : Vec3(); }
        Vec3 meshNormal(u32 i, const CustomMesh* m) { const gpu::MeshVertex* v = someVertex(i, m); return v ? Vec3(v->nx, v->ny, v->nz) : Vec3(); }
        Color meshColor(u32 i, const CustomMesh* m)
        {
            const gpu::MeshVertex* v = someVertex(i, m);
            return v ? Color(v->r / 255.0f, v->g / 255.0f, v->b / 255.0f, v->a / 255.0f) : Color();
        }
        void meshSetPlace(u32 i, const Vec3& p, CustomMesh* m) { if (gpu::MeshVertex* v = vertexOf(i, m)) { v->x = p.x; v->y = p.y; v->z = p.z; } }
        void meshSetNormal(u32 i, const Vec3& n, CustomMesh* m) { if (gpu::MeshVertex* v = vertexOf(i, m)) { const Vec3 u = n.normalized(); v->nx = u.x; v->ny = u.y; v->nz = u.z; } }
        void meshSetUv(u32 i, float u, float uv, CustomMesh* m) { if (gpu::MeshVertex* v = vertexOf(i, m)) { v->u = u; v->v = uv; } }
        void meshSetColor(u32 i, const Color& c, CustomMesh* m)
        {
            if (gpu::MeshVertex* v = vertexOf(i, m))
            {
                const auto byte = [](float f) { return static_cast<u8>(f <= 0 ? 0 : f >= 1 ? 255 : f * 255.0f + 0.5f); };
                v->r = byte(c.r);
                v->g = byte(c.g);
                v->b = byte(c.b);
                v->a = byte(c.a);
            }
        }

        void meshMove(u32 first, const Vec3& place, const Vec3& angles, const Vec3& size, CustomMesh* m)
        {
            m->moved = true;
            m->data.transform(first, compose(place, Quat::fromAngles(angles), size));
        }
        void meshSmooth(CustomMesh* m)
        {
            m->moved = true;
            m->data.computeNormals();
        }
        void meshClear(CustomMesh* m)
        {
            m->changed = true;
            m->data.clear();
        }
        bool meshBoxCell(const Vec3& half, CScriptArray* seeds, u32 which, const Color& outside, const Color& inside, float gap, Vec3& middle, float& volume, CustomMesh* m)
        {
            middle = {};
            volume = 0;
            if (seeds == nullptr || seeds->GetSize() == 0 || seeds->GetSize() > 4096)
            {
                return false;
            }
            GrowArray<Vec3, MemTag::Frame> points;
            for (u32 i = 0; i < seeds->GetSize(); i++)
            {
                if (!points.push(*static_cast<const Vec3*>(seeds->At(i))))
                {
                    return false;
                }
            }
            m->changed = true;
            return boxCell(half, points.begin(), points.count(), which, outside, inside, gap, m->data, middle, volume);
        }

        float modelRadius(const ModelRef* m) { return m->asset->model ? m->asset->model->radius : 0; }
        Vec3 modelLow(const ModelRef* m) { return m->asset->model ? m->asset->model->low : Vec3(); }
        Vec3 modelHigh(const ModelRef* m) { return m->asset->model ? m->asset->model->high : Vec3(); }
        u32 modelTriangles(const ModelRef* m)
        {
            u32 count = 0;
            if (m->asset->model)
            {
                for (const ModelPart& p : m->asset->model->parts)
                {
                    count += p.count[0] / 3;
                }
            }
            return count;
        }
        u32 modelAnimations(const ModelRef* m) { return m->asset->model ? m->asset->model->animations.count() : 0; }
        std::string modelAnimation(u32 index, const ModelRef* m) { return index < modelAnimations(m) ? m->asset->model->animations[index].name : ""; }
        float modelAnimationLength(const std::string& name, const ModelRef* m)
        {
            for (u32 i = 0; i < modelAnimations(m); i++)
            {
                if (name == m->asset->model->animations[i].name)
                {
                    return m->asset->model->animations[i].length;
                }
            }
            return 0;
        }
        u32 modelBorrow(const ModelRef* from, const std::string& only, const std::string& prefix, const CScriptArray* pairs, ModelRef* m)
        {
            if (!from || !m->asset->model || !from->asset->model)
            {
                scriptError("both models must have arrived first");
                return 0;
            }
            const char* said[kModelBones];
            u32 count = 0;
            for (u32 i = 0; pairs && i < pairs->GetSize() && count < kModelBones; i++)
            {
                said[count++] = static_cast<const std::string*>(pairs->At(i))->c_str();
            }
            return m->asset->model->borrow(*from->asset->model, only.c_str(), prefix.c_str(), said, count);
        }
        u32 modelBones(const ModelRef* m) { return m->asset->model ? m->asset->model->bones.count() : 0; }
        std::string modelBone(u32 index, const ModelRef* m) { return index < modelBones(m) ? m->asset->model->bones[index].name : ""; }

        // --- Entities ---

        Vec3 getPlace(const EntityRef* e) { const Spatial* s = someSpatial(e); return s ? s->place : Vec3(); }
        void setPlace(const Vec3& v, EntityRef* e) { if (Spatial* s = spatialOf(e)) s->place = v; }
        Vec3 getWorldPlace(const EntityRef* e) { return e->world ? e->world->space().worldPlace(e->id) : Vec3(); }
        Vec3 entityOutward(const Vec3& place, const EntityRef* e)
        {
            const Spatial* s = someSpatial(e);
            return s ? s->world.transformPoint(place) : place;
        }
        Vec3 getAngles(const EntityRef* e) { const Spatial* s = someSpatial(e); return s ? s->turn.angles() : Vec3(); }
        void setAngles(const Vec3& v, EntityRef* e) { if (Spatial* s = spatialOf(e)) s->turn = Quat::fromAngles(v); }
        Quat getOrientation(const EntityRef* e) { const Spatial* s = someSpatial(e); return s ? s->turn : Quat(); }
        void setOrientation(const Quat& q, EntityRef* e) { if (Spatial* s = spatialOf(e)) s->turn = q.normalized(); }
        Vec3 getSize(const EntityRef* e) { const Spatial* s = someSpatial(e); return s ? s->size : Vec3(1, 1, 1); }
        void setSize(const Vec3& v, EntityRef* e) { if (Spatial* s = spatialOf(e)) s->size = v; }
        Vec3 getForward(const EntityRef* e) { const Spatial* s = someSpatial(e); return s ? s->turn.rotate({ 0, 0, 1 }) : Vec3(0, 0, 1); }
        void entityFace(const Vec3& way, float part, EntityRef* e)
        {
            Spatial* s = spatialOf(e);
            if (s && (way.x != 0 || way.z != 0))
            {
                const Quat to = Quat::axisAngle({ 0, 1, 0 }, atan2f(way.x, way.z));
                s->turn = part >= 1 ? to : Quat::slerp(s->turn, to, part < 0 ? 0 : part);
            }
        }
        void entityTurn(const Vec3& about, float degrees, EntityRef* e)
        {
            Spatial* s = spatialOf(e);
            const float length = about.length();
            if (s && length > 0)
            {
                s->turn = (Quat::axisAngle(about / length, degrees * kDegrees) * s->turn).normalized();
            }
        }
        Vec3 getMotion(const EntityRef* e) { const Body3* b = someBody(e); return b ? b->velocity : Vec3(); }
        void setMotion(const Vec3& v, EntityRef* e)
        {
            if (Body3* b = bodyOf(e))
            {
                b->velocity = v;
                b->still = 0;
            }
        }
        Vec3 getTurning(const EntityRef* e) { const Body3* b = someBody(e); return b ? b->spin / kDegrees : Vec3(); }
        void setTurning(const Vec3& v, EntityRef* e)
        {
            if (Body3* b = bodyOf(e))
            {
                b->spin = v * kDegrees;
                b->still = 0;
            }
        }
        bool getWalker(const EntityRef* e) { const Body3* b = someBody(e); return b && b->walker; }
        void setWalker(bool v, EntityRef* e)
        {
            if (Body3* b = bodyOf(e))
            {
                b->walker = v;
                b->gravity = v && b->gravity == 0 ? 1 : b->gravity;
            }
        }
        Vec3 getGroundNormal(const EntityRef* e) { const Body3* b = someBody(e); return b ? b->ground : Vec3(0, 1, 0); }
        void entityPush(const Vec3& impulse, EntityRef* e) { if (e->world) e->world->space().push(e->id, impulse, nullptr); }
        void entityPushAt(const Vec3& impulse, const Vec3& at, EntityRef* e) { if (e->world) e->world->space().push(e->id, impulse, &at); }

        void entityModel(const ModelRef* model, EntityRef* e)
        {
            if (model == nullptr)
            {
                scriptError("null model");
            }
            else if (e->world)
            {
                e->world->space().setModel(e->id, model->asset);
            }
        }
        void entityMesh(CustomMesh* mesh, const Color& color, EntityRef* e)
        {
            if (mesh == nullptr)
            {
                scriptError("null mesh");
            }
            else if (e->world)
            {
                e->world->space().setCustom(e->id, mesh);
                if (Appearance* a = lookOf(e))
                {
                    a->color = color;
                }
            }
        }
        void entitySolid(Solid solid, const Color& color, EntityRef* e)
        {
            if (solid >= Solid::Count)
            {
                scriptError("no such solid");
            }
            else if (Appearance* a = lookOf(e))
            {
                a->solid = solid;
                a->color = color;
                // See-through, if its colour is.
                a->blend = color.a < 1 ? gpu::Blend::Alpha : gpu::Blend::None;
                a->casts = color.a >= 1;
            }
        }
        void entityGlow(float size, const Color& color, EntityRef* e)
        {
            if (Appearance* a = lookOf(e))
            {
                a->glowBall = true;
                a->casts = false;
                a->blend = gpu::Blend::Additive;
                a->color = color;
                setSize({ size, size, size }, e);
            }
        }
        void entitySkin(const TextureRef* texture, bool repeat, EntityRef* e)
        {
            if (e->world)
            {
                e->world->space().setTexture(e->id, texture ? texture->asset : nullptr);
                if (Appearance* a = lookOf(e))
                {
                    a->repeat = repeat;
                }
            }
        }
        void entityTessellate(float most, const TextureRef* heights, float depth, float round, float near, float far, EntityRef* e)
        {
            if (e->world)
            {
                e->world->space().setTessellation(e->id, most, heights ? heights->asset : nullptr, depth, round, near, far);
            }
        }
        float getTessellation(const EntityRef* e)
        {
            const Appearance* a = e->world ? e->world->space().getAppearance(e->id) : nullptr;
            return a ? a->tessellate : 0;
        }
        const Appearance* someLook(const EntityRef* e) { return e->world ? e->world->space().getAppearance(e->id) : nullptr; }
        float getShine(const EntityRef* e) { const Appearance* a = someLook(e); return a ? a->shine : 0; }
        float getGlowing(const EntityRef* e) { const Appearance* a = someLook(e); return a ? a->glow : 0; }
        bool getTwoSided(const EntityRef* e) { const Appearance* a = someLook(e); return a && a->twoSided; }
        bool getShadow(const EntityRef* e) { const Appearance* a = someLook(e); return a && a->casts; }
        float getAnimationSpeed(const EntityRef* e) { const Appearance* a = someLook(e); return a ? a->speed : 1; }
        bool getStreamed(const EntityRef* e) { const Spatial* s = someSpatial(e); return s && s->streamed; }
        Vec3 getColliderAt(const EntityRef* e) { const Collider3* c = e->world ? e->world->space().getCollider(e->id) : nullptr; return c ? c->middle : Vec3(); }
        void setShine(float v, EntityRef* e) { if (Appearance* a = lookOf(e)) a->shine = v; }
        void entityMaterial(float metal, float rough, EntityRef* e)
        {
            if (Appearance* a = lookOf(e))
            {
                a->material = true;
                a->metal = std::min(std::max(metal, 0.0f), 1.0f);
                a->rough = std::min(std::max(rough, 0.0f), 1.0f);
            }
        }

        // Copies of its look, placed from it.
        gpu::MeshCopy copyOf(const Vec3& place, const Quat& turn, const Vec3& size, const Color& tint)
        {
            gpu::MeshCopy c;
            c.world = compose(place, turn, size);
            c.tint = tint;
            return c;
        }
        int entityAddCopy(const Vec3& place, const Quat& turn, const Vec3& size, const Color& tint, EntityRef* e)
        {
            Copies* c = e->world ? e->world->space().copies(e->id) : nullptr;
            if (c == nullptr || c->each.count() >= Copies::kMost || !c->each.push(copyOf(place, turn, size, tint)))
            {
                scriptError("no room for another copy: there are at most 65536");
                return -1;
            }
            c->changed();
            return static_cast<int>(c->each.count() - 1);
        }
        void entitySetCopy(u32 index, const Vec3& place, const Quat& turn, const Vec3& size, const Color& tint, EntityRef* e)
        {
            const Appearance* a = someLook(e);
            if (a == nullptr || a->copies == nullptr || index >= a->copies->each.count())
            {
                scriptError("there is no such copy");
                return;
            }
            a->copies->each[index] = copyOf(place, turn, size, tint);
            a->copies->moved(index);
        }
        void entityClearCopies(EntityRef* e)
        {
            const Appearance* a = someLook(e);
            if (a && a->copies)
            {
                a->copies->each.clear();
                a->copies->changed();
            }
        }
        u32 entityCopyCount(const EntityRef* e)
        {
            const Appearance* a = someLook(e);
            return a && a->copies ? a->copies->each.count() : 0;
        }
        float getSway(const EntityRef* e) { const Appearance* a = someLook(e); return a ? a->sway : 0; }
        bool getImpostor(const EntityRef* e) { const Appearance* a = someLook(e); return a && a->impostor; }
        void setImpostor(bool v, EntityRef* e) { if (Appearance* a = lookOf(e)) a->impostor = v; }
        void entitySprite(const TextureRef* sheet, u32 angles, u32 frames, EntityRef* e)
        {
            if (e->world)
            {
                e->world->space().setSprite(e->id, sheet ? sheet->asset : nullptr, angles, frames);
            }
        }
        u32 getSpriteFrame(const EntityRef* e) { const Appearance* a = someLook(e); return a ? a->spriteFrame : 0; }
        void setSpriteFrame(u32 v, EntityRef* e)
        {
            if (e->world)
            {
                e->world->space().setSpriteFrame(e->id, v);
            }
        }
        void setSway(float v, EntityRef* e) { if (Appearance* a = lookOf(e)) a->sway = v; }
        void setGlowing(float v, EntityRef* e) { if (Appearance* a = lookOf(e)) a->glow = v; }
        void setTwoSided(bool v, EntityRef* e) { if (Appearance* a = lookOf(e)) a->twoSided = v; }
        void setShadow(bool v, EntityRef* e) { if (Appearance* a = lookOf(e)) a->casts = v; }
        u32 getDetail(const EntityRef* e) { const Appearance* a = e->world ? e->world->space().getAppearance(e->id) : nullptr; return a ? a->detail : 0; }
        void effectSetVec3(u32 index, const Vec3& v, EffectUse* effect)
        {
            effect->set(index, v.x);
            effect->set(index + 1, v.y);
            effect->set(index + 2, v.z);
        }
        void effectSetColor(u32 index, const Color& c, EffectUse* effect)
        {
            effect->set(index, c.r);
            effect->set(index + 1, c.g);
            effect->set(index + 2, c.b);
            effect->set(index + 3, c.a);
        }
        // Where the turn takes x, y and z, one to a float4 from index on: a shader turns a way d by
        // d.x * values[n].xyz + d.y * values[n + 1].xyz + d.z * values[n + 2].xyz.
        void effectSetTurn(u32 index, const Quat& turn, EffectUse* effect)
        {
            effectSetVec3(index, turn.rotate({ 1, 0, 0 }), effect);
            effectSetVec3(index + 4, turn.rotate({ 0, 1, 0 }), effect);
            effectSetVec3(index + 8, turn.rotate({ 0, 0, 1 }), effect);
        }
        void effectTexture(u32 which, const TextureRef* picture, EffectUse* effect)
        {
            if (which < 1 || which > 2)
            {
                scriptError("an effect's pictures more are 1 and 2");
                return;
            }
            effect->texture(which, picture ? picture->asset : nullptr);
        }
        void entityEffect(EffectUse* effect, EntityRef* e) { if (e->world) e->world->space().setEffect(e->id, effect); }
        // In space it lights what is within so many metres; on the plane, so many units round it.
        void entityLight(const Color& color, float range, bool shadows, EntityRef* e)
        {
            if (e->world == nullptr)
            {
                return;
            }
            if (e->world->space().getSpatial(e->id) == nullptr)
            {
                if (range <= 0)
                {
                    e->world->removeLight(e->id);
                }
                else if (Light2* l = e->world->light(e->id))
                {
                    l->color = color;
                    l->radius = range;
                }
                return;
            }
            if (Light3* l = e->world->space().light(e->id))
            {
                l->color = color;
                l->range = range > 0.01f ? range : 0.01f;
                l->outer = l->inner = -2;
                l->shadows = shadows;
                l->width = l->height = 0;
            }
        }
        void entitySpotlight(const Color& color, float range, float angle, float softness, bool shadows, EntityRef* e)
        {
            if (e->world == nullptr)
            {
                return;
            }
            if (Light3* l = e->world->space().light(e->id))
            {
                // Half of it each side of the way it faces; fading in over so much of that from its edge.
                const float half = std::min(std::max(angle, 1.0f), 170.0f) * 0.5f * 0.0174533f;
                l->color = color;
                l->range = range > 0.01f ? range : 0.01f;
                l->outer = cosf(half);
                l->inner = cosf(half * (1 - std::min(std::max(softness, 0.0f), 1.0f)) - 0.0001f);
                l->shadows = shadows;
                l->width = l->height = 0;
            }
        }
        void entityPanelLight(const Color& color, float width, float height, float range, EntityRef* e)
        {
            if (e->world == nullptr)
            {
                return;
            }
            if (Light3* l = e->world->space().light(e->id))
            {
                // Lit whole where things are lit physically; elsewhere a spotlight of half all round, fading to its edge.
                l->color = color;
                l->range = range > 0.01f ? range : 0.01f;
                l->outer = 0;
                l->inner = 0.5f;
                l->shadows = false;
                l->width = std::max(width, 0.001f);
                l->height = std::max(height, 0.001f);
            }
        }
        void entityEmit(const std::string& style, float rate, EntityRef* e)
        {
            if (e->world && e->world->alive(e->id) && !e->world->space().emit(e->id, style.c_str(), rate))
            {
                scriptError("no particles called " + style);
            }
        }
        void spaceBurst(const std::string& style, const Vec3& place, u32 count, const Vec3& aim)
        {
            if (!space().burst(style.c_str(), place, count, aim))
            {
                scriptError("no particles called " + style);
            }
        }
        bool entityAnimate(const std::string& name, bool loop, float change, EntityRef* e) { return e->world && e->world->space().play(e->id, name.c_str(), loop, change); }
        bool entityAttachBone(EntityRef* parent, const std::string& bone, EntityRef* e)
        {
            return e->world && (parent == nullptr || parent->world == e->world) && e->world->space().attachToBone(e->id, parent ? parent->id : 0, bone.c_str());
        }
        u32 entityBones(EntityRef* e) { return e->world ? e->world->space().boneCount(e->id) : 0; }
        std::string entityBone(u32 index, EntityRef* e) { return e->world ? e->world->space().boneName(e->id, index) : ""; }
        u32 entityMorphs(EntityRef* e) { return e->world ? e->world->space().morphCount(e->id) : 0; }
        std::string entityMorphName(u32 index, EntityRef* e) { return e->world ? e->world->space().morphName(e->id, index) : ""; }
        bool entityMorph(const std::string& name, float weight, EntityRef* e) { return e->world && e->world->space().holdMorph(e->id, name.c_str(), weight); }
        float entityMorphWeight(const std::string& name, EntityRef* e) { return e->world ? e->world->space().morphWeight(e->id, name.c_str()) : 0; }
        void entityUnmorph(const std::string& name, EntityRef* e)
        {
            if (e->world)
            {
                e->world->space().releaseMorph(e->id, name.c_str());
            }
        }
        void entityUnmorphAll(EntityRef* e)
        {
            if (e->world)
            {
                e->world->space().releaseMorph(e->id, nullptr);
            }
        }
        bool getAnimated(const EntityRef* e) { return e->world == nullptr || e->world->space().played(e->id); }
        bool entityBlend(CScriptArray* names, CScriptArray* at, float change, EntityRef* e)
        {
            if (e->world == nullptr || names == nullptr || at == nullptr || names->GetSize() != at->GetSize() || names->GetSize() > Moves::kBlends)
            {
                return false;
            }
            const char* list[Moves::kBlends];
            float points[Moves::kBlends];
            for (u32 i = 0; i < names->GetSize(); i++)
            {
                list[i] = static_cast<const std::string*>(names->At(i))->c_str();
                points[i] = *static_cast<const float*>(at->At(i));
            }
            return e->world->space().blend(e->id, list, points, names->GetSize(), change);
        }
        bool entityBlendPlane(CScriptArray* names, CScriptArray* at, float change, EntityRef* e)
        {
            if (e->world == nullptr || names == nullptr || at == nullptr || names->GetSize() != at->GetSize() || names->GetSize() > Moves::kBlends)
            {
                return false;
            }
            const char* list[Moves::kBlends];
            float xs[Moves::kBlends], ys[Moves::kBlends];
            for (u32 i = 0; i < names->GetSize(); i++)
            {
                list[i] = static_cast<const std::string*>(names->At(i))->c_str();
                const Vec2& p = *static_cast<const Vec2*>(at->At(i));
                xs[i] = p.x;
                ys[i] = p.y;
            }
            return e->world->space().blend(e->id, list, xs, names->GetSize(), change, ys);
        }
        Moves* movesOf(const EntityRef* e) { return e->world ? e->world->space().moves(e->id) : nullptr; }
        float getBlendBy(const EntityRef* e) { const Appearance* a = someLook(e); return a && a->moves ? a->moves->blends.by : 0; }
        void setBlendBy(float v, EntityRef* e) { if (Moves* m = movesOf(e)) m->blends.by = v; }
        Vec2 getBlendAt(const EntityRef* e) { const Appearance* a = someLook(e); return a && a->moves ? Vec2(a->moves->blends.by, a->moves->blends.byY) : Vec2(); }
        void setBlendAt(const Vec2& v, EntityRef* e)
        {
            if (Moves* m = movesOf(e))
            {
                m->blends.by = v.x;
                m->blends.byY = v.y;
            }
        }
        bool getRootMotion(const EntityRef* e) { const Appearance* a = someLook(e); return a && a->moves && a->moves->root; }
        void setRootMotion(bool v, EntityRef* e) { if (Moves* m = movesOf(e)) m->root = v; }
        bool entityAnimateLayer(const std::string& name, const std::string& bone, bool loop, float change, EntityRef* e)
        {
            return e->world && e->world->space().playLayer(e->id, name.c_str(), bone.c_str(), loop, change);
        }
        void entityStopLayer(float change, EntityRef* e) { if (e->world) e->world->space().stopLayer(e->id, change); }
        bool getLayerPlayed(const EntityRef* e) { return e->world == nullptr || e->world->space().layerPlayed(e->id); }
        bool entityLookAt(const std::string& bone, const Vec3& place, float amount, EntityRef* e)
        {
            return e->world && e->world->space().lookAt(e->id, bone.c_str(), place, amount);
        }
        bool entityRagdoll(bool limp, const Vec3& push, float change, EntityRef* e)
        {
            if (e->world == nullptr)
            {
                return false;
            }
            const Body3* body = e->world->space().getBody(e->id);
            return e->world->space().ragdoll(e->id, limp, body && body->mass > 0 ? body->mass : 60, push, change);
        }
        bool getRagdolled(const EntityRef* e) { return e->world && e->world->space().ragdolled(e->id); }
        bool entityCloth(u32 columns, u32 rows, float width, float height, const std::string& pins, float weight, EntityRef* e)
        {
            if (pins != "top" && pins != "left" && pins != "corners" && pins != "none")
            {
                scriptError("pins are top, left, corners or none");
                return false;
            }
            return e->world && e->world->space().cloth(e->id, columns, rows, width, height, pins.c_str(), weight);
        }
        bool entityPinCloth(u32 column, u32 row, EntityRef* to, EntityRef* e)
        {
            return e->world && e->world->space().pinCloth(e->id, column, row, to ? to->id : 0, true);
        }
        bool entityUnpinCloth(u32 column, u32 row, EntityRef* e) { return e->world && e->world->space().pinCloth(e->id, column, row, 0, false); }
        bool getIsCloth(const EntityRef* e) { return e->world && e->world->space().isCloth(e->id); }
        bool entitySoftBody(const std::string& shape, const Vec3& size, float mass, float stiffness, float pressure, u32 detail, EntityRef* e)
        {
            if (shape != "ball" && shape != "box")
            {
                scriptError("a soft body is a ball or a box");
                return false;
            }
            return e->world && e->world->space().softBody(e->id, shape == "ball", size, mass, stiffness, pressure, detail);
        }
        bool entitySoftPush(const Vec3& velocity, EntityRef* e) { return e->world && e->world->space().pushSoft(e->id, {}, velocity, 0); }
        bool entitySoftPoke(const Vec3& place, const Vec3& velocity, float reach, EntityRef* e)
        {
            return e->world && e->world->space().pushSoft(e->id, place, velocity, reach > 0.001f ? reach : 0.001f);
        }
        bool getIsSoft(const EntityRef* e) { return e->world && (e->world->space().isSoft(e->id) || e->world->isSoft(e->id)); }
        bool entityReach(const std::string& bone, const Vec3& place, float amount, EntityRef* e)
        {
            return e->world && e->world->space().reach(e->id, bone.c_str(), place, amount);
        }
        void entityLookAway(EntityRef* e)
        {
            const Appearance* a = someLook(e);
            if (a && a->moves)
            {
                a->moves->lookWanted = 0;
            }
        }
        void setAnimationSpeed(float v, EntityRef* e) { if (Appearance* a = lookOf(e)) a->speed = v; }
        // The one animation playing, if a model has come and plays one alone: not a blend.
        const ModelAnimation* playing(const Appearance* a)
        {
            return a && a->model && a->model->model && a->animation >= 0 && static_cast<u32>(a->animation) < a->model->model->animations.count()
                ? &a->model->model->animations[static_cast<u32>(a->animation)] : nullptr;
        }
        float getAnimationTime(const EntityRef* e) { const Appearance* a = someLook(e); return playing(a) ? a->time : 0; }
        // How far through: a blend's time is already that.
        float getAnimationPhase(const EntityRef* e)
        {
            const Appearance* a = someLook(e);
            if (a && a->animation == -2)
            {
                return a->time;
            }
            const ModelAnimation* m = playing(a);
            return m && m->length > 0 ? a->time / m->length : 0;
        }
        float getAnimationLength(const EntityRef* e) { const ModelAnimation* m = playing(someLook(e)); return m ? m->length : 0; }
        void setAnimationTime(float v, EntityRef* e)
        {
            Appearance* a = lookOf(e);
            const ModelAnimation* m = playing(a);
            if (m == nullptr)
            {
                return;
            }
            // Wrapped round if it loops, else kept within it; bent again at once.
            if (a->loop && m->length > 0)
            {
                v = fmodf(v, m->length);
                v = v < 0 ? v + m->length : v;
            }
            a->time = v < 0 ? 0 : v > m->length ? m->length : v;
            a->change = 0;
            a->bentReady = false;
        }

        // A point of its animation, 0 to 1, or of a blend's steps, which go round.
        void setAnimationPhase(float v, EntityRef* e)
        {
            Appearance* a = lookOf(e);
            if (a && a->animation == -2)
            {
                v -= floorf(v);
                a->time = v;
                a->change = 0;
                a->bentReady = false;
                return;
            }
            const ModelAnimation* m = playing(a);
            if (m != nullptr)
            {
                setAnimationTime(v * m->length, e);
            }
        }

        void collide(EntityRef* e, Shape3 shape, const Vec3& half, u32 group, u32 hits)
        {
            Collider3* c = e->world ? e->world->space().collider(e->id) : nullptr;
            if (group >= kGroups)
            {
                scriptError("groups are 0 to 15");
            }
            else if (c)
            {
                c->shape = shape;
                c->half = { half.x > 0.001f ? half.x : 0.001f, half.y > 0.001f ? half.y : 0.001f, half.z > 0.001f ? half.z : 0.001f };
                c->group = static_cast<u8>(group);
                c->hits = static_cast<u16>(hits);
                c->hulls = nullptr;
            }
        }
        void entitySphere(float radius, u32 group, u32 hits, EntityRef* e) { collide(e, Shape3::Sphere, { radius, radius, radius }, group, hits); }
        void entityCube(const Vec3& size, u32 group, u32 hits, EntityRef* e) { collide(e, Shape3::Box, size * 0.5f, group, hits); }
        void entityCapsule(float radius, float height, u32 group, u32 hits, EntityRef* e) { collide(e, Shape3::Capsule, { radius, height * 0.5f, radius }, group, hits); }
        void entityExact(u32 group, u32 hits, EntityRef* e) { collide(e, Shape3::Shell, { 0.01f, 0.01f, 0.01f }, group, hits); }
        void entityConvex(u32 points, u32 pieces, u32 group, u32 hits, bool follow, EntityRef* e)
        {
            collide(e, Shape3::Hull, { 0.5f, 0.5f, 0.5f }, group, hits);
            if (Collider3* c = e->world ? e->world->space().getCollider(e->id) : nullptr)
            {
                c->hullPoints = static_cast<u8>(points < 4 ? 4 : points > kHullPointsMost ? kHullPointsMost : points);
                c->hullPieces = static_cast<u8>(pieces < 1 ? 1 : pieces > kHullPiecesMost ? kHullPiecesMost : pieces);
                c->hullFollows = follow;
            }
        }
        void setColliderAt(const Vec3& v, EntityRef* e) { if (Collider3* c = e->world ? e->world->space().getCollider(e->id) : nullptr) c->middle = v; }

        // --- Space:: ---

        EntityRef* spaceSpawn(const Vec3& at)
        {
            World& w = *services().world;
            const u32 id = w.spawn({});
            if (id == 0)
            {
                scriptError("too many entities");
            }
            else if (Spatial* s = w.space().spatial(id))
            {
                s->place = at;
                w.space().transform(id & 0xFFFF);
            }
            return w.ref(id);
        }
        EntityRef* spaceDecal(const TextureRef* picture, const Vec3& place, const Vec3& facing, float size, float degrees, const Color& color)
        {
            World& w = *services().world;
            const u32 id = w.space().decal(picture ? picture->asset : nullptr, place, facing, size, degrees, color);
            return id ? w.ref(id) : nullptr;
        }
        u32 spaceDecalLimit() { return space().decalLimit(); }
        void spaceSetDecalLimit(u32 v) { space().setDecalLimit(v); }
        void spaceDraw(Canvas* c) { if (c) space().draw(*c, 0, 0, 0, 0); }
        void spaceDrawIn(Canvas* c, float x, float y, float w, float h) { if (c && w > 0 && h > 0) space().draw(*c, x, y, w, h); }
        void spaceCamera(const Vec3& from, const Vec3& to, float angle) { space().setCamera(from, to, angle); }
        void spaceSun(const Vec3& direction, const Color& color) { space().setSun(direction, color); }
        void spaceAmbient(const Color& sky, const Color& ground) { space().setAmbient(sky, ground); }
        void spaceSky(const Color& top, const Color& horizon) { space().setSky(top, horizon); }
        void spaceFog(const Color& color, float start, float end) { space().setFog(color, start, end); }
        void spaceHaze(float thickness, const Color& color, float height, float thinning) { space().setHaze(thickness, color, height, thinning); }
        bool spaceHazes() { return space().hazes(); }
        float spaceHazeAhead() { return space().hazeAhead(); }
        void spaceSetHazeAhead(float v) { space().setHazeAhead(v); }
        u32 spaceHazeSteps() { return space().hazeSteps(); }
        void spaceSetHazeSteps(u32 v) { space().setHazeSteps(v); }
        float spaceHazeReach() { return space().hazeReach(); }
        float spaceMotionBlur() { return space().motionBlur(); }
        bool spaceObjectMotion() { return space().objectMotion(); }
        void spaceSetObjectMotion(bool on) { space().setObjectMotion(on); }
        void spacePlanet(u32 seed, float radius, float height, float sea) { space().makePlanet(seed, radius, height, sea); }
        void spaceClearPlanet() { space().clearPlanet(); }
        bool spaceHasPlanet() { return space().planet().has(); }
        Vec3 spacePlanetPlace() { return space().planet().place(); }
        void spaceSetPlanetPlace(const Vec3& place) { space().planet().setPlace(place); }
        Quat spacePlanetTurn() { return space().planet().turn(); }
        void spaceSetPlanetTurn(const Quat& turn) { space().planet().setTurn(turn.normalized()); }
        float spacePlanetRadius() { return space().planet().radius(); }
        float spacePlanetSea() { return space().planet().sea(); }
        float spacePlanetHeight(const Vec3& direction) { return space().planet().height(direction); }
        float spacePlanetAltitude(const Vec3& at) { return space().planet().altitude(at); }
        void spacePlanetColors(const Color& sand, const Color& grass, const Color& rock, const Color& snow, const Color& shallow, const Color& deep)
        {
            const gpu::Color colors[6] = { sand, grass, rock, snow, shallow, deep };
            space().planet().setColors(colors);
        }
        float spacePlanetDetail() { return space().planet().detail(); }
        void spaceSetPlanetDetail(float detail) { space().planet().setDetail(detail); }
        void spacePlanetAir(float thickness, const Color& scatter, float haze) { space().planet().setAir(thickness, scatter, haze); }
        void spacePlanetClouds(float cover, float height, float speed) { space().planet().setClouds(cover, height, speed); }
        bool spacePlanetVariety() { return space().planet().variety(); }
        void spaceSetPlanetVariety(bool v) { space().planet().setVariety(v); }
        float spacePlanetGrain() { return space().planet().grain(); }
        float spacePlanetCloudDepth() { return space().planet().cloudDepth(); }
        bool spacePlanetFineAir() { return space().planet().fineAir(); }
        void spaceSetPlanetFineAir(bool b) { space().planet().setFineAir(b); }
        bool spacePlanetSeaReflects() { return space().planet().seaReflects(); }
        void spaceSetPlanetSeaReflects(bool b) { space().planet().setSeaReflects(b); }
        void spaceSetPlanetCloudDepth(float m) { space().planet().setCloudDepth(m); }
        void spaceSetPlanetGrain(float g) { space().planet().setGrain(g); }
        bool spacePlanetSharpShore() { return space().planet().sharpShore(); }
        void spaceSetPlanetSharpShore(bool sharp) { space().planet().setSharpShore(sharp); }
        void spacePlanetLights(const TextureRef* picture, float brightness) { space().setPlanetLights(picture ? picture->asset : nullptr, brightness); }
        u32 spacePlanetPieces() { return space().planet().drawn(); }
        u32 spacePlanetWaiting() { return space().planet().waiting(); }
        void spaceSetMotionBlur(float amount) { space().setMotionBlur(amount); }
        void spaceSetHazeReach(float v) { space().setHazeReach(v); }
        Vec3 spaceWind() { return space().wind(); }
        void spaceGrass(const ModelRef* tuft, float perSquareMetre, float distance) { space().setGrass(tuft ? tuft->asset : nullptr, perSquareMetre, distance); }
        float spaceImpostors() { return space().impostors(); }
        bool spaceNavigate(const Vec3& middle, float size, float cell, float climb, u32 groups) { return space().navigate(middle, size, cell, climb, groups); }
        bool spaceNavigateFloors(const Vec3& middle, float size, float cell, float climb, u32 groups, u32 floors, float headroom) { return space().navigate(middle, size, cell, climb, groups, floors, headroom); }
        bool spacePath(const Vec3& from, const Vec3& to, CScriptArray* out)
        {
            GrowArray<Vec3> way;
            const bool reached = space().findPath(from, to, way);
            if (out)
            {
                out->Resize(way.count());
                for (u32 i = 0; i < way.count(); i++)
                {
                    *static_cast<Vec3*>(out->At(i)) = way[i];
                }
            }
            return reached;
        }
        bool spaceWalkable(const Vec3& at) { return space().walkable(at); }
        Vec3 spaceNearestWalkable(const Vec3& at)
        {
            Vec3 out = at;
            space().nearestWalkable(at, out);
            return out;
        }
        void spaceSetImpostors(float v) { space().setImpostors(v); }
        void spaceSetWind(const Vec3& v) { space().setWind(v); }
        bool spaceLines() { return space().lines(); }
        void spaceSetLines(bool v) { space().setLines(v); }
        void spaceShadows(float strength, float distance) { space().setShadows(strength, distance); }
        bool spaceGetHdr() { return space().hdr(); }
        bool spaceGetRays() { return space().rays(); }
        void spaceSetRays(bool on) { space().setRays(on); }
        bool spaceGetRayReflections() { return space().rayReflections(); }
        void spaceSetRayReflections(bool on) { space().setRayReflections(on); }
        u32 spaceGetRaySamples() { return space().raySamples(); }
        void spaceSetRaySamples(u32 n) { space().setRaySamples(n); }
        float spaceGetRaySunSize() { return space().raySunSize(); }
        void spaceSetRaySunSize(float v) { space().setRaySunSize(v); }
        float spaceGetRayLightSize() { return space().rayLightSize(); }
        void spaceSetRayLightSize(float v) { space().setRayLightSize(v); }
        float spaceGetRayOcclusion() { return space().rayOcclusion(); }
        void spaceSetRayOcclusion(float v) { space().setRayOcclusion(v); }
        bool spaceCanTrace() { return services().device && services().device->rayTracing(); }
        bool spaceTraced() { return space().traced(); }
        void spaceSetHdr(bool on) { space().setHdr(on); }
        bool spaceBakeLight(const Vec3& middle, const Vec3& size, float spacing) { return space().bakeLight(middle, size, spacing); }
        bool spaceLightBaking() { return space().lightBaking(); }
        float spaceLightBaked() { return space().lightBaked(); }
        std::string spaceLightProbeText() { return space().lightProbes(); }
        bool spaceUseLightProbes(const std::string& text) { return space().setLightProbes(text); }
        void spaceForgetLight() { space().forgetLight(); }
        bool spaceGetLightProbes() { return space().lightProbesOn(); }
        void spaceSetLightProbes(bool on) { space().setLightProbesOn(on); }
        u32 spaceLightProbeCount() { return space().lightProbeCount(); }
        bool spaceGetProbesEachPixel() { return space().lightProbesEachPixel(); }
        void spaceSetProbesEachPixel(bool on) { space().setLightProbesEachPixel(on); }
        bool spaceProbesInPixels() { return space().lightProbesByPixel(); }
        bool spaceRelight(float seconds, u32 perFrame) { return space().relight(seconds, perFrame); }
        bool spaceRelighting() { return space().relighting(); }
        int spaceReflectionBox(const Vec3& low, const Vec3& high, const Vec3& from, const Pixels* picture)
        {
            const u8* rgba = nullptr;
            u32 width = 0, height = 0;
            if (picture && !pixelsOf(picture, rgba, width, height))
            {
                return -1;
            }
            return space().addReflectionBox(low, high, from, rgba, width, height);
        }
        void spaceRetakeReflections() { space().retakeReflections(); }
        bool spaceReflectionsTaking() { return space().reflectionsTaking(); }
        void spaceForgetReflections() { space().forgetReflections(); }
        u32 spaceReflectionBoxCount() { return space().reflectionBoxCount(); }
        Pixels* spaceReflectionPicture(int box)
        {
            const u8* rgba = nullptr;
            u32 width = 0, height = 0;
            return box >= 0 && space().reflectionPixels(static_cast<u32>(box), rgba, width, height) ? pixelsFromRgba(rgba, width, height) : nullptr;
        }
        bool spaceGetReflectionBoxes() { return space().reflectionBoxesOn(); }
        bool spaceCanReflect() { return space().canReflect(); }
        void spaceSetReflectionBoxes(bool on) { space().setReflectionBoxesOn(on); }
        // As a thing facing that way there is lit from all round: the probes' light, or else the sky's and the ground's.
        Color spaceLightAt(const Vec3& place, const Vec3& facing)
        {
            const Vec3 n = facing.dot(facing) > 1e-12f ? facing.normalized() : Vec3(0, 1, 0);
            gpu::Color six[6];
            if (!space().lightProbesOn() || !space().lightAt(place, six))
            {
                const gpu::Color sky = space().ambientSky(), ground = space().ambientGround();
                const float t = n.y * 0.5f + 0.5f;
                return Color(ground.r + (sky.r - ground.r) * t, ground.g + (sky.g - ground.g) * t, ground.b + (sky.b - ground.b) * t, 1);
            }
            const float q[3] = { n.x * n.x, n.y * n.y, n.z * n.z };
            const gpu::Color& x = six[n.x >= 0 ? 0 : 1];
            const gpu::Color& y = six[n.y >= 0 ? 2 : 3];
            const gpu::Color& z = six[n.z >= 0 ? 4 : 5];
            return Color(q[0] * x.r + q[1] * y.r + q[2] * z.r, q[0] * x.g + q[1] * y.g + q[2] * z.g, q[0] * x.b + q[1] * y.b + q[2] * z.b, 1);
        }
        float spaceGetExposure() { return space().hdrLook().exposure; }
        void spaceSetExposure(float v) { space().hdrLook().exposure = v > 0 ? v : 0.0001f; }
        void spaceHdrBloom(float strength, float threshold, float spread)
        {
            gpu::Hdr& h = space().hdrLook();
            h.bloom = strength > 0 ? strength : 0;
            h.threshold = threshold > 0 ? threshold : 0;
            h.spread = spread > 0 ? spread : 0;
        }
        bool spaceFloatPictures() { return services().device && services().device->floatPictures(); }
        void spaceFarthest(float distance) { space().setFar(distance); }
        Vec3 spaceGetGravity() { return space().gravity(); }
        void spaceGravity(const Vec3& g) { space().setGravity(g); }
        void spaceGround(float height) { space().setGround(height); }
        void spaceWater(float height, const Color& color) { space().setWater(height, color); }
        void spaceWaterWaves(float height, float length, float speed, float choppy) { space().setWaterWaves(height, length, speed, choppy); }
        void spaceWaterColors(const Color& shallow, const Color& deep) { space().setWaterColors(shallow, deep); }
        void spaceWaterFoam(float shore, float crests) { space().setWaterFoam(shore, crests); }
        void spaceWaterOcean(float wind, float direction, float choppy) { space().setWaterOcean(wind, direction, choppy); }
        float spaceWaterHeight(float x, float z) { return space().waterHeight(x, z); }
        Vec3 spaceWaterNormal(float x, float z)
        {
            Vec3 n(0, 1, 0);
            space().waterHeight(x, z, &n);
            return n;
        }
        u32 spaceMist(const Vec3& middle, const Vec3& size, const Color& color, float thickness, float swirl, float grain) { return space().addMist(middle, size, color, thickness, swirl, grain); }
        bool spaceMoveMist(u32 id, const Vec3& middle) { return space().moveMist(id, middle); }
        void spaceRemoveMist(u32 id) { space().removeMist(id); }
        void spaceClearMists() { space().clearMists(); }
        bool spaceVoxels(const Vec3& corner, u32 across, u32 high, u32 deep, float size) { return space().makeVoxels(corner, across, high, deep, size); }
        void spaceClearVoxels() { space().clearVoxels(); }
        u32 spaceVoxel(int x, int y, int z) { return space().voxel(x, y, z); }
        bool spaceSetVoxel(int x, int y, int z, u32 kind) { return space().setVoxel(x, y, z, kind); }
        u32 spaceFillVoxels(int x0, int y0, int z0, int x1, int y1, int z1, u32 kind) { return space().fillVoxels(x0, y0, z0, x1, y1, z1, kind); }
        u32 spaceVoxelBall(const Vec3& middle, float radius, u32 kind) { return space().voxelBall(middle, radius, kind); }
        void spaceVoxelHills(u32 seed, float height, float roughness, int sea, float caves) { space().voxelHills(seed, height, roughness, sea, caves); }
        void spaceVoxelColor(u32 kind, const Color& top, const Color& side) { space().setVoxelColor(kind, top, side); }
        int spaceVoxelTop(int x, int z) { return space().voxelTop(x, z); }
        Vec3 spaceVoxelCell(const Vec3& at) { return space().voxelCell(at); }
        Vec3 spaceVoxelPlace(int x, int y, int z) { return space().voxelPlace(x, y, z); }
        bool spaceVoxelRay(const Vec3& from, const Vec3& to, Vec3& cell, Vec3& face, Vec3& hit) { return space().voxelRay(from, to, cell, face, hit); }
        u32 spaceVoxelChunks() { return space().voxelChunks(); }
        u32 spaceVoxelsWaiting() { return space().voxelsWaiting(); }
        void spaceWaterStyle(const std::string& name)
        {
            Space& s = space();
            s.setWaterCartoon(name == "cartoon");
            s.setWaterOcean(name == "ocean" ? 11.0f : 0.0f, 25, 1);
            if (name == "ocean") { s.setWaterFoam(1, 1); }
            else if (name == "calm") { s.setWaterWaves(0.05f, 6, 0.6f, 0); s.setWaterFoam(0.5f, 0); }
            else if (name == "sea") { s.setWaterWaves(0.18f, 9, 1, 0.2f); s.setWaterFoam(1, 0); }
            else if (name == "choppy") { s.setWaterWaves(0.45f, 10, 1.2f, 0.75f); s.setWaterFoam(1, 0.6f); }
            else if (name == "storm") { s.setWaterWaves(1.3f, 18, 1.3f, 0.9f); s.setWaterFoam(1, 1); }
            else if (name == "cartoon") { s.setWaterWaves(0.12f, 8, 0.8f, 0.3f); s.setWaterFoam(1.2f, 0); }
            else scriptError("water styles are calm, sea, choppy, storm, cartoon and ocean");
        }
        void spaceLand(u32 seed, u32 squares, float spacing, float height, float roughness, bool island)
        {
            if (!space().makeLand(seed, squares, spacing, height, roughness, island))
            {
                scriptError("no room for the land");
            }
        }
        void spaceLandFrom(const Pixels* heights, float spacing, float height)
        {
            const u8* rgba = nullptr;
            u32 width = 0, down = 0;
            if (!pixelsOf(heights, rgba, width, down))
            {
                scriptError("land needs a picture of heights");
                return;
            }
            if (!space().makeLandFrom(rgba, width, down, spacing, height))
            {
                scriptError("no room for the land");
            }
        }
        void spaceEndless(u32 seed, float spacing, float height, float roughness, u32 reach)
        {
            if (!space().makeEndlessLand(seed, spacing, height, roughness, reach))
            {
                scriptError("no room for the land");
            }
        }
        // Land the script works out, a region at a time: its function fills two arrays kept for it.
        struct ScriptLand
        {
            ScriptHost* host;
            asIScriptFunction* fill;
            CScriptArray* heights;
            CScriptArray* colors;
        };

        bool scriptLandFill(void* user, float x, float z, float spacing, u32 across, float* heights, gpu::Color* colors, bool& colored)
        {
            ScriptLand& land = *static_cast<ScriptLand*>(user);
            const u32 n = across * across;
            land.heights->Resize(n);
            for (u32 i = 0; i < n; i++)
            {
                *static_cast<float*>(land.heights->At(i)) = 0;
            }
            land.colors->Resize(0);
            const ScriptHost::Argument arguments[] = { x, z, spacing, static_cast<int>(across), static_cast<void*>(land.heights), static_cast<void*>(land.colors) };
            if (!land.host->callWith(land.fill, arguments, 6) || land.heights->GetSize() != n)
            {
                return false;
            }
            memcpy(heights, land.heights->At(0), n * sizeof(float));
            // An array of objects holds each on its own, Colors too: one at a time.
            colored = land.colors->GetSize() == n;
            for (u32 i = 0; colored && i < n; i++)
            {
                colors[i] = *static_cast<const gpu::Color*>(land.colors->At(i));
            }
            return true;
        }

        void scriptLandLetGo(void* user)
        {
            ScriptLand* land = static_cast<ScriptLand*>(user);
            land->fill->Release();
            land->heights->Release();
            land->colors->Release();
            destroy(land);
        }

        void spaceSourcedLand(asIScriptFunction* fill, float spacing, u32 reach)
        {
            if (fill == nullptr)
            {
                scriptError("land needs a function to fill its regions");
                return;
            }
            asIScriptEngine* engine = asGetActiveContext()->GetEngine();
            ScriptLand* land = create<ScriptLand>(MemTag::Script);
            if (land == nullptr)
            {
                fill->Release();
                scriptError("no room for the land");
                return;
            }
            land->host = services().host;
            land->fill = fill;
            land->heights = CScriptArray::Create(engine->GetTypeInfoByDecl("array<float>"));
            land->colors = CScriptArray::Create(engine->GetTypeInfoByDecl("array<Color>"));
            if (!space().makeSourcedLand(scriptLandFill, land, scriptLandLetGo, spacing, reach))
            {
                scriptError("no room for the land");
            }
        }

        bool spaceNextRegion(int& x, int& z, bool& arrived) { return space().nextRegion(x, z, arrived); }
        float spaceRegionSize() { return space().regionSize(); }
        u32 spaceRegions() { return space().regions(); }
        u32 spaceRegionsWaiting() { return space().regionsWaiting(); }
        int spaceLoad(const std::string& name, const Vec3& at, bool streamed)
        {
            Services& s = services();
            char path[192];
            if (!resolveAsset(s, name.c_str(), path, sizeof(path)))
            {
                scriptError("asset names start with asset:, shared: or engine: (" + name + ")");
                return 0;
            }
            FileData file;
            if (!readOwn(s, name.c_str(), file))
            {
                scriptError(std::string(path) + " cannot be read");
                return 0;
            }
            const int count = space().load(path, file, s.folder, at, streamed);
            if (count < 0)
            {
                scriptError(s.world->takeError());
            }
            return count;
        }
        EntityRef* spaceMake(JsonValue* json, const Vec3& at)
        {
            Services& s = services();
            if (json == nullptr)
            {
                scriptError("null json");
                return nullptr;
            }
            // As text, so that there is one thing that reads them.
            const std::string text = json->write(true);
            JsonTree tree;
            const u32 id = tree.parse(text.data(), text.size()) ? space().make(tree.root(), s.folder, at) : 0;
            if (id == 0)
            {
                scriptError(s.world->takeError());
                return nullptr;
            }
            return s.world->ref(id);
        }
        void setStreamed(bool v, EntityRef* e) { if (e->world) e->world->space().setStreamed(e->id, v); }
        void spaceLandColors(const Color& low, const Color& middle, const Color& high, const Color& steep, float lowHeight, float highHeight) { space().setLandColors(low, middle, high, steep, lowHeight, highHeight); }
        void spaceFlatten(float x, float z, float radius) { space().flatten(x, z, radius, space().heightAt(x, z)); }
        void spaceFlattenTo(float x, float z, float radius, float height) { space().flatten(x, z, radius, height); }
        float spaceHeight(float x, float z) { return space().heightAt(x, z); }
        Vec3 spaceNormal(float x, float z) { return space().normalAt(x, z); }
        void handWork(bool done)
        {
            if (!done && (!space().hasLand() || space().streaming()))
            {
                scriptError("there is no land there to change, or no more room for what was done to it");
            }
        }
        void spaceRaise(float x, float z, float radius, float by) { handWork(space().raise(x, z, radius, by)); }
        void spaceSmooth(float x, float z, float radius, float amount) { handWork(space().smooth(x, z, radius, amount)); }
        void spaceLevel(float x, float z, float radius, float height, float amount) { handWork(space().level(x, z, radius, height, amount)); }
        void spacePaint(float x, float z, float radius, const Color& color, float amount) { handWork(space().paint(x, z, radius, color, amount)); }
        void spaceHole(float x, float z, float radius, bool open) { handWork(space().hole(x, z, radius, open)); }
        bool spaceEdges() { return space().edges(); }
        void spaceSetEdges(bool v) { space().setEdges(v); }
        void spaceSkyPicture(const TextureRef* t) { space().setSkyPicture(t ? t->asset : nullptr); }
        void spaceOcclusion(float strength, float radius)
        {
            space().look().occlusion = clampFloat(strength, 0, 1);
            space().look().occlusionRadius = radius > 0.05f ? radius : 0.05f;
        }
        void spaceReflections(float strength, float sky)
        {
            space().look().reflections = clampFloat(strength, 0, 1);
            space().look().reflectSky = clampFloat(sky, 0, 1);
        }
        void spacePuddles(float cover, float size, float rain)
        {
            gpu::SpaceLook& l = space().look();
            l.puddles = clampFloat(cover, 0, 1);
            l.puddleSize = size > 0.1f ? size : 0.1f;
            l.rain = clampFloat(rain, 0, 1);
        }
        void spaceFocus(float distance, float depth, float blur, float falloff, float bokeh)
        {
            gpu::SpaceLook& l = space().look();
            l.focus = distance > 0 ? distance : 0;
            l.focusDepth = depth > 0 ? depth : 0;
            l.focusBlur = clampFloat(blur, 0, 40);
            l.focusFalloff = falloff > 0.01f ? falloff : 0.01f;
            l.bokeh = clampFloat(bokeh, 0, 4);
        }
        void spaceSkinScatter(float strength, float width)
        {
            gpu::SpaceLook& l = space().look();
            l.scatter = clampFloat(strength, 0, 1);
            l.scatterWidth = clampFloat(width, 0.001f, 0.05f);
        }
        void spaceExposure(float brightness, float range, float speed)
        {
            space().look().exposure = clampFloat(brightness, 0, 1);
            space().look().exposureRange = range > 1 ? range : 1;
            space().setExposureSpeed(speed);
        }
        bool spaceSeesDepth() { return space().seesDepth(); }
        bool spaceTessellates() { return space().tessellates(); }
        bool spaceCopiesAtOnce() { return space().copiesAtOnce(); }
        bool spaceCopyDetail() { return space().copyDetail(); }
        void spaceSetCopyDetail(bool on) { space().setCopyDetail(on); }
        float spaceDoppler() { return space().m_doppler; }
        bool spaceShowShapes() { return space().m_showShapes; }
        gpu::Color debugColor(const Color& c) { return gpu::Color(c.r, c.g, c.b, 1); }
        void spaceDebugLine(const Vec3& a, const Vec3& b, const Color& c) { space().debugLine(a, b, debugColor(c)); }
        void spaceDebugRay(const Vec3& from, const Vec3& way, const Color& c)
        {
            const gpu::Color g = debugColor(c);
            const Vec3 to = from + way;
            space().debugLine(from, to, g);
            // A small head, across the way it goes.
            const float far = way.length();
            if (far > 1e-6f)
            {
                const Vec3 d = way * (1.0f / far);
                Vec3 side = d.cross(fabsf(d.y) < 0.9f ? Vec3(0, 1, 0) : Vec3(1, 0, 0)).normalized() * (far * 0.08f);
                space().debugLine(to, to - d * (far * 0.15f) + side, g);
                space().debugLine(to, to - d * (far * 0.15f) - side, g);
            }
        }
        void spaceDebugBox(const Vec3& middle, const Vec3& size, const Quat& turn, const Color& c)
        {
            const gpu::Color g = debugColor(c);
            Vec3 corner[8];
            for (int i = 0; i < 8; i++)
            {
                const Vec3 local((i & 1 ? 0.5f : -0.5f) * size.x, (i & 2 ? 0.5f : -0.5f) * size.y, (i & 4 ? 0.5f : -0.5f) * size.z);
                corner[i] = middle + turn.rotate(local);
            }
            static const int kEdges[12][2] = { { 0, 1 }, { 2, 3 }, { 4, 5 }, { 6, 7 }, { 0, 2 }, { 1, 3 }, { 4, 6 }, { 5, 7 }, { 0, 4 }, { 1, 5 }, { 2, 6 }, { 3, 7 } };
            for (const auto& e : kEdges)
            {
                space().debugLine(corner[e[0]], corner[e[1]], g);
            }
        }
        void spaceDebugSphere(const Vec3& middle, float radius, const Color& c)
        {
            const gpu::Color g = debugColor(c);
            constexpr int kAround = 24;
            for (int ring = 0; ring < 3; ring++)
            {
                for (int i = 0; i < kAround; i++)
                {
                    const float a0 = 6.2831853f * static_cast<float>(i) / kAround, a1 = 6.2831853f * static_cast<float>(i + 1) / kAround;
                    const auto at = [&](float a) {
                        const float s = sinf(a) * radius, k = cosf(a) * radius;
                        return middle + (ring == 0 ? Vec3(k, s, 0) : ring == 1 ? Vec3(k, 0, s) : Vec3(0, k, s));
                    };
                    space().debugLine(at(a0), at(a1), g);
                }
            }
        }
        void spaceDebugGrid(const Vec3& middle, float size, float spacing, const Color& c)
        {
            const gpu::Color g = debugColor(c);
            if (spacing <= 0 || size <= 0)
            {
                return;
            }
            const int lines = static_cast<int>(size / spacing);
            const float half = static_cast<float>(lines) * spacing * 0.5f;
            for (int i = 0; i <= lines && i <= 500; i++)
            {
                const float k = -half + static_cast<float>(i) * spacing;
                space().debugLine(middle + Vec3(k, 0, -half), middle + Vec3(k, 0, half), g);
                space().debugLine(middle + Vec3(-half, 0, k), middle + Vec3(half, 0, k), g);
            }
        }
        void spaceSetShowShapes(bool v) { space().m_showShapes = v; }
        bool spaceManyLights() { return space().manyLights(); }
        void spaceSetManyLights(bool v) { space().setManyLights(v); }
        u32 spaceMoreShadows() { return space().moreShadows(); }
        void spaceSetMoreShadows(u32 v) { space().setMoreShadows(v); }
        bool spaceShowNavigation() { return space().m_showNavigation; }
        void spaceSetShowNavigation(bool v) { space().m_showNavigation = v; }
        void spaceSetDoppler(float v) { space().m_doppler = clampFloat(v, 0, 4); }
        std::string spaceLandEdits() { return space().landEdits(); }
        bool spaceRestoreLand(const std::string& text) { return space().setLandEdits(text); }
        float spaceLandSize() { return space().landSize(); }

        void spaceShape(gpu::FieldKind kind, const Vec3& place, const Vec3& size, const Color& color, float soft, gpu::FieldOperation operation, float turn)
        {
            gpu::Field& f = space().field();
            if (f.count < gpu::kFieldShapes && kind <= gpu::FieldKind::Cylinder && operation <= gpu::FieldOperation::Keep)
            {
                gpu::FieldShape& s = f.shapes[f.count++];
                s.kind = kind;
                s.operation = operation;
                s.place = place;
                s.size = size;
                s.soft = soft;
                s.turn = turn * kDegrees;
                s.color = color;
            }
        }
        void spaceClearShapes() { space().field().count = 0; }
        void spaceShapeLook(float shine, float reflection, float repeat, float farthest, u32 steps)
        {
            gpu::Field& f = space().field();
            f.shine = shine;
            f.reflection = reflection;
            f.repeat = repeat;
            f.farthest = farthest;
            f.steps = steps < 8 ? 8 : steps > 160 ? 160 : steps;
        }

        u32 jointId(const EntityRef* e) { return e && e->world ? e->id : 0; }
        bool spaceJoin(const EntityRef* a, const EntityRef* b, const Vec3& at, float swing) { return jointId(a) && space().pin(a->id, jointId(b), at, swing * 0.0174533f); }
        bool spaceHinge(const EntityRef* a, const EntityRef* b, const Vec3& at, const Vec3& axis, float low, float high)
        {
            return jointId(a) && space().hinge(a->id, jointId(b), at, axis, low * 0.0174533f, high * 0.0174533f);
        }
        bool spaceSphereCast(const Vec3& from, const Vec3& to, float radius, Vec3& at, Vec3& normal, u32 groups, const EntityRef* except)
        {
            u32 id = 0;
            return space().sweep(from, to, radius, groups, except ? except->id : 0, id, at, normal);
        }
        EntityRef* spaceSpherePick(const Vec3& from, const Vec3& to, float radius, Vec3& at, u32 groups, const EntityRef* except)
        {
            u32 id = 0;
            Vec3 normal;
            space().sweep(from, to, radius, groups, except ? except->id : 0, id, at, normal);
            return services().world->ref(id);
        }
        bool spaceRope(const EntityRef* a, const EntityRef* b, const Vec3& atA, const Vec3& atB, float length) { return jointId(a) && space().rope(a->id, jointId(b), atA, atB, length); }
        bool spaceSpring(const EntityRef* a, const EntityRef* b, const Vec3& atA, const Vec3& atB, float stiffness, float damping, float length)
        {
            return jointId(a) && space().spring(a->id, jointId(b), atA, atB, stiffness, damping, length);
        }
        void spaceUnjoin(const EntityRef* e) { if (jointId(e)) space().unjoin(e->id); }
        u32 spaceJoints() { return space().joints(); }

        bool spaceRaycast(const Vec3& from, const Vec3& to, Vec3& hit, Vec3& normal, u32 groups, const EntityRef* except)
        {
            u32 id = 0;
            return space().raycast(from, to, groups, except ? except->id : 0, id, hit, normal);
        }
        EntityRef* spacePick(const Vec3& from, const Vec3& to, Vec3& hit, u32 groups, const EntityRef* except)
        {
            u32 id = 0;
            Vec3 normal;
            space().raycast(from, to, groups, except ? except->id : 0, id, hit, normal);
            return services().world->ref(id);
        }
        CScriptArray* spaceWithin(const Vec3& at, float radius, u32 groups)
        {
            CScriptArray* list = CScriptArray::Create(services().entityArray);
            World& w = *services().world;
            w.space().within(at, radius, groups, [&](u32 id)
            {
                EntityRef* e = w.ref(id);
                list->InsertLast(&e);  // adds its own
                e->release();
            });
            return list;
        }
        bool spaceToScreen(const Vec3& place, Vec2& screen) { return space().toScreen(place, screen); }
        Vec3 spaceRay(const Vec2& screen) { return space().rayThrough(screen); }
        Vec3 spaceEye() { return space().cameraPlace(); }
        void spaceOrthographic(float height) { space().setOrthographic(height); }
        float spaceGetOrthographic() { return space().orthographic(); }
        void spaceRoll(float degrees) { space().setRoll(degrees); }
        float spaceGetRoll() { return space().roll(); }
        Vec3 spaceCameraUp() { return space().cameraUp(); }
        void spaceSetCameraUp(const Vec3& up) { space().setCameraUp(up); }
        Vec3 spaceRayStart(const Vec2& screen) { return space().rayStart(screen); }
        u32 spaceDrawn() { return space().stats().drawn; }
        u32 spaceHidden() { return space().stats().hidden; }
        u32 spaceDrawnAt(u32 level) { return level < 3 ? space().stats().details[level] : 0; }
        u32 spaceContacts() { return space().stats().contacts; }
        u32 spaceTriangles() { return services().device->stats().triangles; }
        Vec3 lerpVec3(const Vec3& a, const Vec3& b, float t) { return a + (b - a) * t; }
    }

    void bindSpaceTypes(Binder& b)
    {
        b.refType("Model", 0, "A 3D model. Loaded once and shared by everyone who asks for it.");
        b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(ModelRef, addRef));
        b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(ModelRef, release));
        b.method("bool get_failed() const property", NX_METHOD(ModelRef, failed), "Whether the file could not be loaded.");
        b.method("bool get_ready() const property", NX_METHOD(ModelRef, ready), "Whether it has arrived. Until then it draws as nothing.");
        b.method("float get_radius() const property", NX_OBJ_LAST(modelRadius), "Of a ball around it.");
        b.method("Vec3 get_low() const property", NX_OBJ_LAST(modelLow), "The least corner of a box around it.");
        b.method("Vec3 get_high() const property", NX_OBJ_LAST(modelHigh), "The greatest.");
        b.method("uint get_triangles() const property", NX_OBJ_LAST(modelTriangles), "How many it has, close up.");
        b.method("uint get_animations() const property", NX_OBJ_LAST(modelAnimations), "How many it has.");
        b.method("string animation(uint index) const", NX_OBJ_LAST(modelAnimation), "The name of one.");
        b.method("float animationLength(const string &in name) const", NX_OBJ_LAST(modelAnimationLength), "How many seconds one lasts; 0 if it isn't there.");
        b.method("uint borrow(const Model@+ from, const string &in only = \"\", const string &in prefix = \"\", const array<string>@+ pairs = null)", NX_OBJ_LAST(modelBorrow), "Takes another model's animations, or the one called `only`, fitted to its own bones: retargeting. Bones are matched by name, the same or the same part of a body (\"mixamorig:LeftForeArm\" is \"forearm.L\"), and each turns as much as its match does from how it stands at rest, so both should rest the same way, in a T or an A. Steps are scaled by how high the hips are. `pairs` say which of its bones some of ours are, as \"ours=theirs\", before the rest are matched. Each is added as prefix and its name, for all who use this model. How many were added; 0 if too few bones match.");
        b.method("uint get_bones() const property", NX_OBJ_LAST(modelBones), "How many bones it bends by, which things can be attached to.");
        b.method("string bone(uint index) const", NX_OBJ_LAST(modelBone), "The name of one, such as \"hand.r\".");

        b.enumType("Solid", "Shapes that are always there, 1 metre across.");
        b.enumValue("SolidNone", static_cast<int>(Solid::None), "Nothing.");
        b.enumValue("SolidBox", static_cast<int>(Solid::Box), "A cube.");
        b.enumValue("SolidSphere", static_cast<int>(Solid::Sphere), "A ball.");
        b.enumValue("SolidCylinder", static_cast<int>(Solid::Cylinder), "Upright.");
        b.enumValue("SolidCone", static_cast<int>(Solid::Cone), "Point up.");
        b.enumValue("SolidTorus", static_cast<int>(Solid::Torus), "A ring, lying flat.");
        b.enumValue("SolidCapsule", static_cast<int>(Solid::Capsule), "A round-ended cylinder, 2 metres tall.");
        b.enumValue("SolidPlane", static_cast<int>(Solid::Plane), "Flat, facing up.");

        b.refType("Effect", 0, "A shader of your own: over the whole picture, on a thing in space, or on what the canvas draws. See the guide.");
        b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(EffectUse, addRef));
        b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(EffectUse, release));
        b.method("bool get_failed() const property", NX_METHOD(EffectUse, failed), "Whether it could not be loaded, or has a mistake in it, which is in the log.");
        b.method("bool get_ready() const property", NX_METHOD(EffectUse, ready), "Whether it has arrived.");
        b.method("bool get_works() const property", NX_METHOD(EffectUse, works), "Whether this GPU can do it. The original Xbox can't.");
        b.method("void set(uint index, float value)", NX_METHOD(EffectUse, set), "Changes one of its 32 values: 0 to 3 are values[0].x to values[0].w, and so on to values[7].w.");
        b.method("void set(uint index, const Vec3 &in value)", NX_OBJ_LAST(effectSetVec3), "Three of them from index: from a multiple of 4, a float4's xyz.");
        b.method("void set(uint index, const Color &in value)", NX_OBJ_LAST(effectSetColor), "Four of them from index: r, g, b and a.");
        b.method("void set(uint index, const Quat &in turn)", NX_OBJ_LAST(effectSetTurn), "A turn, as three float4s from index (a multiple of 4): the xyz of each is where it takes x, y and z. A camera's orientation turns a ray as d.x * values[n].xyz + d.y * values[n + 1].xyz + d.z * values[n + 2].xyz.");
        b.method("void texture(uint which, Texture@+ picture)", NX_OBJ_LAST(effectTexture), "One of two pictures more for it to read, 1 or 2, as extra1(uv) and extra2(uv) do, repeated: a noise, a palette, a map of flow, a picture drawn into. null for none, which reads white.");

        b.refType("Mesh", 0, "Triangles made by a script. Shared by every entity that shows it.");
        b.behaviour(asBEHAVE_FACTORY, "Mesh@ f()", NX_FN(makeMesh));
        b.behaviour(asBEHAVE_ADDREF, "void f()", NX_METHOD(CustomMesh, addRef));
        b.behaviour(asBEHAVE_RELEASE, "void f()", NX_METHOD(CustomMesh, release));
        b.method("uint get_vertices() const property", NX_OBJ_LAST(meshVertices), "How many there are so far.");
        b.method("uint get_triangles() const property", NX_OBJ_LAST(meshTriangles), "How many there are so far.");
        b.method("uint vertex(const Vec3 &in place, const Vec3 &in normal, const Color &in color = White, float u = 0, float v = 0)", NX_OBJ_LAST(meshAdd), "Adds one and returns its number.");
        b.method("void triangle(uint a, uint b, uint c)", NX_OBJ_LAST(meshTriangle), "Joins three vertices, counter-clockwise seen from the front.");
        b.method("Vec3 place(uint vertex) const", NX_OBJ_LAST(meshPlace), "Where one is.");
        b.method("Vec3 normal(uint vertex) const", NX_OBJ_LAST(meshNormal), "Which way one faces.");
        b.method("Color color(uint vertex) const", NX_OBJ_LAST(meshColor), "One's colour.");
        b.method("void setPlace(uint vertex, const Vec3 &in place)", NX_OBJ_LAST(meshSetPlace), "Moves one, where it is: a wave, a flag or a dent each frame, with no new mesh made. smooth() afterwards faces them again.");
        b.method("void setNormal(uint vertex, const Vec3 &in normal)", NX_OBJ_LAST(meshSetNormal), "Faces one another way.");
        b.method("void setColor(uint vertex, const Color &in color)", NX_OBJ_LAST(meshSetColor), "Colours one.");
        b.method("void setUv(uint vertex, float u, float v)", NX_OBJ_LAST(meshSetUv), "Where on its picture one is.");
        b.method("void quad(const Vec3 &in a, const Vec3 &in b, const Vec3 &in c, const Vec3 &in d, const Color &in color = White)", NX_OBJ_LAST(meshQuad), "Four corners, counter-clockwise seen from the front.");
        b.method("void box(const Vec3 &in middle, const Vec3 &in size, const Color &in color = White)", NX_OBJ_LAST(meshBox), "Adds a box.");
        b.method("void sphere(const Vec3 &in middle, float radius, const Color &in color = White, uint around = 16)", NX_OBJ_LAST(meshSphere), "Adds a ball.");
        b.method("void cylinder(const Vec3 &in bottom, float height, float bottomRadius, float topRadius, const Color &in color = White, uint around = 12)", NX_OBJ_LAST(meshCylinder), "Adds a cylinder; a radius of 0 makes a cone.");
        b.method("void torus(float ring, float tube, const Color &in color = White, uint around = 20)", NX_OBJ_LAST(meshTorus), "Adds a ring, lying flat.");
        b.method("void plane(float width, float depth, uint squares = 1, const Color &in color = White)", NX_OBJ_LAST(meshPlane), "Adds a flat sheet facing up.");
        b.method("void move(uint firstVertex, const Vec3 &in place, const Vec3 &in angles = Vec3(), const Vec3 &in size = Vec3(1, 1, 1))", NX_OBJ_LAST(meshMove), "Moves everything from a vertex on: resized, then turned, then moved.");
        b.method("void smooth()", NX_OBJ_LAST(meshSmooth), "Works out the normals from the triangles.");
        b.method("void clear()", NX_OBJ_LAST(meshClear), "Takes everything out.");
        b.method("bool boxCell(const Vec3 &in half, const array<Vec3>@+ seeds, uint which, const Color &in outside, const Color &in inside, float gap, Vec3 &out middle, float &out volume)", NX_OBJ_LAST(meshBoxCell), "Adds one piece of a box broken around points: what of the box (half so big each way about its middle) is nearer seeds[which] than any other seed, flat-faced, the box's outside one colour and the broken faces another, shrunk toward its own middle by gap metres. It is added about that middle, which is given back with how big it is in cubic metres, as engine:fracture.as's shatter() uses it. False if nothing of the box is nearest that seed.");
    }

    void bindSpace(Binder& b)
    {
        b.reopen("Entity");
        b.method("Vec3 get_place() const property", NX_OBJ_LAST(getPlace), "In space: where it is, from its parent if it has one.");
        b.method("void set_place(const Vec3 &in) property", NX_OBJ_LAST(setPlace), "Moves it.");
        b.method("Vec3 get_worldPlace() const property", NX_OBJ_LAST(getWorldPlace), "Where it is in space, whatever its parents.");
        b.method("Vec3 toSpace(const Vec3 &in place) const", NX_OBJ_LAST(entityOutward), "Where a place of its own is in space, as it is turned and sized: its hand, or the end of its gun.");
        b.method("Vec3 get_angles() const property", NX_OBJ_LAST(getAngles), "Degrees it is tipped, turned and rolled: about x, y and z.");
        b.method("void set_angles(const Vec3 &in) property", NX_OBJ_LAST(setAngles), "Turns it.");
        b.method("Quat get_orientation() const property", NX_OBJ_LAST(getOrientation), "How it is turned, as a Quat: to turn it smoothly with slerp, or put turns together.");
        b.method("void set_orientation(const Quat &in) property", NX_OBJ_LAST(setOrientation), "Turns it so.");
        b.method("Vec3 get_size() const property", NX_OBJ_LAST(getSize), "Its size along each axis; 1 is normal.");
        b.method("void set_size(const Vec3 &in) property", NX_OBJ_LAST(setSize), "Resizes it.");
        b.method("Vec3 get_forward() const property", NX_OBJ_LAST(getForward), "Which way it faces: z, turned as it is.");
        b.method("void face(const Vec3 &in direction, float part = 1)", NX_OBJ_LAST(entityFace), "Turns it, staying upright, some or all of the way to face along a direction.");
        b.method("void turn(const Vec3 &in about, float degrees)", NX_OBJ_LAST(entityTurn), "Turns it about an axis.");
        b.method("void model(Model@+ model)", NX_OBJ_LAST(entityModel), "Looks like a model.");
        b.method("void mesh(Mesh@+ mesh, const Color &in color = White)", NX_OBJ_LAST(entityMesh), "Looks like a mesh made by a script.");
        b.method("void shape(Solid solid, const Color &in color = White)", NX_OBJ_LAST(entitySolid), "Looks like a simple shape.");
        b.method("void glow(float size, const Color &in color)", NX_OBJ_LAST(entityGlow), "Looks like a soft ball of light. `light` is what lights other things.");
        b.method("void skin(Texture@+ texture, bool repeat = false)", NX_OBJ_LAST(entitySkin), "Puts an image on it, instead of any of the model's own.");
        b.method("void tessellate(float most, Texture@+ heights = null, float depth = 0.05, float round = 0, float near = 2, float far = 30)", NX_OBJ_LAST(entityTessellate),
                 "Cuts each of its triangles into more as it is drawn, where `Space::tessellates`: each edge into up to `most` pieces (up to 64) nearer than `near` metres, fewer further off and none from `far`. `round` (0 to 1) bulges them between its corners' directions, so a few flat faces look round; `heights`' red pushes them out along those directions, from where they are made out to `depth` metres at white, and turns them as it slopes: cobbles, bark, a rock's cracks. 0 most for none. Elsewhere it is drawn as it is.");
        b.method("float get_tessellation() const property", NX_OBJ_LAST(getTessellation), "The most pieces an edge is cut into; 0 for none.");
        b.method("void effect(Effect@+ effect)", NX_OBJ_LAST(entityEffect), "Colours it, and may move its corners, with a shader of your own; null for none. Where there are no shaders it stays as it is.");
        b.method("bool get_impostor() const property", NX_OBJ_LAST(getImpostor), "Whether, further away than `Space::impostors`, it is drawn as a picture of itself.");
        b.method("void set_impostor(bool) property", NX_OBJ_LAST(setImpostor), "Further away than `Space::impostors`, drawn as a picture of itself, made from its model: for trees and the like, of which there are many.");
        b.method("void sprite(Texture@+ sheet, uint angles = 1, uint frames = 1)", NX_OBJ_LAST(entitySprite), "Looks like a picture that stands upright and turns to face the camera, as big as its size. Across the sheet, how it looks from each side: the first from in front, then going round to its left; down it, the frames. null for none.");
        b.method("uint get_spriteFrame() const property", NX_OBJ_LAST(getSpriteFrame), "Which row of its sprite sheet it shows.");
        b.method("void set_spriteFrame(uint) property", NX_OBJ_LAST(setSpriteFrame), "Which row of its sprite sheet it shows, from 0.");
        b.method("float get_sway() const property", NX_OBJ_LAST(getSway), "How far the wind leans it: for each metre of height, at the strongest gust. 0.03 suits a tree, 0.1 grass.");
        b.method("void set_sway(float) property", NX_OBJ_LAST(setSway), "How far the wind leans it: for each metre of height, at the strongest gust. 0.03 suits a tree, 0.1 grass.");
        b.method("float get_shine() const property", NX_OBJ_LAST(getShine), "How much it shows a highlight from the sun.");
        b.method("void set_shine(float) property", NX_OBJ_LAST(setShine), "How much it shows a highlight from the sun, 0 to 1.");
        b.method("void material(float metal, float rough)", NX_OBJ_LAST(entityMaterial), "Lit physically, as a model's parts are: how much of a metal it is, and how rough, each 0 to 1. Smooth and metal, it shows what is around it: the sky, and with Space::rayTracing, what is really there.");
        b.method("int addCopy(const Vec3 &in place, const Quat &in turn = Quat(), const Vec3 &in size = Vec3(1, 1, 1), const Color &in tint = White)", NX_OBJ_LAST(entityAddCopy),
                 "Shows its look again, placed, turned and sized from where it is, tinted: once it has a copy, it is drawn at each of its copies instead of once, many at once where the GPU can. Rocks, trees, crowds, debris: thousands, each cheaper than an entity of its own, all moving with it. Up to 65536; which one this is.");
        b.method("void setCopy(uint index, const Vec3 &in place, const Quat &in turn = Quat(), const Vec3 &in size = Vec3(1, 1, 1), const Color &in tint = White)", NX_OBJ_LAST(entitySetCopy), "Moves, turns, sizes or tints one of its copies.");
        b.method("void clearCopies()", NX_OBJ_LAST(entityClearCopies), "Takes away its copies: it is drawn once again, where it is.");
        b.method("uint get_copies() const property", NX_OBJ_LAST(entityCopyCount), "How many copies of it there are.");
        b.method("float get_glowing() const property", NX_OBJ_LAST(getGlowing), "How bright it is by itself.");
        b.method("void set_glowing(float) property", NX_OBJ_LAST(setGlowing), "1 is as bright as its colour, even in the dark.");
        b.method("bool get_twoSided() const property", NX_OBJ_LAST(getTwoSided), "Whether the backs of its triangles are drawn.");
        b.method("void set_twoSided(bool) property", NX_OBJ_LAST(setTwoSided), "Draws the backs of its triangles too.");
        b.method("bool get_shadow() const property", NX_OBJ_LAST(getShadow), "Whether it casts one.");
        b.method("void set_shadow(bool) property", NX_OBJ_LAST(setShadow), "Whether it casts one.");
        b.method("uint get_detail() const property", NX_OBJ_LAST(getDetail), "The level it was last drawn at: 0 is all of it, 2 the least.");
        b.method("void spotlight(const Color &in color, float range, float angle = 45, float softness = 0.3, bool shadows = false)", NX_OBJ_LAST(entitySpotlight),
                 "Lights what is ahead of it, the way it faces, in a cone so many degrees across, softening over so much of that from its edge (0 sharp, 1 all the way): a torch, a stage light, a car's lamps. In space; `light` lights all round. With shadows, the nearest such that is seen casts them, on Windows, Linux and macOS.");
        b.method("void panelLight(const Color &in color, float width, float height, float range = 5)", NX_OBJ_LAST(entityPanelLight),
                 "Makes it a panel of light, so many metres across it and up it, shining the way it faces and lighting what is within range metres in front: what is lit physically sees all of it, softly lit and with a highlight as wide as the panel, as from a softbox or a window; elsewhere it is a spotlight of half all round. Its colour is how bright it is a metre away. No shadows. light or spotlight make it a light of those kinds again.");
        b.method("void light(const Color &in color, float range, bool shadows = false)", NX_OBJ_LAST(entityLight), "Lights what is near it: in space, what is within so many metres, all round, and with shadows the nearest such that is seen casts them, as six faces of a cube, on Windows, UWP, Linux and macOS; on the plane, so many units round it, fading to nothing, with shadows behind solid tiles and occluders, while Scene::ambient isn't white. A range of 0 puts out a light on the plane.");
        b.method("bool attach(Entity@+ parent, const string &in bone)", NX_OBJ_LAST(entityAttachBone), "Moves with one of the parent's model's bones, by name, as a hand holds a sword or a head wears a hat: its place, turn and size are then from that bone, and it follows every animation. False if either isn't in space.");
        b.method("uint get_bones() const property", NX_OBJ_LAST(entityBones), "How many bones its model has, once it has come.");
        b.method("string bone(uint index) const", NX_OBJ_LAST(entityBone), "The name of one.");
        b.method("uint get_morphs() const property", NX_OBJ_LAST(entityMorphs), "How many morph targets (blend shapes) its model has, by name, once it has come.");
        b.method("string morphName(uint index) const", NX_OBJ_LAST(entityMorphName), "The name of one, such as \"jawOpen\".");
        b.method("bool morph(const string &in name, float weight)", NX_OBJ_LAST(entityMorph), "Holds a morph target at a weight, 0 its rest and 1 all of the shape (more or less is allowed), over whatever its animations do to it, until `unmorph`. False if it isn't there, or the model hasn't arrived.");
        b.method("float morph(const string &in name) const", NX_OBJ_LAST(entityMorphWeight), "A morph target's weight now, from its animations or as held; 0 if it isn't there.");
        b.method("void unmorph(const string &in name)", NX_OBJ_LAST(entityUnmorph), "Lets a held morph target go back to what its animations do.");
        b.method("void unmorph()", NX_OBJ_LAST(entityUnmorphAll), "Lets every held morph target go.");
        b.method("bool animate(const string &in name, bool loop = true, float change = 0.25)", NX_OBJ_LAST(entityAnimate), "Plays one of its model's animations, changing to it over some seconds. Asking again for what is playing does nothing. False if it isn't there, or hasn't arrived.");
        b.method("bool get_animated() const property", NX_OBJ_LAST(getAnimated), "Whether an animation that doesn't loop has finished.");
        b.method("float get_animationSpeed() const property", NX_OBJ_LAST(getAnimationSpeed), "How fast its animation plays.");
        b.method("void set_animationSpeed(float) property", NX_OBJ_LAST(setAnimationSpeed), "1 is normal.");
        b.method("float get_animationPhase() const property", NX_OBJ_LAST(getAnimationPhase), "How far through its animation it is, 0 to 1: of a blend, how far through its steps. For things to happen at a point of it, a foot coming down.");
        b.method("void set_animationPhase(float) property", NX_OBJ_LAST(setAnimationPhase), "Goes to a point of its animation, 0 to 1, or of a blend's steps, at once, as animationTime does: to scrub through either with animationSpeed 0.");
        b.method("float get_animationTime() const property", NX_OBJ_LAST(getAnimationTime), "How many seconds into its animation it is; 0 if none plays, or a blend does.");
        b.method("void set_animationTime(float) property", NX_OBJ_LAST(setAnimationTime), "Goes to a moment of its animation, at once: wrapped round if it loops, else kept within it. With animationSpeed 0 it stays there, to scrub through one or pose it.");
        b.method("float get_animationLength() const property", NX_OBJ_LAST(getAnimationLength), "How many seconds its animation lasts; 0 if none plays, or a blend does.");
        b.method("bool animateBlend(array<string>@+ names, array<float>@+ at, float change = 0.25)", NX_OBJ_LAST(entityBlend), "Plays several of its model's animations at once, mixed by `blendBy`: each is at a point along a line, as idle at 0, walk at 1.5 and run at 4 for its speed, and between two points it is some of each, their steps kept together. Changes to it over some seconds; asking again with the same animations only changes the points, and with others changes from the blend there was. Up to 8. False if any isn't there, or the model hasn't arrived.");
        b.method("bool animateBlend(array<string>@+ names, array<Vec2>@+ at, float change = 0.25)", NX_OBJ_LAST(entityBlendPlane), "The same with each at a point on a plane, mixed by where `blendAt` is among them: a blend space of speed sideways and ahead, say, as idle at (0, 0), walk at (0, 1.5), run at (0, 4), stepping left at (-1.5, 0) and right at (1.5, 0). At a point it is all that one; between, each by how far it is toward it from each of the others. Changing to other animations, or from a line to a plane, changes over some seconds from the blend there was. Up to 8.");
        b.method("Vec2 get_blendAt() const property", NX_OBJ_LAST(getBlendAt), "Where among the points of a plane's `animateBlend` it is.");
        b.method("void set_blendAt(const Vec2 &in) property", NX_OBJ_LAST(setBlendAt), "Where among the points of a plane's `animateBlend` it is: its speed sideways and ahead, say.");
        b.method("float get_blendBy() const property", NX_OBJ_LAST(getBlendBy), "Where along the line of `animateBlend` it is.");
        b.method("void set_blendBy(float) property", NX_OBJ_LAST(setBlendBy), "Where along the line of `animateBlend` it is: its speed, say.");
        b.method("bool animateLayer(const string &in name, const string &in bone, bool loop = true, float change = 0.25)", NX_OBJ_LAST(entityAnimateLayer), "Plays an animation over one bone and those that hang from it, on top of the rest, as waving while walking: \"chest\" for the top half. Comes in over some seconds. Asking again for what is playing does nothing. False if either isn't there.");
        b.method("void stopLayer(float change = 0.25)", NX_OBJ_LAST(entityStopLayer), "Lets the layer go over some seconds.");
        b.method("bool get_layerPlayed() const property", NX_OBJ_LAST(getLayerPlayed), "Whether there is no layer, or one that doesn't loop has finished, or it is going.");
        b.method("bool get_rootMotion() const property", NX_OBJ_LAST(getRootMotion), "Whether its animations move it.");
        b.method("void set_rootMotion(bool) property", NX_OBJ_LAST(setRootMotion), "Where its animations carry the model's highest bone along the ground, the whole thing goes instead, so its feet don't slide: a walker so moved still stops at walls.");
        b.method("bool lookAt(const string &in bone, const Vec3 &in place, float amount = 1)", NX_OBJ_LAST(entityLookAt), "Turns a bone of its model, as a head, toward a place, up to 75 degrees, over whatever its animation does; amount is how much. It turns there smoothly, and can be asked every update as the place moves. False if the bone isn't there.");
        b.method("void lookAway()", NX_OBJ_LAST(entityLookAway), "Turns the bone back to what its animation does.");
        b.method("bool reach(const string &in bone, const Vec3 &in place, float amount = 1)", NX_OBJ_LAST(entityReach), "Bends a bone and the one above it, over whatever the animation does, so that the bone's end touches a place: \"hand.r\" on a lever, \"foot.l\" on a step. Its end is where the bone below it starts, or as far again as it is from the one above. Up to four at once; amount 0 lets one go, smoothly, and it can be asked every update as the place moves. False if the bone isn't there.");
        b.method("bool ragdoll(bool limp, const Vec3 &in push = Vec3(), float change = 0.6f)", NX_OBJ_LAST(entityRagdoll), "Goes limp: a body for each bone of its model that moves some of its skin, pinned where the bones meet and swinging only so far, falls as it is pushed, sent off at a speed as well as how it was moving; its own collider isn't there meanwhile, and what hits a body hits it. `push` on it then pushes the body nearest the place. false gets it up again, into whatever it plays, over some seconds. False if its model doesn't bend.");
        b.method("bool get_ragdolled() const property", NX_OBJ_LAST(getRagdolled), "Whether it is limp.");
        b.method("bool cloth(uint columns, uint rows, float width, float height, const string &in pins = \"top\", float weight = 0.3f)", NX_OBJ_LAST(entityCloth), "Makes it a sheet of cloth, so many metres wide and high, of columns by rows of points (2 to 64 each way): hanging down from where it is across its own x, facing its +z, it falls, blows in the wind, drapes over what has a collider and the land, and pushes what moves a little. pins holds its top edge, its left edge (a flag), its top corners, or none of it; moving the entity moves what is pinned to it. weight is kilograms a square metre: 0.3 a curtain, 0.1 silk, 1 a heavy canvas. Its texture and color work as a mesh's. False if there is no room.");
        b.method("bool pinCloth(uint column, uint row, Entity@ to = null)", NX_OBJ_LAST(entityPinCloth), "Holds one of its points where it is now, moving with another entity (a hand, a pole, a cart) or, with null, with the cloth's own entity. False if it isn't cloth or there is no such point.");
        b.method("bool unpinCloth(uint column, uint row)", NX_OBJ_LAST(entityUnpinCloth), "Lets one of its points go: it falls with the rest.");
        b.method("bool get_isCloth() const property", NX_OBJ_LAST(getIsCloth), "Whether it is cloth.");
        b.method("bool softBody(const string &in shape = \"ball\", const Vec3 &in size = Vec3(1, 1, 1), float mass = 1, float stiffness = 0.5f, float pressure = 1, uint detail = 6)", NX_OBJ_LAST(entitySoftBody), "Makes it soft: a ball or a box so many metres across each way, of mass kilograms, its skin points held together by springs and filled as a balloon is. It falls, bounces, wobbles and settles, kept out of what has a collider, the land and other soft things, pushing what moves. stiffness is 0 to 1: 0.1 a water balloon, 0.4 a jelly, 0.9 a rubber ball. pressure is how full it is kept, 1 as it was made; more blows it up. detail is squares along each edge, 2 to 12. It moves and turns its entity as it goes, and moving the entity moves it. Its texture and color work as a mesh's. False if there is no room.");
        b.method("bool softPush(const Vec3 &in motion)", NX_OBJ_LAST(entitySoftPush), "Adds to how all of a soft body moves, metres a second: a jump, a throw. False if it isn't soft.");
        b.method("bool softPoke(const Vec3 &in place, const Vec3 &in motion, float reach = 0.3f)", NX_OBJ_LAST(entitySoftPoke), "Adds to how the soft body's skin moves near a place, metres a second, less further out to reach: a finger, a blow. False if it isn't soft.");
        b.method("bool get_isSoft() const property", NX_OBJ_LAST(getIsSoft), "Whether it is a soft body, in space or on the plane.");

        b.method("Vec3 get_motion() const property", NX_OBJ_LAST(getMotion), "Metres a second.");
        b.method("void set_motion(const Vec3 &in) property", NX_OBJ_LAST(setMotion), "Sets it going.");
        b.method("Vec3 get_turning() const property", NX_OBJ_LAST(getTurning), "Degrees a second about each axis.");
        b.method("void set_turning(const Vec3 &in) property", NX_OBJ_LAST(setTurning), "Sets it turning.");
        b.method("bool get_walker() const property", NX_OBJ_LAST(getWalker), "Whether it is one.");
        b.method("void set_walker(bool) property", NX_OBJ_LAST(setWalker), "Makes it a character: it stays upright, slides along walls, climbs steps and pushes what has mass. It needs a capsule, and feels gravity.");
        b.method("Vec3 get_groundNormal() const property", NX_OBJ_LAST(getGroundNormal), "Of a walker: which way the ground under it faces.");
        b.method("void emit(const string &in particles, float rate)", NX_OBJ_LAST(entityEmit), "Gives off so many particles a second, upwards from it as it is turned. The styles are read by Scene::load.");
        b.method("void push(const Vec3 &in impulse)", NX_OBJ_LAST(entityPush), "Pushes it at its middle.");
        b.method("void push(const Vec3 &in impulse, const Vec3 &in at)", NX_OBJ_LAST(entityPushAt), "Pushes it at a place, which may turn it.");
        b.method("void sphere(float radius, uint group = 0, uint hits = 0)", NX_OBJ_LAST(entitySphere), "Gives it a round collider. mass, wall, friction, bounce, gravity, drag, hits and touching are as on the plane.");
        b.method("void cube(const Vec3 &in size, uint group = 0, uint hits = 0)", NX_OBJ_LAST(entityCube), "The same with a box, which turns with it.");
        b.method("void capsule(float radius, float height, uint group = 0, uint hits = 0)", NX_OBJ_LAST(entityCapsule), "The same with an upright cylinder with round ends, included in its height.");
        b.method("void exact(uint group = 0, uint hits = 0)", NX_OBJ_LAST(entityExact), "The same with every triangle of its model, from both sides, so that what has an inside can be gone into. For walls: what moves is a box instead, as is a model with bones.");
        b.method("void convex(uint points = 24, uint pieces = 8, uint group = 0, uint hits = 0, bool follow = false)", NX_OBJ_LAST(entityConvex), "The same with a convex shape round its model, mesh or solid, with no more than points corners (4 to 64), made once and kept. With pieces above 1, what bends inward (a bowl, an arch, a torus) is split into up to that many, each convex, so things go into it. It moves as well as stands: what is round tumbles, what is flat rests flat. A mesh's shape is made again when the mesh is; with follow, also each time its vertices move, which costs every step they do: for a mesh that changes shape now and then, not a wave or a flag.");
        b.method("Vec3 get_colliderAt() const property", NX_OBJ_LAST(getColliderAt), "Where its collider is, from its place.");
        b.method("void set_colliderAt(const Vec3 &in) property", NX_OBJ_LAST(setColliderAt), "Moves its collider from its place: up by half its height, for something whose place is at its feet.");

        b.method("bool get_streamed() const property", NX_OBJ_LAST(getStreamed), "Whether it goes with its region.");
        b.method("void set_streamed(bool) property", NX_OBJ_LAST(setStreamed), "Destroys it when the region of endless land that it is in goes.");

        b.enumType("FieldShape", "Shapes that can melt into each other.");
        b.enumValue("FieldSphere", static_cast<int>(gpu::FieldKind::Sphere), "size.x is its radius.");
        b.enumValue("FieldBox", static_cast<int>(gpu::FieldKind::Box), "size is half of it, along each axis.");
        b.enumValue("FieldTorus", static_cast<int>(gpu::FieldKind::Torus), "size.x is the radius of the ring, size.y of the tube.");
        b.enumValue("FieldCapsule", static_cast<int>(gpu::FieldKind::Capsule), "size.x is its radius, size.y half the height of its straight part.");
        b.enumValue("FieldPlane", static_cast<int>(gpu::FieldKind::Plane), "Everything below a height.");
        b.enumValue("FieldCylinder", static_cast<int>(gpu::FieldKind::Cylinder), "size.x is its radius, size.y half its height.");
        b.enumType("FieldJoin", "What a shape does to those before it.");
        b.enumValue("JoinAdd", static_cast<int>(gpu::FieldOperation::Join), "Is joined to them.");
        b.enumValue("JoinCut", static_cast<int>(gpu::FieldOperation::Cut), "Is cut out of them.");
        b.enumValue("JoinKeep", static_cast<int>(gpu::FieldOperation::Keep), "Keeps only what is in both.");

        b.funcdef("void LandRegion(float x, float z, float spacing, uint across, array<float>@ heights, array<Color>@ colors)", "Fills a region of land the game works out itself: `across` by `across` corners from `x`, `z`, `spacing` metres apart, row by row, into `heights`; and into `colors` too, to colour them itself.");

        b.section("Space", "The scene in three dimensions: x right, y up, z towards you, in metres. Entities are spawned into it, and it is stepped with the rest of the scene.");
        b.names("Space");
        b.function("Entity@ spawn(const Vec3 &in place)", NX_FN(spaceSpawn), "A new, empty entity in space.");
        b.function("void draw(Canvas@ canvas)", NX_FN(spaceDraw), "Draws everything, from the camera. Call it from draw(), after design(); what is drawn on the canvas after it is in front.");
        b.function("void draw(Canvas@ canvas, float x, float y, float w, float h)", NX_FN(spaceDrawIn), "The same in part of the screen. Move the camera and draw again for a split screen.");
        b.function("void camera(const Vec3 &in from, const Vec3 &in to, float angle = 60)", NX_FN(spaceCamera), "Where it is, what it looks at, and the degrees it sees from top to bottom.");
        b.function("void sun(const Vec3 &in direction, const Color &in color)", NX_FN(spaceSun), "Light from far away; the direction is towards it.");
        b.function("void ambient(const Color &in sky, const Color &in ground)", NX_FN(spaceAmbient), "Light from everywhere: on what faces up, and on what faces down.");
        b.function("void sky(const Color &in top, const Color &in horizon)", NX_FN(spaceSky), "Draws a sky, with the sun in it. Without one, what is on the canvas already is behind.");
        b.function("void occlusion(float strength = 1, float radius = 0.6)", NX_FN(spaceOcclusion), "Darkens corners, creases and what is under things, as light reaches them less: ambient occlusion, from how far away each pixel is, within so many metres. 0 for none. Where `depthEffects`.");
        b.function("void reflections(float strength = 0.6, float sky = 0)", NX_FN(spaceReflections), "Shows what is around in what faces up, wet floors and still water, where it is on the screen: screen-space reflections. 0 for none. sky, 0 to 1, shows the sky's colours where what would be reflected isn't on the screen. Where `depthEffects`.");
        b.function("void puddles(float cover, float size = 3, float rain = 0)", NX_FN(spacePuddles), "With reflections: what faces up is wet, darker and reflecting a little, with puddles lying over cover of it (0 to 1; 0, the default, reflects all of it alike), about size metres across, that reflect as mirrors; rain, 0 to 1, rings spreading on them as drops fall.");
        b.function("void focus(float distance, float depth = 1, float blur = 10, float falloff = 6, float bokeh = 1)", NX_FN(spaceFocus), "Depth of field: sharp at so many metres and depth either side, blurred further from it, most so falloff metres on, by blur pixels across (at 720 high); the brightest spread into round bokeh, by bokeh. A distance of 0 for none. Where `depthEffects`.");
        b.function("void skinScatter(float strength = 1, float width = 0.004f)", NX_FN(spaceSkinScatter), "Light spread under skin: on what is lit as skin, its light blurred a little across it, red furthest, as far as width metres on the skin, so its shadows' edges glow and it looks soft rather than painted. Strength 0 to 1, 0 for none. Where `depthEffects`; not into pictures.");
        b.function("void autoExposure(float brightness = 0.4, float range = 2.5, float speed = 2)", NX_FN(spaceExposure), "Makes the view brighter or darker, gradually, toward an average brightness (0 to 1), by as much as range times either way, as eyes adjust going in and out of the dark. 0 for none. Where `depthEffects`.");
        b.function("bool get_manyLights() property", NX_FN(spaceManyLights), "Whether a view may have many lights.");
        b.function("void set_manyLights(bool) property", NX_FN(spaceSetManyLights), "Many lights: up to 128 in a view, each part of the picture lit by as many as 32 of those that reach it, where the GPU can (Direct3D 11 and 12, Vulkan, Metal, OpenGL). Off at first, and elsewhere: the 16 nearest, each thing lit by its 8 strongest.");
        b.function("uint get_moreShadows() property", NX_FN(spaceMoreShadows), "How many more lights cast shadows.");
        b.function("void set_moreShadows(uint) property", NX_FN(spaceSetMoreShadows), "More lights' shadows: besides the nearest spotlight and light all round that cast them, as many more of the nearest lights that cast shadows (Entity::light's shadows), each in tiles of a map of their own: a spotlight takes 1, a light all round 6, of 16. 0 at first; where the GPU has them, as manyLights.");
        b.function("bool get_showShapes() property", NX_FN(spaceShowShapes), "Whether colliders are drawn.");
        b.function("void debugLine(const Vec3 &in from, const Vec3 &in to, const Color &in color = White)", NX_FN(spaceDebugLine), "A line in space, drawn by Space::draw until the script asks for others in a later update: ask for them each update, as things move. For seeing what a script does: where it aims, what it sees. Up to 20000 lines.");
        b.function("void debugRay(const Vec3 &in from, const Vec3 &in way, const Color &in color = White)", NX_FN(spaceDebugRay), "An arrow from a place along a direction, as long as it is.");
        b.function("void debugBox(const Vec3 &in middle, const Vec3 &in size, const Quat &in turn = Quat(), const Color &in color = White)", NX_FN(spaceDebugBox), "The edges of a box: bounds, a trigger, an area.");
        b.function("void debugSphere(const Vec3 &in middle, float radius, const Color &in color = White)", NX_FN(spaceDebugSphere), "Three rings of a ball: a reach, a range of hearing.");
        b.function("void debugGrid(const Vec3 &in middle, float size = 10, float spacing = 1, const Color &in color = Color(0.5f, 0.5f, 0.5f))", NX_FN(spaceDebugGrid), "Lines across the ground, so far apart.");
        b.function("void set_showShapes(bool) property", NX_FN(spaceSetShowShapes), "Draws every collider as lines over the view, to see what touches what: grey walls, green bodies (darker asleep), blue walkers, orange ragdolls, yellow areas that only feel.");
        b.function("bool get_showNavigation() property", NX_FN(spaceShowNavigation), "Whether where things can walk is drawn.");
        b.function("void set_showNavigation(bool) property", NX_FN(spaceSetShowNavigation), "Draws the squares that navigate found can be walked on, in green.");
        b.function("float get_doppler() property", NX_FN(spaceDoppler), "How much sounds in space rise as they come closer and fall as they go, as a car or a siren passing does: 0, none, to begin with; 1 as they would.");
        b.function("void set_doppler(float) property", NX_FN(spaceSetDoppler), "How much sounds in space rise as they come closer and fall as they go: 1 as they would, more to make it plain.");
        b.function("bool get_copyDetail() property", NX_FN(spaceCopyDetail), "Whether each copy has a level of detail of its own, by how big it looks, and is left out when too small to see, as an entity of its own is. Off at first: every copy at its entity's level, and all drawn.");
        b.function("void set_copyDetail(bool) property", NX_FN(spaceSetCopyDetail), "Turns it on or off, at any time.");
        b.function("bool get_copiesAtOnce() property", NX_FN(spaceCopiesAtOnce), "Whether an entity's copies are drawn all at once here, as on Windows, Linux and macOS, or one after another, as on the Xboxes: the same either way, only slower.");
        b.function("bool get_tessellates() property", NX_FN(spaceTessellates), "Whether this GPU cuts triangles into more as it draws them, for Entity.tessellate: Direct3D 11 and 12, Vulkan where the GPU has tessellationShader, OpenGL 4, Metal and the Xbox 360 (a whole draw cut evenly, up to 15).");
        b.function("bool get_depthEffects() property", NX_FN(spaceSeesDepth), "Whether this GPU can do occlusion, reflections, focus and autoExposure, and depthAt in picture effects: everywhere but the original Xbox.");
        b.function("void fog(const Color &in color, float start, float end)", NX_FN(spaceFog), "Hides what is far away.");
        b.function("void haze(float thickness, const Color &in color = White, float height = 0, float thinning = 0)", NX_FN(spaceHaze), "Air that light shows in: the sun's in shafts where shadows fall across it, and each light's, a spotlight's as a cone. How thick it is, how much of the light a metre of it scatters (0.01 a haze, 0.1 a thick smoke; 0 for none); the colour it scatters; and above a height, how fast it thins, a metre (0: not at all). Where the GPU can't (hazes), fog of its colour, if there is no other fog. Gone when the screen changes.");
        b.function("bool get_hazes() property", NX_FN(spaceHazes), "Whether this GPU draws haze as it is, light in it: everywhere but the original Xbox and the Xbox 360, where it is fog.");
        b.function("float get_hazeAhead() property", NX_FN(spaceHazeAhead), "How much more of the light haze sends on ahead than back, 0 (as much every way) to 0.95; 0.6 at first, so it shines most looking toward the light.");
        b.function("void set_hazeAhead(float) property", NX_FN(spaceSetHazeAhead), "Sets it.");
        b.function("uint get_hazeSteps() property", NX_FN(spaceHazeSteps), "How many steps haze is worked out in along the way to each pixel, 4 to 64: 24 at first; fewer is faster and grainier.");
        b.function("void set_hazeSteps(uint) property", NX_FN(spaceSetHazeSteps), "Sets them.");
        b.function("float get_hazeReach() property", NX_FN(spaceHazeReach), "How far, in metres, haze is worked out over the sky: 120 at first.");
        b.function("void set_hazeReach(float) property", NX_FN(spaceSetHazeReach), "Sets it.");
        b.function("void planet(uint seed, float radius, float height, float sea = 0)", NX_FN(spacePlanet), "A whole planet, round: land and sea over a ball of so many metres, its land up to about height above and below that, the sea at sea metres. Seen from orbit to a few metres up, finer where the camera is near; the same land at every distance. Its middle is at planetPlace, 0, 0, 0 at first. Gone when the screen changes.");
        b.function("void clearPlanet()", NX_FN(spaceClearPlanet), "Takes it away.");
        b.function("bool get_hasPlanet() property", NX_FN(spaceHasPlanet), "Whether there is one.");
        b.function("Vec3 get_planetPlace() property", NX_FN(spacePlanetPlace), "Where its middle is.");
        b.function("void set_planetPlace(const Vec3 &in) property", NX_FN(spaceSetPlanetPlace), "Moves it: to keep the camera near 0, 0, 0 and the planet moving instead, as is best far from the middle.");
        b.function("Quat get_planetTurn() property", NX_FN(spacePlanetTurn), "How it is turned about its middle.");
        b.function("void set_planetTurn(const Quat &in) property", NX_FN(spaceSetPlanetTurn), "Turns it: to spin it through its day.");
        b.function("float get_planetRadius() property", NX_FN(spacePlanetRadius), "Metres from its middle to 0 height.");
        b.function("float get_planetSea() property", NX_FN(spacePlanetSea), "How high the sea is, from the radius.");
        b.function("float planetHeight(const Vec3 &in direction)", NX_FN(spacePlanetHeight), "How high the land is toward a direction from its middle, in its own frame (before its turn): metres from the radius, below the sea too. The same as is drawn: for land made around a landing place with endlessLand, so that it matches.");
        b.function("float planetAltitude(const Vec3 &in at)", NX_FN(spacePlanetAltitude), "How high a place is above the land or the sea under it.");
        b.function("void planetColors(const Color &in sand, const Color &in grass, const Color &in rock, const Color &in snow, const Color &in shallow, const Color &in deep)", NX_FN(spacePlanetColors), "Its colours: sand by the sea, grass above, rock high up and where it is steep, snow on the tops and toward the poles, and the sea shallow and deep. Made again.");
        b.function("float get_planetDetail() property", NX_FN(spacePlanetDetail), "How fine it is near the camera: 1 at first, 2 twice as fine, from 0.25 to 4.");
        b.function("void set_planetDetail(float) property", NX_FN(spaceSetPlanetDetail), "Sets it.");
        b.function("void planetAir(float thickness, const Color &in scatter = Color(0.175, 0.41, 1), float haze = 1)", NX_FN(spacePlanetAir), "Air around it, so many metres thick (0 for none): the sky blue from the ground and a blue rim from orbit, red at sunset, and the land faded with distance. scatter is how much of each colour it scatters (Earth's, blue first, to begin with); haze is the dust that whitens it toward the sun. Where the GPU sees depth.");
        b.function("void planetClouds(float cover, float height, float speed = 10)", NX_FN(spacePlanetClouds), "Clouds in its air: how much of the sky they cover, 0 (none) to 1, how many metres up, and how fast they go, metres a second. Lit by the sun through the air, with their shadows on the land.");
        b.function("bool get_planetVariety() property", NX_FN(spacePlanetVariety), "Whether its colours are varied.");
        b.function("void set_planetVariety(bool) property", NX_FN(spaceSetPlanetVariety), "Varies its colours as its land is made: grass lusher where it is wet and yellower where dry, darker woods in patches on low, gentle land, rock in bands, a narrower beach and a ragged snow line. Off at first; what is seen is made again.");
        b.function("float get_planetCloudDepth() property", NX_FN(spacePlanetCloudDepth), "How deep its clouds are, in metres.");
        b.function("void set_planetCloudDepth(float) property", NX_FN(spaceSetPlanetCloudDepth), "Deep clouds: so many metres from their base, at planetClouds' height, up to their tops, worked out through for each pixel and lit through themselves by the sun and the sky, bright tops, darker bases and edges glowing round the sun, worn finer near the camera, to be flown into. 0, at first, is a layer as thin as a sheet. With its air, where the GPU sees depth.");
        b.function("bool get_planetFineAir() property", NX_FN(spacePlanetFineAir), "Whether its air is worked out in finer steps.");
        b.function("void set_planetFineAir(bool) property", NX_FN(spaceSetPlanetFineAir), "Its air worked out in finer steps, closest together where each way through it is lowest: the bright band of air round the planet's edge, curving with it and fading into space, and sunsets redder. Off at first; it costs more.");
        b.function("bool get_planetSeaReflects() property", NX_FN(spacePlanetSeaReflects), "Whether its sea reflects the sky.");
        b.function("void set_planetSeaReflects(bool) property", NX_FN(spaceSetPlanetSeaReflects), "With planetSharpShore, its sea reflects the sky and the clouds in it, more the flatter it is seen, worked out for each pixel on every GPU. Off at first.");
        b.function("float get_planetGrain() property", NX_FN(spacePlanetGrain), "How much grain its land has.");
        b.function("void set_planetGrain(float) property", NX_FN(spaceSetPlanetGrain), "Grain over its land, worked out for each pixel: bumps lit by the sun, and a little colour, as fine as a few pixels wherever it is seen, so finer nearer. 0 (none, at first) to 1. With its air, where the GPU sees depth; on what stands on the land too.");
        b.function("bool get_planetSharpShore() property", NX_FN(spacePlanetSharpShore), "Whether its sea is worked out for each pixel.");
        b.function("void set_planetSharpShore(bool) property", NX_FN(spaceSetPlanetSharpShore), "Works its sea out for each pixel, the land going on down under it: the shore sharp however coarse the land is there, at any distance, and the water clear where it is shallow, with the sun shining off it. With its air, where the GPU sees depth; off at first.");
        b.function("void planetLights(Texture@+ picture, float brightness = 1)", NX_FN(spacePlanetLights), "Lights on it, glowing where it is night, as its cities' are: a picture of the whole planet twice as wide as high, longitude across from -x round through z, latitude down from the top, in its own frame (before its turn), whose colours shine through the air at so much brightness. Pixels made by the game, or a picture. null for none. With its air.");
        b.function("uint get_planetPieces() property", NX_FN(spacePlanetPieces), "How many pieces of it were drawn last frame.");
        b.function("uint get_planetWaiting() property", NX_FN(spacePlanetWaiting), "How many are being made.");
        b.function("float get_motionBlur() property", NX_FN(spaceMotionBlur), "How much everything is blurred along the way it moves across the screen as the camera moves: 1 as far as it moved in a frame, 0 (as at first) not at all, up to 4. Where the GPU sees depth, for a view of the whole screen in perspective; not with AntialiasMsaa.");
        b.function("void set_motionBlur(float) property", NX_FN(spaceSetMotionBlur), "Sets it.");
        b.function("bool get_objectMotion() property", NX_FN(spaceObjectMotion), "Whether AntialiasTaa and motionBlur follow what moves by itself as well as the camera: a car, a ball, someone walking, each as it moves as a whole, up to 16 on the screen at once, those that show it most. Off at first.");
        b.function("void set_objectMotion(bool) property", NX_FN(spaceSetObjectMotion), "Sets it.");
        b.function("void grass(Model@+ tuft, float perSquareMetre = 3, float distance = 30)", NX_FN(spaceGrass), "Grows tufts of a model over the land near the camera, where it is green, flat enough and dry, coloured as the land is there; they bend in the wind. null for none.");
        b.function("bool navigate(const Vec3 &in middle, float size, float cell = 1, float climb = 0.6f, uint groups = 0xFFFD)", NX_FN(spaceNavigate), "Works out where things can walk, in squares over a part of the world as it is now: what is under each square, of the groups given (all but group 1, those that walk, unless told otherwise), not too steep and not under water; a step from one to the next no higher than a climb. Up to 256 squares a side. Again if the world changes.");
        b.function("bool navigate(const Vec3 &in middle, float size, float cell, float climb, uint groups, uint floors, float headroom = 1.8f)", NX_FN(spaceNavigateFloors), "The same with up to `floors` floors over each square (8 at most), one above another: a building's storeys, a bridge over a road, a balcony. Each must have headroom over it, up to what is above it. Ways go between them where they meet within a climb, by ramps and stairs, and `findPath` and `walkable` go by the floor nearest the height of the place given. Each floor more takes as much room again.");
        b.function("bool path(const Vec3 &in from, const Vec3 &in to, array<Vec3>@+ way)", NX_FN(spacePath), "The way from one place to another, round what is in the way, made as straight as it can be: the places to go through, the first where it starts. False if the end can't be reached, and then the way as near to it as can be got.");
        b.function("bool walkable(const Vec3 &in at)", NX_FN(spaceWalkable), "Whether something can walk there, as `navigate` worked it out.");
        b.function("Vec3 nearestWalkable(const Vec3 &in at)", NX_FN(spaceNearestWalkable), "The nearest place that can be walked on, or the place itself if there is none.");
        b.function("float get_impostors() property", NX_FN(spaceImpostors), "How far away things with `impostor` become pictures of themselves; 0 for never.");
        b.function("void set_impostors(float) property", NX_FN(spaceSetImpostors), "How far away things with `impostor` become pictures of themselves; 0 for never.");
        b.function("Vec3 get_wind() property", NX_FN(spaceWind), "Which way the wind blows, and how hard: 1 is a breeze. Things with `sway` lean with it.");
        b.function("void set_wind(const Vec3 &in) property", NX_FN(spaceSetWind), "Which way the wind blows, and how hard: 1 is a breeze; nothing still air. Things with `sway` lean with it.");
        b.function("bool get_lines() property", NX_FN(spaceLines), "Whether only the edges of triangles are drawn.");
        b.function("void set_lines(bool) property", NX_FN(spaceSetLines), "Draws only those, to see how things are made.");
        b.function("void shadows(float strength, float distance = 40)", NX_FN(spaceShadows), "How dark they are, 0 to 1, and how far they reach. Simple ones are drawn where the GPU can't do real ones.");
        b.function("bool get_hdr() property", NX_FN(spaceGetHdr), "Whether it is drawn in light brighter than white.");
        b.function("bool bakeLight(const Vec3 &in middle, const Vec3 &in size, float spacing = 2)", NX_FN(spaceBakeLight), "Finds the light from all round at places every `spacing` metres over a box `size` across round `middle`: light probes. Each draws what it sees six ways, so the sky, the sun and lights, and what they light, colour it; then all again, lit by what was found, for light that bounces twice. A few are done each frame as the space is drawn (`lightBaking`, `lightBaked`). Then each thing is lit from all round by those near it, in place of `ambient`: a red wall's light on the floor beside it, a room darker than the open air. Those inside the land or a collider are left out. False if there would be none, or more than 32768.");
        b.function("bool get_lightBaking() property", NX_FN(spaceLightBaking), "Whether `bakeLight` is still going.");
        b.function("float get_lightBaked() property", NX_FN(spaceLightBaked), "How far `bakeLight` has gone, 0 to 1; 1 when it is done.");
        b.function("string lightProbeText()", NX_FN(spaceLightProbeText), "The light probes found, as JSON, to keep: `Assets::write(\"asset:yard-light.json\", Space::lightProbeText())`. Empty if there are none.");
        b.function("bool useLightProbes(const string &in json)", NX_FN(spaceUseLightProbes), "Light probes kept before, so they needn't be found again: `Space::useLightProbes(Assets::read(\"asset:yard-light.json\"))`. False if it isn't them.");
        b.function("void forgetLight()", NX_FN(spaceForgetLight), "No more light probes: things are lit by `ambient` again. They go when the screen changes, too.");
        b.function("bool get_lightProbes() property", NX_FN(spaceGetLightProbes), "Whether light probes light things, where there are any. On at first.");
        b.function("void set_lightProbes(bool) property", NX_FN(spaceSetLightProbes), "Off, things are lit by `ambient` as before, and the probes are kept for when it is on.");
        b.function("uint get_lightProbeCount() property", NX_FN(spaceLightProbeCount), "How many light probes there are.");
        b.function("bool get_lightProbesEachPixel() property", NX_FN(spaceGetProbesEachPixel), "Whether each pixel is lit by the light probes round it, where the GPU can (Windows, Linux and macOS), rather than each thing by those round its middle: a long wall lit along its length, the floor redder only near a red wall. On at first.");
        b.function("void set_lightProbesEachPixel(bool) property", NX_FN(spaceSetProbesEachPixel), "Off, each thing is lit by the light probes round its middle, as on the Xboxes.");
        b.function("int reflectionBox(const Vec3 &in low, const Vec3 &in high, const Vec3 &in from, Pixels@+ picture = null)", NX_FN(spaceReflectionBox), "A box of the world, from low to high, in which what shines (lit physically, by `Entity::material`) shows a picture all round, seen from `from`, in place of the sky, as if on the box's walls: a polished floor shows the room it is in, where it is. Without a picture, one is taken of the space as drawn, from `from`, in a frame soon, after any light probes being found (`reflectionsTaking`); or give one kept before, `Assets::pixels(\"asset:hall.png\")`. Where the GPU shows them (`canReflect`): not the Xboxes. Up to 16; where boxes overlap, the smallest that a thing's middle is in. Its number, or -1 if there are 16, or the box is empty.");
        b.function("void retakeReflections()", NX_FN(spaceRetakeReflections), "Every box's picture taken again, but those given: after the room has changed.");
        b.function("bool get_reflectionsTaking() property", NX_FN(spaceReflectionsTaking), "Whether boxes' pictures are still to be taken: one a frame.");
        b.function("void forgetReflections()", NX_FN(spaceForgetReflections), "No more reflection boxes: what shines shows the sky again. They go when the screen changes, too.");
        b.function("uint get_reflectionBoxCount() property", NX_FN(spaceReflectionBoxCount), "How many reflection boxes there are.");
        b.function("Pixels@ reflectionPicture(int box)", NX_FN(spaceReflectionPicture), "A box's picture, to keep: `Space::reflectionPicture(0).save(\"saved:hall.png\")`, then put with the screen's files to give to `reflectionBox`. Null until it is taken, or where the GPU can't read one back.");
        b.function("bool get_canReflect() property", NX_FN(spaceCanReflect), "Whether this GPU shows reflection boxes: on Windows, Linux and macOS, not the Xboxes, where what shines shows the sky as before and no pictures are taken.");
        b.function("bool get_reflectionBoxes() property", NX_FN(spaceGetReflectionBoxes), "Whether reflection boxes are shown in what shines. On at first.");
        b.function("void set_reflectionBoxes(bool) property", NX_FN(spaceSetReflectionBoxes), "Off, what shines shows the sky as before, and the boxes are kept.");
        b.function("bool relight(float seconds = 4, uint perFrame = 16)", NX_FN(spaceRelight), "Keeps finding the light probes' light again as the frames go, each where it is, once every `seconds`, lit by what was found before: for light that changes, the sun going round, a door opening, a lamp lit. No more than `perFrame` a frame (up to 16): each is six small views of the space, so fewer on the Xboxes. After each time round, every reflection box's picture is taken again too. False if there are no probes to find (`bakeLight` or `useLightProbes` first); 0 seconds stops.");
        b.function("bool get_relighting() property", NX_FN(spaceRelighting), "Whether `relight` is going.");
        b.function("bool get_lightProbesInPixels() property", NX_FN(spaceProbesInPixels), "Whether pixels are lit by the light probes round them now: there are some, they and `lightProbesEachPixel` are on, and the GPU can.");
        b.function("Color lightAt(const Vec3 &in place, const Vec3 &in facing = Vec3(0, 1, 0))", NX_FN(spaceLightAt), "The light from all round on what faces that way there, as things are lit: from the light probes, or else `ambient`. For a sprite or a particle to be lit as what is beside it.");
        b.function("bool get_rayTracing() property", NX_FN(spaceGetRays), "Whether it is asked to be traced by rays.");
        b.function("void set_rayTracing(bool) property", NX_FN(spaceSetRays), "Traces it by rays, where the GPU can (`canTrace`): the sun and every light cast shadows, softened by how wide each is (`raySunSize`, `rayLightSize`), from what is out of view too, corners are darkened (`rayOcclusion`), and with `rayReflections`, what is smooth and lit physically shows what is really around it. Elsewhere it is drawn as it was. A game that lets the player choose keeps the choice itself.");
        b.function("bool get_rayReflections() property", NX_FN(spaceGetRayReflections), "Whether rays show what is around in what is smooth, with `rayTracing`. On at first.");
        b.function("void set_rayReflections(bool) property", NX_FN(spaceSetRayReflections), "Shows what is really around in what is smooth and lit physically, with `rayTracing`; off, only the shadows are traced.");
        b.function("uint get_raySamples() property", NX_FN(spaceGetRaySamples), "Rays to the sun and each light from each place, and for how open it is, with `rayTracing`: 4 at first.");
        b.function("void set_raySamples(uint) property", NX_FN(spaceSetRaySamples), "Rays to the sun and each light from each place, spread over how wide each is, 1 to 16: the more, the smoother shadows' soft edges and the slower. 1 is sharp.");
        b.function("float get_raySunSize() property", NX_FN(spaceGetRaySunSize), "How wide the sun is, in degrees across, for the soft edges of its shadows with `rayTracing`: 1.5 at first.");
        b.function("void set_raySunSize(float) property", NX_FN(spaceSetRaySunSize), "How wide the sun is, in degrees across (0 to 20): the wider, the softer its shadows' edges, the more the further they fall. The real sun is half a degree.");
        b.function("float get_rayLightSize() property", NX_FN(spaceGetRayLightSize), "How big each light is, in metres across, for the soft edges of its shadows with `rayTracing`: 0.15 at first.");
        b.function("void set_rayLightSize(float) property", NX_FN(spaceSetRayLightSize), "How big each light is, in metres across: the bigger, the softer its shadows' edges. 0 is a point, and sharp.");
        b.function("float get_rayOcclusion() property", NX_FN(spaceGetRayOcclusion), "How far rays look round each place for what hides it from the light all round, in metres, with `rayTracing`: 0.8 at first.");
        b.function("void set_rayOcclusion(float) property", NX_FN(spaceSetRayOcclusion), "How far rays look round each place for what hides it from the light all round (the sky's and the ground's), in metres: corners, creases and where things touch are darker, the nearer what hides them. 0 for none.");
        b.function("bool get_canTrace() property", NX_FN(spaceCanTrace), "Whether this GPU traces rays: Vulkan with ray queries, Direct3D 12 with DXR 1.1 (on Windows and in UWP there), or Metal with ray tracing on macOS 13 and later.");
        b.function("bool get_traced() property", NX_FN(spaceTraced), "Whether the last view drawn was traced by rays.");
        b.function("void set_hdr(bool) property", NX_FN(spaceSetHdr), "Draws it in light brighter than white, and brings that back for the screen: what is brighter than white spills light and rolls off toward white instead of being cut off. Lights, glows and colours above 1 then mean something. Where `floatPictures`; elsewhere as it was.");
        b.function("float get_exposure() property", NX_FN(spaceGetExposure), "How much brighter or darker light brighter than white is made for the screen.");
        b.function("void set_exposure(float) property", NX_FN(spaceSetExposure), "1 as it is; 2 twice as bright, 0.5 half.");
        b.function("void hdrBloom(float strength = 0.4, float threshold = 1, float spread = 1)", NX_FN(spaceHdrBloom), "How much light spills from what is brighter than the threshold, with `hdr`: 1 is white. 0 for none.");
        b.function("bool get_floatPictures() property", NX_FN(spaceFloatPictures), "Whether the GPU has float pictures, for `hdr` and particles with \"gpu\": true. On Windows, Linux and macOS; not on the Xboxes.");
        b.function("void farthest(float distance)", NX_FN(spaceFarthest), "Nothing beyond is drawn.");
        b.function("Vec3 get_gravity() property", NX_FN(spaceGetGravity), "What pulls on those that feel it.");
        b.function("void set_gravity(const Vec3 &in) property", NX_FN(spaceGravity), "Metres a second, each second. It starts as that of the Earth.");
        b.function("void ground(float height)", NX_FN(spaceGround), "Something flat to stand on, everywhere. It isn't drawn.");
        b.function("void water(float height, const Color &in color)", NX_FN(spaceWater), "Draws water, with waves, up to a height: clearer in the shallows, darker where it is deep, the sky in it at a low angle, and foam where it meets the land.");
        b.function("uint mist(const Vec3 &in middle, const Vec3 &in size, const Color &in color = Color(0.85f, 0.88f, 0.92f, 0.6f), float thickness = 1, float swirl = 1, float grain = 6)", NX_FN(spaceMist), "Mist that can be walked into, in a box: billows of noise in three dimensions, drifting with the wind, soft at the box's edges. The colour's alpha is how much it hides, thickness more of the same, swirl how fast it moves, grain how many metres its billows are. Orange and swift, it is smoke or fire. Gives an id.");
        b.function("bool moveMist(uint id, const Vec3 &in middle)", NX_FN(spaceMoveMist), "Moves a mist to a new middle.");
        b.function("void removeMist(uint id)", NX_FN(spaceRemoveMist), "Takes a mist away.");
        b.function("void clearMists()", NX_FN(spaceClearMists), "Takes all the mists away.");
        b.function("bool voxels(const Vec3 &in corner, uint across, uint high, uint deep, float size = 1)", NX_FN(spaceVoxels), "A world of blocks from a corner: so many across, high and deep (up to 1024, 256 and 1024), each so many metres. Empty until filled. Things stand on the blocks and bump into them, and lines meet them, as they do the land: group 0.");
        b.function("void clearVoxels()", NX_FN(spaceClearVoxels), "Takes all the blocks away.");
        b.function("uint voxel(int x, int y, int z)", NX_FN(spaceVoxel), "The kind of block there: 0 is none. Outside the world, 0.");
        b.function("bool setVoxel(int x, int y, int z, uint kind)", NX_FN(spaceSetVoxel), "Puts a block there, or takes it away with 0. Whether anything changed. It is seen at once.");
        b.function("uint fillVoxels(int x0, int y0, int z0, int x1, int y1, int z1, uint kind)", NX_FN(spaceFillVoxels), "Fills a box of blocks, corners included, or empties it with 0. How many changed.");
        b.function("uint voxelBall(const Vec3 &in middle, float radius, uint kind = 0)", NX_FN(spaceVoxelBall), "Digs a round hole, in metres, or with a kind builds a ball. How many blocks changed.");
        b.function("void voxelHills(uint seed = 1, float height = 20, float roughness = 0.5f, int sea = 8, float caves = 0.5f)", NX_FN(spaceVoxelHills), "Fills the world with hills from a number: grass and earth over stone, sand at the sea's height and below, snow on the tops, and as many hollows under them as caves asks, from 0 to 1.");
        b.function("void voxelColor(uint kind, const Color &in top, const Color &in side)", NX_FN(spaceVoxelColor), "The colours of a kind of block, on top and on its sides. 1 grass, 2 earth, 3 stone, 4 sand, 5 wood, 6 leaves, 7 brick, 8 snow, 9 planks, 10 dark stone, 11 gold and 12 ice to begin with.");
        b.function("int voxelTop(int x, int z)", NX_FN(spaceVoxelTop), "The highest block there, or -1.");
        b.function("Vec3 voxelCell(const Vec3 &in place)", NX_FN(spaceVoxelCell), "Which block a place is in, in whole numbers.");
        b.function("Vec3 voxelPlace(int x, int y, int z)", NX_FN(spaceVoxelPlace), "The middle of a block, in metres.");
        b.function("bool voxelRay(const Vec3 &in from, const Vec3 &in to, Vec3 &out cell, Vec3 &out face, Vec3 &out hit)", NX_FN(spaceVoxelRay), "The first block on a line, which way the face it meets looks, and where: cell plus face is where a new block would go.");
        b.function("uint voxelChunks()", NX_FN(spaceVoxelChunks), "How many chunks of 16 blocks each way have anything in them.");
        b.function("uint voxelsWaiting()", NX_FN(spaceVoxelsWaiting), "How many chunks are still to be made into triangles: a few are, each frame.");
        b.function("void waterStyle(const string &in style)", NX_FN(spaceWaterStyle), "How the water moves and looks: calm, sea, choppy, storm, cartoon, or ocean: open sea, waves of every length a wind makes.");
        b.function("void waterWaves(float height = 0.18f, float length = 9, float speed = 1, float choppy = 0.2f)", NX_FN(spaceWaterWaves), "How high the waves are, how long from one to the next, how fast as waves that long go, and how sharp their crests: 0 round, 1 pointed.");
        b.function("void waterColors(const Color &in shallow, const Color &in deep)", NX_FN(spaceWaterColors), "Its colour where it is shallow and where it is deep; alpha is how much it hides.");
        b.function("void waterFoam(float shore = 1, float crests = 0)", NX_FN(spaceWaterFoam), "How much foam where it meets the land, and on the tops of waves.");
        b.function("void waterOcean(float wind = 11, float direction = 25, float choppy = 1)", NX_FN(spaceWaterOcean), "An open ocean: waves of every length a wind this strong (metres a second) makes, blowing toward a direction (degrees about y, 0 toward +z), their crests as sharp as choppy (0 round, about 1 as the sea has them), with foam where they break. Another wind's sea comes in over a second as the one before fades out. A wind of 0 goes back to waterWaves' four trains. On the CPU, the same everywhere.");
        b.function("float waterHeight(float x, float z)", NX_FN(spaceWaterHeight), "The water's surface at a place, waves and all, as it was last drawn (in open water; shallows aren't taken in). Below -900000 if there is no water. To float things on it.");
        b.function("Vec3 waterNormal(float x, float z)", NX_FN(spaceWaterNormal), "Which way the water's surface faces at a place, as it was last drawn: up, tipped by the waves.");
        b.function("void land(uint seed, uint squares, float spacing, float height, float roughness = 0.5, bool island = false)", NX_FN(spaceLand), "Makes hills: so many squares each way (a multiple of 64, up to 256), metres to a square, and about how high. An island goes down all round, to below 0.");
        b.function("void landFrom(const Pixels@+ heights, float spacing = 1, float height = 20)", NX_FN(spaceLandFrom), "Makes land as a picture says: the brighter, the higher, from 0 to so many metres. A pixel to each square, up to 256 each way, its middle at 0, 0. Raise, flatten and paint it as any land.");
        b.function("void endlessLand(uint seed, float spacing, float height, float roughness = 0.5, uint reach = 5)", NX_FN(spaceEndless), "The same without end: regions of 32 squares are made in the background as the camera comes near, up to so many away, and go when it leaves.");
        b.function("void endlessLand(LandRegion@ fill, float spacing, uint reach = 5)", NX_FN(spaceSourcedLand), "Land without end whose heights the game works out itself, as a planet's: regions of 32 squares come and go as with the other, and each is filled by calling `fill` once. It is given where its first corner is, the metres between corners, and how many corners a side; `heights` has that many squared, row by row, to fill. To colour the land itself, as by biome, fill `colors` the same, or leave it empty for the land's own colours by height. Levelling, sculpting and painting go over it as on any land.");
        b.function("bool nextRegion(int &out x, int &out z, bool &out arrived)", NX_FN(spaceNextRegion), "A region that has come or gone, or false when there is no more to tell. Ask each update, to put things in those that arrive; make them streamed and they go by themselves.");
        b.function("float get_regionSize() property", NX_FN(spaceRegionSize), "Metres along a side. Region x, z begins at that many times x and z.");
        b.function("uint get_regions() property", NX_FN(spaceRegions), "How many there are now.");
        b.function("uint get_regionsWaiting() property", NX_FN(spaceRegionsWaiting), "How many are still to come.");
        b.function("int load(const string &in name, const Vec3 &in at = Vec3(), bool streamed = false)", NX_FN(spaceLoad), "Makes the entities listed in a file, around a place, and returns how many. Their models arrive in the background. See the guide.");
        b.function("Entity@ make(Json@+ thing, const Vec3 &in at = Vec3())", NX_FN(spaceMake), "One entity, as such a file describes it.");
        b.function("void landColors(const Color &in low, const Color &in middle, const Color &in high, const Color &in steep, float lowHeight, float highHeight)", NX_FN(spaceLandColors), "Colours them by height and slope.");
        b.function("void flatten(float x, float z, float radius)", NX_FN(spaceFlatten), "Levels the land around a place, to build on.");
        b.function("void flatten(float x, float z, float radius, float height)", NX_FN(spaceFlattenTo), "The same, to a height.");
        b.function("void raise(float x, float z, float radius, float by)", NX_FN(spaceRaise), "Raises the land by hand, most in the middle; lowers it if that is less than 0. Endless land too, and what is done is kept when it goes.");
        b.function("void smooth(float x, float z, float radius, float amount)", NX_FN(spaceSmooth), "Wears it down towards what is round about: from 0, nothing, to 1.");
        b.function("void level(float x, float z, float radius, float height, float amount)", NX_FN(spaceLevel), "Brings it nearer to a height: from 0, nothing, to 1, all the way. Over what flatten() did.");
        b.function("void paint(float x, float z, float radius, const Color &in color, float amount)", NX_FN(spacePaint), "Colours it. A clear colour takes paint away.");
        b.function("void hole(float x, float z, float radius, bool open = true)", NX_FN(spaceHole), "Opens the land, or closes it again, so that there can be something under it.");
        b.function("bool get_edges() property", NX_FN(spaceEdges), "Whether there are walls at the sides of the land.");
        b.function("void set_edges(bool) property", NX_FN(spaceSetEdges), "Puts walls there, that can't be seen: nothing with a collider that moves can leave the land.");
        b.function("void skyPicture(Texture@+ picture)", NX_FN(spaceSkyPicture), "A picture all round, twice as wide as high, instead of the sky's colours. Null for none.");
        b.function("string get_landEdits() property", NX_FN(spaceLandEdits), "All that was raised and painted by hand, as text to keep. Empty if there is nothing.");
        b.function("bool restoreLand(const string &in edits)", NX_FN(spaceRestoreLand), "Puts all that back, instead of what there is. False if it is damaged.");
        b.function("float height(float x, float z)", NX_FN(spaceHeight), "How high the land or the ground is. Far below if there is none.");
        b.function("Vec3 normal(float x, float z)", NX_FN(spaceNormal), "Which way it faces there.");
        b.function("float get_landSize() property", NX_FN(spaceLandSize), "Metres along a side. Its middle is at 0, 0.");
        b.function("void field(FieldShape kind, const Vec3 &in place, const Vec3 &in size, const Color &in color, float soft = 0, FieldJoin how = JoinAdd, float turn = 0)", NX_FN(spaceShape), "Adds one of up to 24 shapes drawn by marching along rays, which melt together where they are soft.");
        b.function("void clearField()", NX_FN(spaceClearShapes), "Takes them all away. To move them, clear and add them again each update.");
        b.function("void fieldLook(float shine, float reflection = 0, float repeat = 0, float farthest = 60, uint steps = 80)", NX_FN(spaceShapeLook), "How they look; repeat makes the whole thing again every so many metres.");
        b.function("void burst(const string &in particles, const Vec3 &in place, uint count, const Vec3 &in aim = Vec3(0, 1, 0))", NX_FN(spaceBurst), "Throws out some particles. A spread of 360 goes every way, 90 is a cone.");
        b.function("bool join(Entity@+ a, Entity@+ b, const Vec3 &in at, float swing = 0)", NX_FN(spaceJoin), "Pins two bodies together at a place, free to turn about it; null for b pins a to the world there. Both need colliders, and a mass to move. A swing of more than 0 lets a swing no more than so many degrees from how it hangs from the pin now, as a shoulder or a neck does.");
        b.function("bool hinge(Entity@+ a, Entity@+ b, const Vec3 &in at, const Vec3 &in axis, float low = 0, float high = 0)", NX_FN(spaceHinge), "The same, turning only about an axis through that place, as a door, a lid or a wheel does. If low is less than high, it turns only between them, in degrees from how it is now: a door that opens one way to 100, say 0 and 100.");
        b.function("bool rope(Entity@+ a, Entity@+ b, const Vec3 &in atA, const Vec3 &in atB, float length = -1)", NX_FN(spaceRope), "A place on each kept no further apart than a length, as a rope or a chain does: it pulls but never pushes. A length below 0 is as far apart as they are now.");
        b.function("bool spring(Entity@+ a, Entity@+ b, const Vec3 &in atA, const Vec3 &in atB, float stiffness = 60, float damping = 3, float length = -1)", NX_FN(spaceSpring), "A place on each pulled towards a length and pushed away from it: stiffness in newtons a metre, damping slows the bouncing. A length below 0 is as far apart as they are now.");
        b.function("void unjoin(Entity@+ e)", NX_FN(spaceUnjoin), "Lets go of every joint it is in. They also go when it does.");
        b.function("uint get_joints() property", NX_FN(spaceJoints), "How many there are.");
        b.function("bool raycast(const Vec3 &in from, const Vec3 &in to, Vec3 &out hit, Vec3 &out normal, uint groups = 0xFFFF, Entity@+ except = null)", NX_FN(spaceRaycast), "Whether there is anything on a line, where, and which way it faces. The land counts as group 0.");
        b.function("Entity@ pick(const Vec3 &in from, const Vec3 &in to, Vec3 &out hit, uint groups = 0xFFFF, Entity@+ except = null)", NX_FN(spacePick), "The first collider on a line, or null if there is none or the land comes first.");
        b.function("bool sphereCast(const Vec3 &in from, const Vec3 &in to, float radius, Vec3 &out at, Vec3 &out normal, uint groups = 0xFFFF, Entity@+ except = null)", NX_FN(spaceSphereCast), "A ball moved along a line, as something that thick would: whether it touches anything, where its middle is when it first does, and which way that faces. For what a ray would slip past: a character's way ahead, a thrown thing, a camera kept out of walls. The land counts as group 0.");
        b.function("Entity@ spherePick(const Vec3 &in from, const Vec3 &in to, float radius, Vec3 &out at, uint groups = 0xFFFF, Entity@+ except = null)", NX_FN(spaceSpherePick), "What such a ball first touches, or null if nothing or the land.");
        b.function("Entity@ decal(Texture@+ picture, const Vec3 &in place, const Vec3 &in facing, float size, float degrees = 0, const Color &in color = White)", NX_FN(spaceDecal), "Lays a picture over whatever is at a place, as a sticker would be: a mark, a hole, a splash, a footprint. Facing is the way the surface there faces (a ray's normal), size how big across, degrees how it is turned. It wraps over the models and meshes there that don't bend, the land and the ground, and stays where it is put, as an entity of its own that can be coloured, faded or destroyed. null if there is nothing there. On every GPU.");
        b.function("uint get_decals() property", NX_FN(spaceDecalLimit), "How many decals there can be; past it, the oldest goes. 64 to begin with.");
        b.function("void set_decals(uint) property", NX_FN(spaceSetDecalLimit), "How many decals there can be; past it, the oldest goes. 0 for no limit.");
        b.function("array<Entity@>@ within(const Vec3 &in place, float radius, uint groups = 0xFFFF)", NX_FN(spaceWithin), "Everything whose collider touches a ball.");
        b.function("bool toScreen(const Vec3 &in place, Vec2 &out screen)", NX_FN(spaceToScreen), "Where a place was when last drawn. False if it is behind the camera.");
        b.function("Vec3 ray(const Vec2 &in screen)", NX_FN(spaceRay), "The direction from the camera through a place on the screen.");
        b.function("Vec3 get_eye() property", NX_FN(spaceEye), "Where the camera is.");
        b.function("Vec3 rayFrom(const Vec2 &in screen)", NX_FN(spaceRayStart), "Where a ray through a place on the screen starts: the eye, or in orthographic, behind that place. With ray(), for picking whichever the camera is.");
        b.function("float get_orthographic() property", NX_FN(spaceGetOrthographic), "How many metres the camera sees from top to bottom when nothing is smaller for being farther away: isometric and strategy views, a map. 0, as at first, sees in perspective, as camera()'s angle says.");
        b.function("void set_orthographic(float) property", NX_FN(spaceOrthographic), "Sets it; 0 for perspective. Looks that read depth (occlusion, reflections, focus, exposure, depthAt) are for perspective.");
        b.function("float get_roll() property", NX_FN(spaceGetRoll), "Degrees the camera is rolled about the way it looks, clockwise as it sees: a plane banking, a car leaning into a bend.");
        b.function("void set_roll(float) property", NX_FN(spaceRoll), "Rolls it; 0, as at first, keeps it level.");
        b.function("Vec3 get_cameraUp() property", NX_FN(spaceCameraUp), "Which way is up for the camera before it is rolled: Vec3(0, 1, 0) at first.");
        b.function("void set_cameraUp(const Vec3 &in) property", NX_FN(spaceSetCameraUp), "Sets it: on a planet, away from its middle, so that the horizon is level wherever on it the camera is.");
        b.function("uint get_drawn() property", NX_FN(spaceDrawn), "How many entities were drawn last.");
        b.function("uint drawnAt(uint level)", NX_FN(spaceDrawnAt), "How many at a level of detail: 0 is all of it, 2 the least.");
        b.function("uint get_hidden() property", NX_FN(spaceHidden), "How many were out of sight or too small.");
        b.function("uint get_triangles() property", NX_FN(spaceTriangles), "How many triangles there were in the last frame.");
        b.function("uint get_contacts() property", NX_FN(spaceContacts), "Where rigid bodies touched in the last step.");
        b.names("");
        b.function("Vec3 lerp(const Vec3 &in a, const Vec3 &in b, float t)", NX_FN(lerpVec3), "From a to b as t goes from 0 to 1.");
    }
}
