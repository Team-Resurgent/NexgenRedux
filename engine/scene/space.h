#pragma once

#include "assets/assets.h"
#include "assets/model.h"
#include "audio/audio.h"
#include "base/grow_array.h"
#include "base/json_tree.h"
#include "canvas/canvas.h"
#include "scene/fields.h"
#include "scene/frustum.h"
#include "scene/land_edits.h"
#include "scene/land_shape.h"
#include "scene/light_probes.h"
#include "scene/mists.h"
#include "scene/nav_grid.h"
#include "scene/particles3.h"
#include "scene/water.h"
#include "scene/planet.h"
#include "scene/voxels.h"

#include <string>

namespace nx
{
    class World;

    // Meshes that every screen can use, made once.
    enum class Solid : u8 { None, Box, Sphere, Cylinder, Cone, Torus, Capsule, Plane, Count };

    // How a space's edges are smoothed: not at all, by a pass over the finished view, with many samples to a pixel (which
    // is the first where the view's look reads depth, or the GPU can't), or over time (the first where it can't).
    enum class Antialias : u8 { Off, Fxaa, Msaa, Taa };

    class SolidMeshes : NonCopyable
    {
    public:
        ~SolidMeshes() { shutdown(); }
        void init(gpu::Device& device) { m_device = &device; }
        void shutdown();
        // Made when something first needs them. False if they can't be.
        bool make();

        // Coarser when it will be small on the screen: 0 to 2.
        gpu::Mesh get(Solid solid, u32 detail) const { return m_meshes[static_cast<size_t>(solid)][detail]; }
        gpu::Texture soft() const { return m_soft; }
        gpu::Texture grain() const { return m_grain; }  // of the ground, repeating
        gpu::Mesh square() const { return m_square; }  // upright, facing +z, for what faces the camera
        gpu::Mesh dome() const { return m_dome; }
        gpu::Device* device() const { return m_device; }
        // Whose sky the dome is coloured as.
        const void* domeOwner() const { return m_domeOwner; }
        void setDomeOwner(const void* owner) { m_domeOwner = owner; }
        // For every space: the player's choice, kept with the settings.
        Antialias antialias() const { return m_antialias; }
        void setAntialias(Antialias a) { m_antialias = a; }
        // The pass that smooths edges, made when first needed; none where the GPU has no effects.
        gpu::Effect fxaa();
        // The pass that smooths over time and blurs by motion, the same.
        gpu::Effect temporal();
        // A picture as big as the screen, for what it showed last frame; made again when the screen's size changes, and
        // then fresh. None where there are none.
        gpu::Texture history(u32 width, u32 height, bool& fresh);
        // A small picture of what moved by itself this frame, kMovers across and four down, written each frame; none
        // where pictures can't be written over.
        gpu::Texture movers(const u8* rgba);
        // When the screen can't be kept, it isn't tried again.
        bool keepFailed() const { return m_keepFailed; }
        void setKeepFailed() { m_keepFailed = true; }

    private:
        Antialias m_antialias = Antialias::Off;
        gpu::Effect m_fxaa, m_temporal;
        bool m_fxaaTried = false, m_temporalTried = false, m_keepFailed = false;
        gpu::Texture m_history, m_movers;
        bool m_moversTried = false;
        u32 m_historyWidth = 0, m_historyHeight = 0;
        gpu::Device* m_device = nullptr;
        bool m_made = false;
        const void* m_domeOwner = nullptr;
        gpu::Mesh m_meshes[static_cast<size_t>(Solid::Count)][3];
        gpu::Mesh m_square, m_dome;
        gpu::Texture m_soft, m_grain;
    };

    // A mesh that a script builds. Goes to the GPU when it is first drawn.
    struct CustomMesh
    {
        MeshData data;
        gpu::Device* device = nullptr;
        gpu::Mesh mesh;
        Vec3 middle;
        float radius = 0;
        int refs = 1;
        bool changed = true;   // made again: vertices or triangles added or taken away
        bool moved = false;    // only its vertices changed, as many as there were: written over in place
        bool dynamic = false;  // made to be written over, once its vertices have been moved
        // Which shape of it this is: new for each mesh, and again each time a change to it is taken up, so that hulls
        // made of it are made again, and never mistaken for another mesh's made at the same address. made is the
        // edition it was last made again at: hulls that don't follow its vertices as they move are made again only then.
        u32 edition = newEdition();
        u32 made = edition;

        void addRef() { refs++; }
        void release();
        void upload();
        static u32 newEdition();
    };

    // A shader and what it is to be told, shared by all that use it together.
    struct EffectUse
    {
        Asset* asset;
        Assets* owner;
        int refs;
        float values[gpu::kEffectValues];

        void addRef() { refs++; }
        void release()
        {
            if (--refs == 0)
            {
                for (Asset* extra : extras)
                {
                    if (extra) owner->release(extra);
                }
                owner->release(asset);
                destroy(this);
            }
        }
        bool failed() const { return asset->failed; }
        bool ready() const { return asset->ready; }
        bool works() const { return static_cast<bool>(asset->effect); }
        // Two pictures more, held while it is: told to the GPU each time it is used, as they arrive.
        Asset* extras[2];
        void texture(u32 which, Asset* picture)
        {
            if (which < 1 || which > 2)
            {
                return;
            }
            Asset*& slot = extras[which - 1];
            if (picture)
            {
                owner->addRef(picture);
            }
            if (slot)
            {
                owner->release(slot);
            }
            slot = picture;
        }
        void bind(gpu::Device& device) const
        {
            if (asset->effect && (extras[0] || extras[1]))
            {
                device.setEffectTextures(asset->effect, extras[0] ? extras[0]->texture : gpu::Texture(), extras[1] ? extras[1]->texture : gpu::Texture());
            }
        }
        void set(u32 index, float value)
        {
            if (index < gpu::kEffectValues)
            {
                values[index] = value;
            }
        }
    };

    enum class Shape3 : u8 { Sphere, Box, Capsule, Shell, Hull };   // a shell is the triangles of its model; a hull, convex round it
    struct HullSet;

    // Where something is. An entity that has one is in space rather than on the plane.
    struct Spatial
    {
        u32 owner;
        Vec3 place;
        Quat turn;
        Vec3 size;
        bool streamed;
        Mat4 world;
        float made[10];        // the place, turn and size that it was made from
        u32 version;           // goes up when it moves
        u32 parentVersion;
        char boneName[24];     // one of its parent's model's bones that it follows, as a hand holds something
        int bone;              // which that is, once the model has come; -1 until then
    };

    struct Moves;
    struct SoftBody;
    // Things moving by themselves that smoothing over time and motion blur follow at once.
    inline constexpr u32 kMovers = 16;
    namespace touch
    {
        struct Touchable;
    }

    // What it looks like.
    // Copies of an entity's look, each placed from where it is: drawn at each of them instead of once, many at once
    // where the GPU can. Rocks, trees, crowds, debris.
    struct Copies
    {
        static constexpr u32 kMost = 65536;
        GrowArray<gpu::MeshCopy, MemTag::General> each;   // its world from the entity's, and its tint
        GrowArray<gpu::MeshCopy, MemTag::Frame> seen[3];  // those in view now, in the world, at each level of detail
        u32 seenStamp = 0;    // the drawing they were sorted for
        Vec3 middle;          // a ball round all of them, from the entity
        float radius = 0;
        float madeFor = -1;   // the radius of one, as it was when the ball was made
        bool stale = true;

        // Sorted into cells of the ground, so that a cell out of view is passed over whole: each copy's ball, which
        // cell it is in, and the copies of each cell together. Made again when copies come or go, or the look does.
        struct Ball
        {
            Vec3 middle;
            float radius;
        };
        struct Cell
        {
            Ball ball;
            u32 first, count;
        };
        GrowArray<Ball, MemTag::General> balls;
        GrowArray<u32, MemTag::General> cellOf;
        GrowArray<u32, MemTag::General> order;
        GrowArray<Cell, MemTag::General> cells;
        Vec3 lookMiddle;        // of one copy's look, when they were made
        float lookRadius = -1;
        bool sorted = false;

        // Copies came or went.
        void changed()
        {
            stale = true;
            sorted = false;
        }
        // One moved, turned or was resized: its ball, its cell's and the one round all of them grow to hold it.
        void moved(u32 index);
        // Sorts them into cells, for a look this big.
        void sort(const Vec3& look, float lookRadius);
    };

    struct Appearance
    {
        u32 owner;
        Asset* model;          // held
        Asset* texture;        // held; instead of the model's own
        Asset* heights;        // held; a height map that pushes it out where it is tessellated
        float tessellate, tessNear, tessFar, tessRound, tessDepth;   // see gpu::MeshDraw
        CustomMesh* custom;    // held
        EffectUse* effect;     // held
        Solid solid;
        bool glowBall;         // a soft light that faces the camera
        bool twoSided, casts, repeat;
        gpu::Blend blend;
        gpu::Color color;
        float glow, shine;
        bool material;         // lit physically, as metal and rough say, as a model's parts are
        float metal, rough;
        bool impostor;         // far away, a picture of it instead
        bool decal;            // laid over what is there: nothing else is laid over it
        Asset* sprite;         // held; a picture of angles across and frames down, instead of a model
        u8 spriteAngles, spriteFrames;
        u16 spriteFrame;
        float sway;            // how far the wind leans its top, for each metre of height
        u8 detail;             // the level it was last drawn at
        // Movement of a model that bends.
        int animation, before;
        char waiting[24];        // an animation to play once its model has come
        float time, beforeTime, speed;
        float change, changeFor;  // seconds left of changing from one to the other, and all of them
        bool loop;
        gpu::Mesh bent;
        bool bentReady;
        float bentAt;
        struct Moves* moves;     // owned; what more it does, once it is asked for
        Copies* copies;          // owned; drawn at each of these instead of once, if there are any
    };

    // Animation of a model beyond one animation at a time, made only for those that use it.
    struct Moves
    {
        static constexpr u32 kBlends = 8;
        // Animations at points along a line, mixed by where `by` is between them; or at points on a plane, by where
        // (by, byY) is among them. Their steps kept together.
        struct Blends
        {
            u8 blend[kBlends];
            float at[kBlends], atY[kBlends];
            u32 count;
            bool plane;
            float by, byY;
        };
        Blends blends;
        Blends was;   // one being changed from, to another
        // One played over some bones, and what hangs from them, on top of the rest.
        int layer, layerBone;
        float layerTime, layerWeight, layerRate;   // how much of it there is, and how fast that changes a second
        bool layerLoop;
        bool only[kModelBones];
        // A bone turned toward a place in the world.
        int lookBone;
        Vec3 lookAt;
        float lookAmount, lookWanted;
        // Limbs bent so that their ends touch places in the world: two bones each, the one named and the one above.
        static constexpr u32 kReaches = 4;
        int reachBone[kReaches];
        Vec3 reachAt[kReaches];
        float reachAmount[kReaches], reachWanted[kReaches];
        // The highest moving bone's travel moves the whole thing instead.
        bool root;
        // Morph weights held by script over what the animations say, one for each of the model's morphs: NaN where
        // none is held. Owned; made the first time one is held.
        float* shapes;
        u32 shapeCount;
        struct Ragdoll* ragdoll;   // owned; made the first time it goes limp
    };

    // A model gone limp: a body for each bone that moves some of its skin, pinned to the one above.
    struct Ragdoll
    {
        u32 parts[kModelBones];       // the bodies' ids, or 0
        Vec3 middle[kModelBones];     // each body's middle and turn in its bone's own space
        Quat frame[kModelBones];
        float low[kModelBones];       // how far below its middle a body reaches, at most
        BonePose last[kModelBones];   // where it lay, to get up from
        float leaving, leaveFor;      // seconds left of getting up, and all of them
        float mass, scale;
        bool on;
    };

    struct Light3
    {
        u32 owner;
        gpu::Color color;
        float range;
        // A spotlight's, shining the way the entity faces: the cosines of the angles from that way to its edge and to
        // where it is full. -2 for both: all round.
        float outer, inner;
        bool shadows;            // a spotlight's, where the GPU can
        float width, height;     // a panel's, across the entity and up it, shining the way it faces; 0 for none
    };

    struct Collider3
    {
        u32 owner;
        Shape3 shape;
        u8 group;
        bool wall;
        bool off;              // not there for anything: a ragdoll's owner while it is limp
        u16 hits;
        u32 together;          // a ragdoll's bodies: its owner's id; they don't touch each other
        Vec3 half;             // a sphere's radius is x; a capsule's radius is x and its half height, ends and all, y
        Vec3 middle;           // from the entity's place
        // Where that is, kept until it moves or is changed.
        u32 version;
        Vec3 at, reach;
        Quat turn;
        Vec3 halves;
        Vec3 axes[3];
        const ModelData* model;  // a shell's, once it has arrived
        Vec3 size;
        const HullSet* hulls;    // a hull's, once what it looks like has arrived
        const void* hullSource;  // what they were made of, and which edition of it: changed, they are made again
        u32 hullEdition;
        u8 hullPoints, hullPieces;
        bool hullFollows;        // a mesh's hulls made again as its vertices move, not only as it is made again
    };

    struct Body3
    {
        u32 owner;
        Vec3 velocity, spin;   // spin in radians a second, about its direction
        float mass, friction, bounce, drag, gravity;
        Vec3 pathFrom, pathBy;  // it goes to and fro, if pathSeconds isn't 0, whatever is in the way
        float pathSeconds, pathTime;
        u32 standsOn;           // for a walker: who is under it, or 0
        bool walker;           // an upright capsule that slides along things and climbs small steps
        bool onGround;
        Vec3 ground;           // which way the ground faces
        float still;           // seconds it has hardly moved
        u32 touched;           // how many things, last step
        Vec3 carried;          // for a walker: how far its animation takes it this step
    };

    struct Emitter3
    {
        u32 owner;
        u32 style;
        float rate, owed;
    };

    struct SpaceStats
    {
        u32 drawn = 0, hidden = 0;  // last draw
        u32 contacts = 0;
        u32 details[3] = {};
    };

    // The three-dimensional side of a World: y up, in metres.
    class Space : NonCopyable
    {
    public:
        Space(World& world, Assets& assets) : m_world(world), m_assets(assets) {}
        ~Space() { clear(); }

        void init(SolidMeshes* solids, Audio* audio = nullptr)
        {
            m_solids = solids;
            m_audio = audio;
        }
        void clear();
        // What was touching what.
        void forget();

        // --- Entities: indices into the world's ---

        Spatial* spatial(u32 id);
        Spatial* getSpatial(u32 id);
        const Spatial* getSpatial(u32 id) const { return const_cast<Space*>(this)->getSpatial(id); }
        Appearance* appearance(u32 id);
        Appearance* getAppearance(u32 id);
        // Its copies, made the first time it is asked for. Null if there is no room.
        Copies* copies(u32 id);
        Light3* light(u32 id);
        Collider3* collider(u32 id);
        Collider3* getCollider(u32 id);
        Body3* body(u32 id);
        Body3* getBody(u32 id);
        void setModel(u32 id, Asset* model);
        void setTexture(u32 id, Asset* texture);
        // Cut into more triangles as it is drawn, where the GPU tessellates: see gpu::MeshDraw. 0 most for none.
        void setTessellation(u32 id, float most, Asset* heights, float depth, float round, float near, float far);
        bool tessellates() const { return m_solids && m_solids->device() && m_solids->device()->tessellates(); }
        void setCustom(u32 id, CustomMesh* mesh);
        void setSolid(u32 id, Solid solid);
        void setEffect(u32 id, EffectUse* effect);
        // Nothing if it is already playing.
        bool play(u32 id, const char* animation, bool loop, float change);
        bool played(u32 id) const;
        // Several animations mixed by a number, as idle, walk and run by speed. False if any isn't there.
        // With atY, at points on a plane rather than along a line: by speed ahead and sideways, say.
        bool blend(u32 id, const char* const* names, const float* at, u32 count, float change, const float* atY = nullptr);
        // One over a bone and those under it, as a wave while walking. False if either isn't there.
        bool playLayer(u32 id, const char* animation, const char* bone, bool loop, float change);
        void stopLayer(u32 id, float change);
        bool layerPlayed(u32 id) const;
        // Turns a bone, as a head, toward a place; amount 0 turns it back.
        bool lookAt(u32 id, const char* bone, const Vec3& place, float amount);
        // Bends a bone and the one above it so that the bone's end touches a place, as a hand on a ledge or a foot on a
        // step; amount 0 lets it go. False if the bone isn't there or has nothing above it.
        bool reach(u32 id, const char* bone, const Vec3& place, float amount);
        // Goes limp, falling as bodies pinned together, sent off at some speed; or gets up again over some seconds.
        // False if it has no model that bends.
        bool ragdoll(u32 id, bool on, float mass, const Vec3& push, float change);
        bool ragdolled(u32 id) const;
        // Makes it a sheet of cloth, so wide and so high, of columns by rows of points: hanging down from where it is,
        // across its own x, falling, blown by the wind, kept out of what has a collider and of the land, and pushing
        // what moves a little. pins: "top", "left", "corners" or "none". weight is kilograms a square metre. False if
        // there is no room.
        bool cloth(u32 id, u32 columns, u32 rows, float width, float height, const char* pins, float weight);
        // Holds one of its points where it is now, moving with an entity (0: the cloth's own, so that moving it moves
        // what is pinned), or lets it go. False if it isn't cloth or there is no such point.
        bool pinCloth(u32 id, u32 column, u32 row, u32 to, bool on);
        bool isCloth(u32 id) const;
        // Makes it soft: a ball or a box of points over its skin, so big across each way, of mass kilograms, falling,
        // bouncing and wobbling, kept apart by springs (stiffness 0 to 1, how much they and its shape hold it), filled
        // to pressure times its volume, kept out of what has a collider, the land and other soft things, and pushing
        // what moves. detail is squares along each edge (2 to 12). It moves its entity as it goes. False if there is no room.
        bool softBody(u32 id, bool ball, const Vec3& size, float mass, float stiffness, float pressure, u32 detail);
        // Changes how its points move, metres a second: those within reach of a place, less further out (reach 0: all).
        bool pushSoft(u32 id, const Vec3& place, const Vec3& velocity, float reach);
        bool isSoft(u32 id) const;
        // A picture laid over whatever is drawn at a place, facing a way (the surface's), so big across and turned by
        // degrees: what doesn't bend there, the land and the ground, cut to a square. Its own entity, or 0 if there is
        // nothing there. Past the limit, the oldest goes.
        u32 decal(Asset* picture, const Vec3& place, const Vec3& facing, float size, float degrees, const gpu::Color& color);
        u32 decalLimit() const { return m_decalLimit; }
        // How each view is finished, where the GPU can: see gpu::SpaceLook.
        gpu::SpaceLook& look() { return m_look; }
        void setExposureSpeed(float speed) { m_exposureSpeed = speed > 0 ? speed : 0.01f; }
        bool seesDepth() const { return m_solids && m_solids->device() && m_solids->device()->seesDepth(); }
        bool hazes() const { return m_solids && m_solids->device() && m_solids->device()->hazes(); }
        bool copiesAtOnce() const { return m_solids && m_solids->device() && m_solids->device()->copiesAtOnce(); }
        void setDecalLimit(u32 limit) { m_decalLimit = limit; }
        Moves* moves(u32 id);   // made if it isn't there
        void pendingAnimation(u32 id, const char* name);
        Vec3 worldPlace(u32 id) const;
        // Makes it move with one of the parent's model's bones, by name: a sword in a hand, a hat on a head. Its place,
        // turn and size are then from that bone. An empty name follows the parent as attach does.
        bool attachToBone(u32 id, u32 parent, const char* bone);
        u32 boneCount(u32 id);
        const char* boneName(u32 id, u32 index);
        // Its model's morph targets, by name: each name once, though a mesh of several materials has it for each.
        u32 morphCount(u32 id);
        const char* morphName(u32 id, u32 index);
        // Holds every morph of that name at a weight, over what the animations say. False if there is none.
        bool holdMorph(u32 id, const char* name, float weight);
        // Lets one go back to the animations, or every one for nullptr.
        void releaseMorph(u32 id, const char* name);
        // Its weight now; 0 if it isn't there.
        float morphWeight(u32 id, const char* name);
        void removed(u32 index);
        void transform(u32 index);
        bool bonePose(u32 owner, Spatial& s, Mat4& out);

        // --- Particles: the world's styles, in metres ---

        // Thrown along a direction, as widely as the style spreads them. False for a style that isn't there.
        bool burst(const char* style, const Vec3& place, u32 count, const Vec3& aim);
        bool emit(u32 id, const char* style, float rate);
        u32 particles() const { return m_particles.count(); }
        // They are kept in m_particles (see particles3.h); these hand on to it.
        void clearParticles() { m_particles.clear(m_solids ? m_solids->device() : nullptr); }
        // Whether a style's particles are on the GPU: asked for, and the GPU can.
        bool onGpu(u32 style) { return m_particles.onGpu(m_world, style, m_solids ? m_solids->device() : nullptr); }

        // --- Light brighter than white: drawn so, then brought back for the screen, where the GPU can ---
        void setHdr(bool on) { m_hdr = on; }
        bool hdr() const { return m_hdr; }
        // Traced by rays where the GPU can: shadows from the sun and every light, and with reflections, what shiny
        // things show of the rest.
        void setRays(bool on) { m_rays = on; }
        bool rays() const { return m_rays; }
        void setRayReflections(bool on) { m_rayReflections = on; }
        bool rayReflections() const { return m_rayReflections; }
        // Soft shadows and the dark of corners, with rays: see gpu::View.
        void setRaySamples(u32 n) { m_raySamples = n < 1 ? 1 : n > 16 ? 16 : n; }
        u32 raySamples() const { return m_raySamples; }
        void setRaySunSize(float degrees) { m_raySunSize = degrees < 0 ? 0 : degrees > 20 ? 20 : degrees; }
        float raySunSize() const { return m_raySunSize; }
        void setRayLightSize(float metres) { m_rayLightSize = metres < 0 ? 0 : metres; }
        float rayLightSize() const { return m_rayLightSize; }
        void setRayOcclusion(float metres) { m_rayOcclusion = metres < 0 ? 0 : metres; }
        float rayOcclusion() const { return m_rayOcclusion; }
        // Whether the last view drawn was traced by rays.
        bool traced() const { return m_traced; }
        gpu::Hdr& hdrLook() { return m_hdrLook; }

        // --- Light probes: the light from all round, found at places over a box of the world, lights what is near them ---
        // Starts finding it, every spacing metres over size round middle: a few each frame as the space is drawn, then
        // all again lit by what was found, for light that bounces twice. Those already found light things meanwhile.
        // False if there would be none, or too many (LightProbes::kMost).
        bool bakeLight(const Vec3& middle, const Vec3& size, float spacing);
        bool lightBaking() const { return m_bakePass != 0; }
        // How far the last bake has gone, 0 to 1; 1 when there is none going.
        float lightBaked() const;
        // What was found, as JSON text, to keep; and that again. Empty, and false, if there is none.
        std::string lightProbes() const { return m_probes.text(); }
        bool setLightProbes(const std::string& text);
        void forgetLight();
        u32 lightProbeCount() const { return m_probes.count(); }
        // Keeps finding it again as the frames go, in place, each probe once every seconds (no more than perFrame a frame,
        // up to 16), lit by what was found before: for light that changes, the sun going round or a door opening. Each
        // reflection box's picture is taken again after each time round. False, and none, if there are no probes; 0
        // seconds stops.
        bool relight(float seconds, u32 perFrame = 16);
        bool relighting() const { return m_relightSeconds > 0; }
        // Off: things are lit by the sky and the ground as before, and the probes are kept.
        void setLightProbesOn(bool on) { m_probesOn = on; }
        bool lightProbesOn() const { return m_probesOn; }
        // Where the GPU can (on Windows, Linux and macOS), each pixel is lit by the probes round it, not each thing by
        // those round its middle. Off: each thing, as everywhere else. On at first.
        void setLightProbesEachPixel(bool on) { m_probesEachPixel = on; }
        bool lightProbesEachPixel() const { return m_probesEachPixel; }
        // Whether the last view's pixels were lit so.
        bool lightProbesByPixel() const { return m_probeVolume && m_probesEachPixel && m_probesOn; }
        // The light all round a place, as things there are lit: false where no probe reaches.
        bool lightAt(const Vec3& place, gpu::Color (&out)[6]) const { return m_probes.at(place, out); }

        // --- Reflection boxes: what shines inside a box shows a picture all round, taken from a place in it ---
        // Where the GPU shows them (canReflect: not the Xboxes), things lit physically within the box from low to high show
        // the box's picture in place of the sky, as if on its walls, so a room is seen where it is. Without a picture,
        // it is taken from from, of the space as drawn, in a frame soon (after any light being found). Up to
        // kReflectionBoxes; -1 if there are already that many, or the box is empty. Where boxes overlap, the smallest.
        static constexpr u32 kReflectionBoxes = 16;
        static constexpr u32 kReflectionWidth = 256;   // a picture taken: twice as wide as high
        int addReflectionBox(const Vec3& low, const Vec3& high, const Vec3& from, const u8* rgba = nullptr, u32 width = 0, u32 height = 0);
        // Every box's picture taken again, but those given.
        void retakeReflections();
        bool reflectionsTaking() const;
        void forgetReflections();
        u32 reflectionBoxCount() const { return m_reflectionCount; }
        // A box's picture, to keep: false if there is none yet.
        bool reflectionPixels(u32 box, const u8*& rgba, u32& width, u32& height) const;
        // Off: what shines shows the sky as before, and the boxes are kept.
        void setReflectionBoxesOn(bool on) { m_reflectionsOn = on; }
        bool reflectionBoxesOn() const { return m_reflectionsOn; }
        // Whether this GPU shows them; where it doesn't, no pictures are taken.
        bool canReflect() const { return m_solids && m_solids->device() && m_solids->device()->reflectionBoxes(); }

        // --- Sound ---

        // A voice that gets quieter with distance and comes from where it is: from an entity, or a place.
        void follow(Voice voice, u32 entity, const Vec3& place, float volume, float range, float pitch = 1);
        // How loud and how far to one side it would be.
        void hear(const Vec3& place, float volume, float range, float& gain, float& pan, float* nearest = nullptr) const;
        // What a voice heard in space was last bent to, by Doppler; 0 if it isn't one.
        float pitchOf(Voice voice) const
        {
            for (const Heard& h : m_heard)
            {
                if (h.voice.value == voice.value)
                {
                    return h.bent;
                }
            }
            return 0;
        }

        // --- Surroundings ---

        // Orthographic, so many metres seen from top to bottom with nothing smaller for being farther; 0 for perspective.
        void setOrthographic(float height) { m_ortho = height > 0 ? height : 0; }
        float orthographic() const { return m_ortho; }
        // The camera rolled about the way it looks, in degrees, clockwise as it sees.
        void setRoll(float degrees) { m_roll = degrees; }
        float roll() const { return m_roll; }
        // Which way is up for the camera, before it is rolled: +y at first; away from a planet's middle, on one.
        void setCameraUp(const Vec3& up) { m_cameraUp = up.dot(up) > 1e-8f ? up.normalized() : Vec3(0, 1, 0); }
        Vec3 cameraUp() const { return m_cameraUp; }
        // Where a ray through a place on the screen starts: the eye, or in orthographic, on the picture.
        Vec3 rayStart(const Vec2& screen) const;
        void setCamera(const Vec3& from, const Vec3& to, float angle) { m_from = from; m_to = to; m_focusTo[m_focusCount < 4 ? m_focusCount : 3] = to; m_focus[m_focusCount < 4 ? m_focusCount++ : 3] = from; m_angle = angle < 5 ? 5 : angle > 150 ? 150 : angle; }
        void setSun(const Vec3& direction, const gpu::Color& color) { m_sun = direction.normalized(); m_sunColor = color; }
        void setAmbient(const gpu::Color& sky, const gpu::Color& ground) { m_ambientSky = sky; m_ambientGround = ground; }
        const gpu::Color& ambientSky() const { return m_ambientSky; }
        const gpu::Color& ambientGround() const { return m_ambientGround; }
        void setSky(const gpu::Color& top, const gpu::Color& horizon) { m_skyTop = top; m_skyHorizon = horizon; m_hasSky = true; }
        void setFog(const gpu::Color& color, float start, float end) { m_fog = color; m_fogStart = start; m_fogEnd = end; }
        // Air that light shows in: how thick, a metre, at a height and below (0: none), how fast it thins above it, a
        // metre, and the colour it scatters. Where the GPU can't, fog of its colour, if there is no fog of the scene's own.
        void setHaze(float thickness, const gpu::Color& color, float height, float thinning)
        {
            m_haze = thickness > 0 ? thickness : 0;
            m_hazeColor = color;
            m_hazeHeight = height;
            m_hazeThinning = thinning > 0 ? thinning : 0;
        }
        float haze() const { return m_haze; }
        // How much more of the light goes on ahead than back, 0 to 0.95; steps along each pixel's way, 4 to 64; how far
        // over the sky, in metres.
        void setHazeAhead(float ahead) { m_hazeAhead = ahead < 0 ? 0 : ahead > 0.95f ? 0.95f : ahead; }
        float hazeAhead() const { return m_hazeAhead; }
        void setHazeSteps(u32 steps) { m_hazeSteps = steps < 4 ? 4 : steps > 64 ? 64 : steps; }
        u32 hazeSteps() const { return m_hazeSteps; }
        void setHazeReach(float metres) { m_hazeReach = metres > 1 ? metres : 1; }
        float hazeReach() const { return m_hazeReach; }
        // Everything blurred along the way it moves across the screen as the camera moves: 1 as much as it moved in a
        // frame, 0 (as at first) not at all. Where the GPU sees depth, for a view of the whole screen.
        void setMotionBlur(float amount) { m_motionBlur = amount < 0 ? 0 : amount > 4 ? 4 : amount; }
        // Whether smoothing over time and motion blur follow what moves by itself, as well as the camera: up to
        // kMovers things on the screen at once, each as it moved as a whole.
        void setObjectMotion(bool on) { m_objectMotion = on; }
        bool objectMotion() const { return m_objectMotion; }
        float motionBlur() const { return m_motionBlur; }
        // Only edges, to see how things are made.
        // Tufts of a model over the land near the camera, where it is green: so many to a square metre, out to a
        // distance. None without a model.
        void setGrass(Asset* tuft, float perSquareMetre, float distance);
        u32 grassCells() const { return m_grass.count(); }
        // Further than this, things that ask for it are drawn as a picture of themselves; 0: never.
        void setImpostors(float distance) { m_impostorFar = distance > 0 ? distance : 0; }
        float impostors() const { return m_impostorFar; }
        // Whether each copy has a level of detail of its own, and is left out when too small to see, as an entity is.
        // Off: every copy at its entity's level, and all of them drawn.
        void setCopyDetail(bool on) { m_copyDetail = on; }
        bool copyDetail() const { return m_copyDetail; }
        void setImpostor(u32 id, bool on);
        void setSprite(u32 id, Asset* sheet, u32 angles, u32 frames);
        void setSpriteFrame(u32 id, u32 frame);
        // Where things can walk, in squares over a part of the world: what is under each, from above, of the
        // groups given; a step between squares no higher than a climb. Up to 256 squares a side.
        bool navigate(const Vec3& middle, float size, float cell, float climb, u32 groups, u32 floors = 1, float headroom = 1.8f);
        // The squares are kept in m_nav (see nav_grid.h); these hand on to it.
        void clearNav() { m_nav.clear(); }
        bool hasNav() const { return m_nav.has(); }
        // The way from one place to another, straightened, from where it starts. False if the end can't be
        // reached: then as near as it can get.
        bool findPath(const Vec3& from, const Vec3& to, GrowArray<Vec3>& out) { return m_nav.findPath(from, to, out); }
        bool walkable(const Vec3& at) const { return m_nav.walkable(at); }
        bool nearestWalkable(const Vec3& at, Vec3& out) const { return m_nav.nearestWalkable(at, out); }
        // Mist that can be walked into, in a box: its colour's alpha is how thick, swirl how fast it drifts, and grain how
        // many metres its billows are. An id for moving or taking it away; 0 if there is no room.
        // They are kept in m_mists (see mists.h); these hand on to it.
        u32 addMist(const Vec3& middle, const Vec3& size, const gpu::Color& color, float thickness, float swirl, float grain)
        {
            return m_mists.add(middle, size, color, thickness, swirl, grain);
        }
        bool moveMist(u32 id, const Vec3& middle) { return m_mists.move(id, middle); }
        void removeMist(u32 id) { m_mists.remove(id, m_solids ? m_solids->device() : nullptr); }
        void clearMists() { m_mists.clear(m_solids ? m_solids->device() : nullptr); }
        u32 mists() const { return m_mists.count(); }
        // Pictures drawn instead of things, last frame.
        u32 cardsDrawn() const { return m_cardsDrawn; }
        // Which way the wind blows, and how hard: 1 is a breeze.
        void setWind(const Vec3& wind) { m_wind = wind; }
        Vec3 wind() const { return m_wind; }
        void setLines(bool lines) { m_lines = lines; }
        bool lines() const { return m_lines; }
        void setShadows(float strength, float distance) { m_shadowStrength = strength; m_shadowDistance = distance; }
        // Many lights: up to gpu::kLights in a view, each pixel lit by those that reach its part of it, where the GPU
        // can; else the nearest few, each thing by its strongest. More lights' shadows: how many more lights cast them,
        // in tiles, where the GPU has them.
        void setManyLights(bool on) { m_manyLights = on; }
        bool manyLights() const { return m_manyLights; }
        void setMoreShadows(u32 lights) { m_moreShadows = lights > gpu::kShadowTiles ? gpu::kShadowTiles : lights; }
        u32 moreShadows() const { return m_moreShadows; }
        // The last view drawn: its lights, the parts of it they reach, their shadows' tiles.
        const gpu::View& lastView() const { return m_lastView; }
        void setFar(float distance) { m_far = distance < 1 ? 1 : distance; }
        void setGravity(const Vec3& gravity) { m_gravity = gravity; }
        Vec3 gravity() const { return m_gravity; }
        void setGround(float height) { m_hasGround = true; m_ground = height; }
        // A picture all round, instead of the sky's colours. nullptr for none.
        void setSkyPicture(Asset* texture);
        // The shallow colour is the one given, and the deep one a darker, clearer-less copy of it, until waterColors.
        void setWater(float height, const gpu::Color& color) { m_waters.set(height, color); }
        // How it moves: how high the waves are, how long, how fast, and how sharp their crests (0 round, 1 pointed).
        void setWaterWaves(float height, float length, float speed, float choppy) { m_waters.setWaves(height, length, speed, choppy); }
        void setWaterColors(const gpu::Color& shallow, const gpu::Color& deep) { m_waters.setColors(shallow, deep); }
        // White where it meets the land, and on the tops of waves.
        void setWaterFoam(float shore, float crests) { m_waters.setFoam(shore, crests); }
        // Flat colours in bands, and a hard line of foam, for a drawn look.
        void setWaterCartoon(bool on) { m_waters.setCartoon(on); }
        // An open ocean of waves of every length the wind makes, or 0 wind for the four trains.
        void setWaterOcean(float wind, float direction, float choppy) { m_waters.setOcean(wind, direction, choppy); }
        // The water's height at a place, as last drawn, and which way it faces; below -9e5 if there is none.
        float waterHeight(float x, float z, Vec3* normal = nullptr) const { return m_waters.heightAt(x, z, normal); }

        // --- Land ---

        // Hills from a number: squares each way (a multiple of 32, up to 256), metres to a square. An island
        // goes down all round, to below 0.
        // Land as a picture says, its brightness as how high, from nothing to so many metres: a pixel to each square,
        // up to 256 each way, its middle at the middle. False if there is no room.
        bool makeLandFrom(const u8* rgba, u32 width, u32 height, float spacing, float tall);
        bool makeLand(u32 seed, u32 squares, float spacing, float height, float roughness, bool island);
        // The same without end: regions of 32 squares are made as the camera comes near, and go as it
        // leaves. Reach is how many regions away.
        bool makeEndlessLand(u32 seed, float spacing, float height, float roughness, u32 reach);
        // Land without end that a game works out itself, as a planet's: for each region, the source is given the place
        // of its first corner, the metres between corners and how many corners a side, and fills their heights, row
        // by row; and their colours too, setting colored, or the land's own colours by height are used. letGo is
        // called once it is no longer needed. It is asked on this thread, a region at a time.
        using LandSource = bool (*)(void* user, float x, float z, float spacing, u32 across, float* heights, gpu::Color* colors, bool& colored);
        bool makeSourcedLand(LandSource source, void* user, void (*letGo)(void*), float spacing, u32 reach);
        // What has come or gone since it was last asked. False when there is no more.
        bool nextRegion(int& x, int& z, bool& arrived);
        float regionSize() const { return static_cast<float>(kChunk) * m_shape.spacing; }
        u32 regions() const { return m_chunks.count(); }
        u32 regionsWaiting() const { return m_regionsWaiting; }
        bool streaming() const { return m_landOn && m_shape.squares == 0; }
        // Something that goes when the region it is in does.
        void setStreamed(u32 id, bool streamed);
        // Entities from a file, at a place. How many, or -1 with the world's error set.
        int load(const char* path, const char* folder, const Vec3& at, bool streamed);
        // The same, of what has been read already.
        int load(const char* path, const FileData& file, const char* folder, const Vec3& at, bool streamed);
        // One thing, as a file has them. 0 if there is something wrong with it.
        u32 make(JsonTree::Value json, const char* folder, const Vec3& at);
        // Levels the land towards a height around a place.
        void flatten(float x, float z, float radius, float level);
        // By hand, on any land: more in the middle of the radius than at its edge. False where
        // there is none. Over what flatten() did.
        bool raise(float x, float z, float radius, float by);
        bool smooth(float x, float z, float radius, float amount);
        bool level(float x, float z, float radius, float height, float amount);
        // A colour that is clear takes paint away.
        bool paint(float x, float z, float radius, const gpu::Color& color, float amount);
        // Opens the land, or closes it again: what is under it can be reached. Squares whose middles are within.
        bool hole(float x, float z, float radius, bool open);
        // Nothing that moves leaves the land by its sides.
        void setEdges(bool edges) { m_edges = edges; }
        bool edges() const { return m_edges; }
        // All of that, as text, by region. Empty if there is none.
        std::string landEdits() const { return m_landEdits.text(); }
        bool setLandEdits(const std::string& text);
        void setLandColors(const gpu::Color& low, const gpu::Color& middle, const gpu::Color& high, const gpu::Color& steep, float lowHeight, float highHeight);
        bool hasLand() const { return m_landOn; }
        // Of the land or the ground; far below if there is neither.
        float heightAt(float x, float z) const;
        // The land's colour there, as it is drawn: by height, from its source, or painted.
        gpu::Color groundColor(float x, float z) const;
        Vec3 normalAt(float x, float z) const;
        float landSize() const { return static_cast<float>(m_shape.squares) * m_shape.spacing; }

        // --- Blocks ---

        // A world of blocks, from a corner, so many each way (up to 1024 across and 256 high), each so many
        // metres. Empty until filled. Things stand on them, and lines meet them, as they do the land.
        // They are kept in m_voxels (see voxels.h); these hand on to it, and say when the land has changed.
        bool makeVoxels(const Vec3& origin, u32 sizeX, u32 sizeY, u32 sizeZ, float cell)
        {
            clearVoxels();
            if (!m_voxels.make(origin, sizeX, sizeY, sizeZ, cell))
            {
                return false;
            }
            m_landChanges++;
            return true;
        }
        // A planet: see planet.h. Gone when the screen changes.
        Planet& planet() { return m_planet; }
        const Planet& planet() const { return m_planet; }
        void makePlanet(u32 seed, float radius, float height, float sea) { m_planet.make(m_solids ? m_solids->device() : nullptr, seed, radius, height, sea); }
        void clearPlanet() { m_planet.clear(m_solids ? m_solids->device() : nullptr); }
        // A picture of the whole planet, twice as wide as high (longitude across, latitude down, in its own frame),
        // whose colours glow where it is night: its cities' lights. Held; null for none.
        void setPlanetLights(Asset* picture, float brightness);
        void clearVoxels()
        {
            m_voxels.clear(m_solids ? m_solids->device() : nullptr);
            m_landChanges++;
        }
        bool hasVoxels() const { return m_voxels.has(); }
        // 0 is nothing; 1 to 255 are kinds, coloured by voxelColor.
        u8 voxel(int x, int y, int z) const { return m_voxels.voxel(x, y, z); }
        bool setVoxel(int x, int y, int z, u32 type)
        {
            if (!m_voxels.set(x, y, z, type))
            {
                return false;
            }
            m_landChanges++;
            return true;
        }
        // Corners included. How many changed.
        u32 fillVoxels(int x0, int y0, int z0, int x1, int y1, int z1, u32 type)
        {
            const u32 changed = m_voxels.fill(x0, y0, z0, x1, y1, z1, type);
            if (changed)
            {
                m_landChanges++;
            }
            return changed;
        }
        // Those whose middles are within, in metres: 0 digs a hole, anything else builds.
        u32 voxelBall(const Vec3& middle, float radius, u32 type)
        {
            const u32 changed = m_voxels.ball(middle, radius, type);
            if (changed)
            {
                m_landChanges++;
            }
            return changed;
        }
        // Hills of grass and earth on stone, sand by the sea and snow on the tops, and hollows under them.
        void voxelHills(u32 seed, float height, float roughness, int sea, float caves)
        {
            if (m_voxels.has())
            {
                m_voxels.hills(seed, height, roughness, sea, caves);
                m_landChanges++;
            }
        }
        void setVoxelColor(u32 type, const gpu::Color& top, const gpu::Color& side) { m_voxels.setColor(type, top, side); }
        // The highest block there, or -1.
        int voxelTop(int x, int z) const { return m_voxels.highest(x, z); }
        Vec3 voxelCell(const Vec3& at) const { return m_voxels.cellOf(at); }
        Vec3 voxelPlace(int x, int y, int z) const { return m_voxels.place(x, y, z); }
        float voxelSize() const { return m_voxels.cellSize(); }
        // The first block on a line, which way the face it meets looks, and where.
        bool voxelRay(const Vec3& from, const Vec3& to, Vec3& cell, Vec3& face, Vec3& hit) const { return m_voxels.line(from, to, cell, face, hit); }
        u32 voxelChunks() const { return m_voxels.chunks(); }
        u32 voxelsWaiting() const { return m_voxels.waiting(); }

        // --- Shapes by their distance ---

        // They are kept in m_fields (see fields.h); these hand on to it.
        gpu::Field& field() { return m_fields.field(); }
        // Their distance, as the GPU works it out.
        static float fieldDistance(const gpu::Field& field, const Vec3& at, gpu::Color* color) { return Fields::distance(field, at, color); }
        // The same as triangles, for a GPU that can't, and for tests. Cells along each side of a cube.
        static void fieldMesh(const gpu::Field& field, const Vec3& middle, float half, u32 cells, MeshData& out) { Fields::mesh(field, middle, half, cells, out); }

        // --- Questions ---

        // The land counts as group 0, and has no id.
        bool raycast(const Vec3& from, const Vec3& to, u32 groups, u32 except, u32& id, Vec3& hit, Vec3& normal) const;
        // A ball moved along a line: where its middle is when it first touches something, which way that faces, and
        // what it is (0 for the land or the ground).
        bool sweep(const Vec3& from, const Vec3& to, float radius, u32 groups, u32 except, u32& id, Vec3& at, Vec3& normal) const;

        // --- Joints between bodies: b may be 0, for the world itself. Each needs colliders. ---
        enum class JointKind : u8 { Pin, Hinge, Rope, Spring };
        // Held together at a place, free to turn about it; swinging no more than so many radians from how a sits on b
        // now, if swing isn't 0.
        bool pin(u32 a, u32 b, const Vec3& at, float swing = 0);
        // The same, turning only about an axis, as a door or a wheel does; between low and high radians from how it is
        // now, if low is less than high.
        bool hinge(u32 a, u32 b, const Vec3& at, const Vec3& axis, float low = 0, float high = 0);
        // No further apart than a length, between a place on each; a length below 0 is as far apart as they are now.
        bool rope(u32 a, u32 b, const Vec3& atA, const Vec3& atB, float length);
        // Pulled towards a length and pushed away from it, by stiffness (newtons a metre) and slowed by damping.
        bool spring(u32 a, u32 b, const Vec3& atA, const Vec3& atB, float stiffness, float damping, float length);
        // Every joint that one is in.
        void unjoin(u32 id);
        u32 joints() const { return m_joints3.count(); }
        u32 countGroup(u32 group) const;
        void push(u32 id, const Vec3& impulse, const Vec3* at);
        template <typename Fn>
        void within(const Vec3& place, float radius, u32 groups, Fn fn) const
        {
            for (const Collider3& c : m_colliders)
            {
                if ((groups & (1u << c.group)) && visibleCollider(c) && touchesSphere(c, place, radius))
                {
                    fn(idOf(c.owner));
                }
            }
        }
        bool touching(u32 a, u32 b) const;
        // In design units. False if it is behind the camera.
        bool toScreen(const Vec3& place, Vec2& out) const;
        // From the camera through a place on the screen.
        Vec3 rayThrough(const Vec2& screen) const;
        Vec3 cameraPlace() const { return m_from; }

        // --- Every step, and every frame ---

        void update(float dt);
        // Adds pairs of ids of what touches and wants to know.
        void collectPairs(GrowArray<u64>& pairs);
        // Into part of the canvas, in design units; none for all of it.
        void draw(Canvas& canvas, float x, float y, float w, float h);
        const SpaceStats& stats() const { return m_stats; }

    private:
        static constexpr u32 kNone = 0xFFFFFFFF;
        static constexpr u32 kChunk = 32;      // squares along a side
        static constexpr u32 kRow = kChunk + 3;
        static constexpr u32 kChunkDetails = 3;

        // What was done by hand, by region, made when something first is: kept in m_landEdits (see land_edits.h).
        using Edit = LandEdits::Edit;

        // A region of the land.
        struct Chunk
        {
            int x, z;
            float* heights;        // (kChunk + 3) squared: one beyond each edge, for the slopes
            gpu::Mesh mesh;
            float low, high;
            bool changed;
            gpu::Color* colors;    // as heights, where the land's source gave its own; else null
        };


        struct RegionEvent
        {
            int x, z;
            bool arrived;
        };

        // Something heard from a place.
        struct Heard
        {
            Voice voice;
            u32 entity;
            Vec3 place;
            float volume, range;
            float gain, pan;   // as last told
            float pitch;       // its own, before Doppler
            float far;         // from the nearest ear, last time; below 0 before that
            float bent;        // the pitch last told
        };

        // A sound that an entity makes, over and over, once it has arrived and there is a voice for it.
        struct Waiting
        {
            Asset* sound;
            u32 entity;
            float volume, range;
        };

        using Frustum = nx::Frustum;

        struct Item
        {
            float key;
            u32 index;
        };

        // A body as the solver sees it.
        struct Rigid
        {
            u32 entity;        // index, or kNone
            u32 together;      // a ragdoll's: its owner, whose bodies don't touch each other
            u32 body;          // or kNone for something that doesn't move
            Shape3 shape;
            Vec3 place, velocity, spin;
            Quat turn;
            Vec3 half;
            Vec3 axes[3];
            const ModelData* model;
            const HullSet* hulls;
            Vec3 size;         // a shell's or a hull's
            float inverseMass;
            Vec3 inverseInertia;  // along its own axes
            float friction, bounce;
            Vec3 low, high;
            bool onGround, still;
            u32 touching;
        };

        struct Box3
        {
            Vec3 low, high;
        };

        struct Contact
        {
            Vec3 place, normal;   // from a to b
            float depth;
            float normalImpulse, tangentImpulse[2];
            bool edge;
            // This step's.
            Vec3 fromA, fromB, tangents[2];
            float normalMass, tangentMass[2], bias;
        };

        struct Touch
        {
            u64 key;
            u32 a, b;             // b may be kLand
            u32 count;
            float friction, bounce;
            Contact contacts[4];
        };

        static constexpr u32 kLand = 0xFFFFFFFE;

        template <typename T>
        T* get(GrowArray<T>& parts, u32 kind, u32 id);
        template <typename T>
        T* getOrAdd(GrowArray<T>& parts, u32 kind, u32 id, const T& fresh);
        template <typename T>
        void removePart(GrowArray<T>& parts, u32 kind, u32 index);
        void freeAppearance(Appearance& a);

        bool touchesSphere(const Collider3& c, const Vec3& place, float radius) const;

        // space.cpp
        void animate(float dt);
        bool bend(Appearance& a);
        // Every bone of its model now, ready for the vertices.
        void poseOf(const Appearance& a, Mat4* out) const;
        void posed(const Appearance& a, BonePose* out) const;
        // Each morph's weight now, from the animations and what script holds: room for the model's morphs.
        void shapesOf(const Appearance& a, float* out) const;
        void sampleTrackShapes(const Appearance& a, int animation, float time, float* out, bool* touched) const;
        void ragdollPose(const Appearance& a, BonePose* bones) const;
        void reachWith(const Appearance& a, BonePose* bones, u32 lower, const Vec3& place, float amount) const;
        void followRagdoll(Appearance& a);
        void dropRagdoll(Appearance& a);
        void sampleTrack(const Appearance& a, int animation, float time, BonePose* out) const;
        float trackLength(const Appearance& a, int animation) const;
        int rootOf(const Appearance& a, int animation) const;
        Vec3 travelled(const Appearance& a, int animation, float from, float to, bool wrapped) const;
        void advance(const Appearance& a, int animation, float& time, float dt, bool loop) const;
        void drawAppearance(const Appearance& a, u32 detail, const gpu::View& view, bool shadow, bool see);
        void pickLights(const gpu::View& view, const Vec3& middle, float radius, gpu::MeshDraw& draw) const;
        // A ball round what it shows, all its copies if it has them, and round one alone.
        void boundsOf(const Appearance& a, const Mat4& world, Vec3& middle, float& radius) const;
        void oneBounds(const Appearance& a, const Mat4& world, Vec3& middle, float& radius) const;
        // A draw of it: once, or at each of its copies in view.
        void drawEach(const Appearance& a, const gpu::MeshDraw& draw, bool shadow, const ModelPart* part, u32 detail);
        Frustum m_seeing = {};
        bool m_seeingSet = false;
        float m_seeingTall = 1;
        u32 m_drawStamp = 0;
        // While shadows are drawn: what they fall round, and how far; copies beyond it are left out.
        Vec3 m_shadowFocus;
        float m_shadowReach = 0;
        // How big on the picture (radius over half its height) something must be for each finer level of detail.
        static constexpr float kDetailEnough[2] = { 0.16f, 0.05f };
        void drawBlobs(const gpu::View& view, const Frustum& frustum);
        void emitParticles(float dt);
        void moveParticles(float dt) { m_particles.move(m_world, m_gravity, dt); }
        void drawParticles(const gpu::View& view);
        gpu::Color dayLight() const;
        void stepSwarms(gpu::Device& device) { m_particles.stepSwarms(device, m_world, m_gravity, dayLight(), m_time); }
        void drawSwarms(gpu::Device& device) { m_particles.drawSwarms(device, m_world, m_gravity, dayLight()); }
        // Colliders and where things can walk, drawn as lines over the view.
        void drawOverlays();
        // A few probes' views drawn and what they see found, as part of a frame.
        void bakeStep(Canvas& canvas);
        void listen(float dt);
        void startSounds();

        // land.cpp
        void buildChunk(Chunk& chunk);
        float generate(int x, int z) const;
        void letGoOfSource();
        float corner(int x, int z) const;
        bool addChunk(int x, int z);
        void fillChunk(Chunk& chunk);
        void removeChunk(u32 index);
        const Chunk* chunkAt(int x, int z) const;
        void stream();
        void startLand(u32 seed, float spacing, float height, float roughness);
        bool readThing(JsonTree::Value json, const Vec3& at, bool streamed, const char* file, u32& id);
        void drawLand(const gpu::View& view, const Frustum& frustum, bool shadow);
        void traceLand();
        void drawWater(const gpu::View& view);
        // cards.cpp: grass, and pictures that face the camera.
        struct GrassCell
        {
            int x, z;
            u8 tier;
            bool keep;
            gpu::Mesh mesh;
            u32 indices;
            float low, high;
        };
        struct Impostor
        {
            Asset* model;      // held
            gpu::Texture texture;
            float half, low, high;
            u32 seen;          // m_impostorTick when last drawn
        };
        struct CardBatch
        {
            gpu::Texture texture;
            float glow;
            gpu::Mesh mesh;
            bool used;
        };
        struct Card
        {
            u32 batch;
            gpu::MeshVertex v[4];
        };
        void drawGrass(const gpu::View& view, const Frustum& frustum);
        bool buildGrass(GrassCell& cell);
        // The land there changed: its grass is made again, a few squares a frame.
        void grassChanged(float fromX, float fromZ, float toX, float toZ);
        void drawMists(const gpu::View& view, const Frustum& frustum)
        {
            if (!m_lines && m_solids)
            {
                m_mists.draw(*m_solids->device(), view, frustum, m_wind, m_time);
            }
        }
        // voxels.cpp: what of the blocks needs the view or the solver.
        void drawVoxels(const gpu::View& view, const Frustum& frustum, bool shadow);
        void traceVoxels();
        u32 touchVoxels(const Rigid& a, Contact (&contacts)[4]) const;
        float rayVoxels(const Vec3& from, const Vec3& way, int (&cell)[3], Vec3& normal) const { return m_voxels.ray(from, way, cell, normal); }
        const Impostor* impostorOf(Asset* model);
        void pruneImpostors();
        bool card(const Appearance& a, const Mat4& world, const gpu::View& view);
        void drawCards(const gpu::View& view);
        void freeCards();
        gpu::Color landColor(float height, const Vec3& normal, float x, float z) const { return m_shape.color(height, normal, x, z); }

        // shell.cpp
        template <typename F>
        static void eachTriangle(const Rigid& shell, const Vec3& low, const Vec3& high, const F& visit);
        static u32 touchShell(const Rigid& a, const Rigid& shell, Contact (&contacts)[4]);
        static void shellTriangles(const Rigid& shell, const Vec3& low, const Vec3& high, void (*visit)(const Vec3 (&)[3], void*), void* data);
        static float rayShell(const Rigid& shell, const Vec3& from, const Vec3& way, float most, Vec3& normal);
        const ModelData* shellModel(u32 owner) const;

        // convex.cpp
        struct HullCache
        {
            const void* source;
            u32 edition;
            u32 points, pieces;
            HullSet* set;
            gpu::Mesh mesh;
            bool used;   // by some collider, while pruning
        };
        static u32 touchHull(const Rigid& a, const Rigid& b, Contact (&contacts)[4]);
        static u32 touchHullTriangles(const Rigid& a, const Rigid& shell, Contact (&contacts)[4]);
        static float rayHull(const Rigid& r, const Vec3& from, const Vec3& way, float most, Vec3& normal);
        static u32 hullCorners(const Rigid& r, Vec3* out, u32 room);
        void hullSource(u32 owner, bool follows, const void*& source, u32& edition) const;
        const HullSet* hullsFor(u32 owner, u32 points, u32 pieces, bool follows) const;
        gpu::Mesh hullMesh(const HullSet* set) const;
        void pruneHulls();
        void freeHulls();

        // sculpt.cpp
        struct Brush
        {
            float x, z, radius;   // in squares
            int fromX, fromZ, toX, toZ;
        };
        bool brush(float x, float z, float radius, Brush& b);
        template <typename F>
        bool change(float x, float z, float radius, const F& by);
        bool moveCorners(int fromX, int fromZ, int toX, int toZ, const float* moved);
        Edit* editAt(int rx, int rz, bool make) { return m_landEdits.at(rx, rz, make); }
        void clearEdits() { m_landEdits.clear(); }
        float sculpted(int x, int z) const { return m_landEdits.sculpted(x, z); }
        const u8* painted(int x, int z) const { return m_landEdits.painted(x, z); }
        bool isHole(int x, int z) const;
        void changeHoles(int fromX, int fromZ, int toX, int toZ);
        void keepIn(Vec3& place, Vec3& velocity, const Vec3& reach, float bounce) const;

        // physics3.cpp
        void physics(float dt);
        void addRigid(const Collider3& c, u32 body);
        void walk(float dt);
        void walkOne(u32 body, float dt);
        static u32 touchPair(const Rigid& a, const Rigid& b, Contact (&contacts)[4]);
        static u32 touchBall(const Vec3& at, float radius, const Rigid& box, Contact& contact);
        static u32 touchBalls(const Vec3& a, float ra, const Vec3& b, float rb, Contact& contact);
        void makeRigid(const Collider3& c, Rigid& r) const;
        void refresh(const Collider3& c) const;
        static void shapeRigid(Rigid& r);
        u32 pushOut(Rigid& r, Body3* b);
        void follow(float dt);
        bool visibleCollider(const Collider3& c) const;
        u32 idOf(u32 index) const;
        static u32 touchBoxes(const Rigid& a, const Rigid& b, Contact (&contacts)[4]);
        u32 touchLand(const Rigid& a, Contact (&contacts)[4]) const;   // and the blocks
        u32 touchHeights(const Rigid& a, Contact (&contacts)[4]) const;
        static Vec3 inertia(const Rigid& r, const Vec3& v);
        void solve(float dt);
        struct Joint3
        {
            JointKind kind;
            u32 a, b;                 // ids; b may be 0
            Vec3 localA, localB;      // in each one's own space; b's is in the world if there is no b
            Vec3 axisA, axisB;        // a hinge's, in each one's own space
            // The same, from each one's middle as the physics has it, once they are first known: steps within a frame
            // move that and not the entity.
            bool known;
            Vec3 bodyA, bodyB, bodyAxisA, bodyAxisB;
            float length, stiffness, damping;
            float cone;               // a pin's: how far A's axis may swing from B's, in radians; 0 for as far as it likes
            float low, high;          // a hinge's: how far it may turn either way, in radians, if low < high
            Vec3 refA, refB, bodyRefA, bodyRefB;   // a hinge's: a way across its axis, in each, to measure the turn by
            float limitBias, limitMass, limitImpulse;
            float limitSide;          // this step: 1 if it has turned too far back, -1 too far on, 0 neither
            // A pin swung past its cone, where A's middle is away from it: that middle pushed back across.
            Vec3 stopWay, stopFromB;
            float stopMass, stopBias, stopImpulse;
            // This step's:
            u32 rigidA, rigidB;
            Vec3 fromA, fromB, axis, across[2];
            float bias[3], mass[3], softness, impulse[3], turnBias[2], turnMass[2], turnImpulse[2];
            bool active;
        };
        bool addJoint(Joint3& joint, const Vec3& atA, const Vec3& atB);
        void prepareJoints(float dt);
        void solveJoints();
        static void pushJoint(Rigid& a, Rigid& b, const Joint3& j, const Vec3& impulse);
        static void turnJoint(Rigid& a, Rigid& b, const Vec3& angular);
        bool overlap(const Collider3& a, const Collider3& b) const;
        void place(const Collider3& c, Vec3& middle, Quat& turn, Vec3& half) const;

        World& m_world;
        Assets& m_assets;
        SolidMeshes* m_solids = nullptr;

        GrowArray<Spatial> m_spatials;
        GrowArray<Appearance> m_appearances;
        GrowArray<Light3> m_lights;
        GrowArray<Collider3> m_colliders;
        GrowArray<HullCache> m_hullCache;
        u32 m_pruneSteps = 0;   // steps since unused hulls were last looked for
        GrowArray<Body3> m_bodies;
        GrowArray<Joint3> m_joints3;
        GrowArray<u32> m_rigidOf;     // each entity's place in m_rigid this step, for joints
        GrowArray<Emitter3> m_emitters;
        Particles3 m_particles;
        bool m_hdr = false;
        bool m_rays = false, m_rayReflections = true, m_traced = false;
        u32 m_raySamples = 4;
        float m_raySunSize = 1.5f, m_rayLightSize = 0.15f, m_rayOcclusion = 0.8f;
        GrowArray<gpu::RayThing> m_rayThings;
        bool traceRays(gpu::Device& device);
        gpu::Hdr m_hdrLook;
        GrowArray<Heard> m_heard;
        GrowArray<Waiting> m_waiting;
        Audio* m_audio = nullptr;

        Vec3 m_from = { 0, 2, 6 }, m_to;
        float m_angle = 60, m_far = 400;
        float m_ortho = 0, m_roll = 0;
        Vec3 m_cameraUp = { 0, 1, 0 };
        bool m_lastOrtho = false;
        Vec3 m_sun = { 0.4f, 0.8f, 0.45f };
        gpu::Color m_sunColor = { 0.9f, 0.86f, 0.78f, 1 };
        gpu::Color m_ambientSky = { 0.38f, 0.44f, 0.55f, 1 }, m_ambientGround = { 0.2f, 0.19f, 0.17f, 1 };
        gpu::Color m_skyTop = { 0.25f, 0.5f, 0.9f, 1 }, m_skyHorizon = { 0.75f, 0.85f, 0.95f, 1 };
        gpu::Color m_fog = { 0.75f, 0.85f, 0.95f, 1 };
        float m_fogStart = 1e6f, m_fogEnd = 2e6f;
        float m_haze = 0, m_hazeHeight = 0, m_hazeThinning = 0, m_hazeAhead = 0.6f, m_hazeReach = 120;
        // Over time: how the last frame saw the world (unnudged), whether that is known and the screen was kept, and
        // which nudge is next.
        float m_motionBlur = 0;
        bool m_objectMotion = false;
        // Where each appearance's middle was last frame, by its index, for what moves by itself.
        struct WasAt
        {
            u32 owner;
            Vec3 middle;
        };
        GrowArray<WasAt> m_wasAt;
        u32 moversFor(const Mat4& seen, const gpu::View& view, gpu::Texture& texture, float& range);
        Mat4 m_seenBefore;
        bool m_seenValid = false, m_keptValid = false;
        // Light probes, those in use and those being found; which pass (0 none, 1, 2) and which probe is next; drawing a
        // probe's views now; and the picture they are drawn into.
        LightProbes m_probes, m_probesNext;
        bool m_probesOn = true, m_baking = false;
        bool m_bakeShadowsKept = false;   // a light probe's views after its first: the sun's shadows are kept
        u32 m_bakePass = 0, m_bakeNext = 0;
        gpu::Texture m_bakeTarget;
        // The probes as a volume, for each pixel; remade when they change.
        gpu::Texture m_probeVolume;
        float m_probeMost = 0;
        bool m_probesEachPixel = true, m_probeVolumeStale = false;
        void makeProbeVolume(gpu::Device& device);
        struct ReflectionBox
        {
            Vec3 low, high, from;
            GrowArray<u8> rgba;       // its picture, top row first; none until taken
            u32 width = 0, height = 0;
            gpu::Texture picture;     // made from rgba when it is drawn
            float mips = 0;
            bool given = false, wanted = false, stale = false;
        };
        ReflectionBox m_reflections[kReflectionBoxes];
        u32 m_reflectionCount = 0;
        bool m_reflectionsOn = true;
        gpu::Texture m_reflectTarget;
        void reflectStep(Canvas& canvas);
        // Those probes' light found as they are now, into those of into: false if this GPU can't.
        bool findLight(Canvas& canvas, LightProbes& into, const u32* probes, u32 count, bool dark);
        // The same in two halves: drawn, and read back and folded in (a frame later, the GPU not waited for).
        bool drawLight(Canvas& canvas, LightProbes& into, const u32* probes, u32 count, bool dark);
        bool readLight(LightProbes& into, const u32* probes, u32 count);
        void relightStep(Canvas& canvas);
        float m_relightSeconds = 0, m_relightOwed = 0;
        u32 m_relightMost = 16, m_relightNext = 0;
        u32 m_relightDrawn = 0, m_relightProbes[16] = {};   // drawn last frame, to be read
        bool m_relightRound = false;                        // and those were the last of a time round
        // Six views from each place, face pixels square, side by side, a row each, into a target face * 6 wide; with
        // no light from all round, if dark. False if it couldn't be drawn into.
        bool drawAround(Canvas& canvas, gpu::Texture target, u32 face, u32 high, const Vec3* places, u32 count, bool dark);
        void makeReflections(gpu::Device& device);
        void pickReflection(const Vec3& middle, gpu::MeshDraw& draw) const;
        u32 m_nudge = 0;
        gpu::Color m_hazeColor = { 1, 1, 1, 1 };
        u32 m_hazeSteps = 24;
        float m_shadowStrength = 0.75f, m_shadowDistance = 40;
        bool m_lines = false, m_edges = false, m_hasSky = false, m_hasGround = false;
        float m_ground = 0;
        Asset* m_skyPicture = nullptr;
        Asset* m_planetLights = nullptr;
        float m_planetLightsBrightness = 1;
        Water m_waters;
        u32 m_landChanges = 0;
        Vec3 m_gravity = { 0, -9.8f, 0 };
        float m_time = 0;
        Vec3 m_wind = { 0.94f, 0, 0.34f };
        Asset* m_grassTuft = nullptr;
        float m_grassDensity = 0, m_grassFar = 30;
        GrowArray<GrassCell> m_grass;
        GrowArray<Impostor> m_impostorList;
        u32 m_impostorTick = 0;   // drawCards so far
        float m_impostorFar = 0;
        bool m_copyDetail = false;
        GrowArray<CardBatch> m_batches;
        GrowArray<Card> m_cards;
        u32 m_cardsDrawn = 0;
        u32 m_animFrame = 0;
        Mists m_mists;
        // Cloth: each sheet's points are a run of m_clothPoints, and its pins hold some of them to entities.
        struct ClothPoint
        {
            Vec3 place, before;
            bool pinned;
        };
        struct Cloth
        {
            u32 owner;             // its entity's id
            u32 columns, rows, first;
            float across, down, weight;
            CustomMesh* mesh;      // held
        };
        struct ClothPin
        {
            u32 cloth;             // its entity's id
            u32 point;             // within the sheet
            u32 to;                // an entity's id, whose own space local is in
            Vec3 local;
        };
        GrowArray<Cloth> m_cloths;
        GrowArray<ClothPoint> m_clothPoints;
        GrowArray<ClothPin> m_clothPins;
        void moveCloths(float dt);
        void removeCloth(u32 index);
        Cloth* findCloth(u32 id);
        bool clothFrame(u32 id, Mat4& world);
        void touchables(const Vec3& low, const Vec3& high, u32 skip, GrowArray<touch::Touchable, MemTag::General>& out);
        // Soft bodies, each its own.
        GrowArray<SoftBody*> m_softs;
        void moveSofts(float dt);
        void removeSoft(u32 index);
        SoftBody* findSoft(u32 id) const;
        Voxels m_voxels;
        Planet m_planet;
        NavGrid m_nav;

        bool m_landOn = false, m_started = false;
        GrowArray<u32> m_decals;
        u32 m_decalLimit = 64;
        gpu::SpaceLook m_look;
        gpu::Mesh m_navMesh;
        // Lines a script asked for: each a flat triangle, its edges drawn. Kept until it asks for more after an update,
        // or an update goes by with none asked for.
        MeshData m_debug;
        gpu::Mesh m_debugMesh;
        bool m_debugOld = false;
    public:
        static constexpr u32 kMostDebugLines = 20000;
        void debugLine(const Vec3& a, const Vec3& b, const gpu::Color& color)
        {
            if (m_debugOld)
            {
                m_debug.clear();
                m_debugOld = false;
            }
            if (m_debug.vertices.count() + 3 <= kMostDebugLines * 3)
            {
                const u32 at = m_debug.vertices.count();
                m_debug.vertex(a, Vec3(0, 1, 0), color, 0, 0);
                m_debug.vertex(b, Vec3(0, 1, 0), color, 0, 0);
                m_debug.vertex(b, Vec3(0, 1, 0), color, 0, 0);
                m_debug.triangle(at, at + 1, at + 2);
            }
        }
        u32 debugLines() const { return m_debug.vertices.count() / 3; }
    private:
        u32 m_navMeshVersion = 0xFFFFFFFF;
    public:
        bool m_showShapes = false;      // colliders drawn as lines: grey walls, green bodies, blue walkers, orange ragdolls, yellow areas
        bool m_showNavigation = false;  // where things can walk, from navigate
        bool m_manyLights = false;
        u32 m_moreShadows = 0;
        gpu::Texture m_clusterMap;      // which lights reach each part of the view, made again each frame
        GrowArray<u8, MemTag::General> m_clusterBytes;
        void buildClusters(gpu::View& view);
        float m_doppler = 0;      // how much sounds in space bend with how fast they come and go; 1 as they would
    private:
        float m_exposureSpeed = 2;
        u32 m_reach = 0, m_regionsWaiting = 0;
        LandShape m_shape;
        LandSource m_source = nullptr;
        void* m_sourceUser = nullptr;
        void (*m_sourceLetGo)(void*) = nullptr;
        GrowArray<Chunk> m_chunks;
        u16 m_table[32 * 32] = {};   // of regions, by the last bits of where they are; 0 is none
        LandEdits m_landEdits;
        GrowArray<RegionEvent> m_regionEvents;
        u32 m_regionNext = 0;
        Vec3 m_focus[4], m_focusTo[4];
        Vec3 m_ears[4], m_earSides[4];   // where it is heard from, and which way is right
        u32 m_earCount = 0;
        u32 m_focusCount = 0;

        Fields m_fields;

        GrowArray<Rigid> m_rigid;
        GrowArray<u32> m_rigidOrder, m_hitters;
        GrowArray<Box3> m_boxes;
        gpu::Color m_domeColors[3] = {};
        Vec3 m_domeSun;
        GrowArray<Touch> m_touches, m_touchesBefore;

        GrowArray<Item> m_items;
        gpu::View m_lastView;
        Vec2 m_lastAt, m_lastSize;
        SpaceStats m_stats;
        u32 m_version = 0;

        friend class World;
    };
}
