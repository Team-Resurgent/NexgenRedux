#pragma once

#include "base/handle.h"
#include "base/math.h"
#include "base/types.h"

// The GPU interface. There are no state setters: a pipeline is immutable, and every draw says
// everything it needs, so nothing can leak from one draw to the next.
namespace nx::gpu
{
    // How many values an effect is given: values[0] to values[7] in its shader.
    inline constexpr u32 kEffectValues = 32;

    struct Color
    {
        float r = 0, g = 0, b = 0, a = 1;
    };

    // Bytes in memory are r, g, b, a on every platform. Backends convert at upload if needed.
    struct Vertex
    {
        float x, y, z;
        u8 r, g, b, a;
        float u, v;
    };
    static_assert(sizeof(Vertex) == 24);

    enum class Topology : u8 { Triangles, Lines };
    // Multiply darkens what is there by the colour: for light maps and shading. Its alpha leaves what is there as it was.
    // Screen lightens it, as two pictures projected together; Subtract takes the colour away; Lighten and Darken keep
    // the lighter or darker of each. Premultiplied is Alpha for pictures whose colours are already multiplied by their
    // alpha. For Screen, Lighten and Premultiplied the canvas multiplies its colours by their alpha, so a picture's clear
    // parts are to be black (as a premultiplied picture's are). New ones go at the end: the order is kept in scripts.
    enum class Blend : u8 { None, Alpha, Additive, Multiply, Screen, Subtract, Lighten, Darken, Premultiplied, Count };

    // How each is made, for every API alike: colour = source * src (op) target * dst, and the same for alpha.
    enum class BlendFactor : u8 { Zero, One, SrcAlpha, InvSrcAlpha, DestColor, InvSrcColor };
    enum class BlendOp : u8 { Add, ReverseSubtract, Min, Max };   // ReverseSubtract is target minus source
    struct BlendSpec
    {
        BlendFactor src, dst;
        BlendOp op;
        BlendFactor srcAlpha, dstAlpha;
        BlendOp opAlpha;
    };
    inline BlendSpec blendSpec(Blend b)
    {
        using F = BlendFactor;
        using O = BlendOp;
        switch (b)
        {
        case Blend::Additive: return { F::SrcAlpha, F::One, O::Add, F::One, F::InvSrcAlpha, O::Add };
        case Blend::Multiply: return { F::DestColor, F::Zero, O::Add, F::Zero, F::One, O::Add };
        case Blend::Screen: return { F::One, F::InvSrcColor, O::Add, F::One, F::InvSrcAlpha, O::Add };
        case Blend::Subtract: return { F::SrcAlpha, F::One, O::ReverseSubtract, F::Zero, F::One, O::Add };
        case Blend::Lighten: return { F::One, F::One, O::Max, F::One, F::InvSrcAlpha, O::Add };
        case Blend::Darken: return { F::One, F::One, O::Min, F::One, F::InvSrcAlpha, O::Add };
        case Blend::Premultiplied: return { F::One, F::InvSrcAlpha, O::Add, F::One, F::InvSrcAlpha, O::Add };
        case Blend::None: return { F::One, F::Zero, O::Add, F::One, F::Zero, O::Add };
        default: return { F::SrcAlpha, F::InvSrcAlpha, O::Add, F::One, F::InvSrcAlpha, O::Add };
        }
    }
    // Whether the colours drawn with it are multiplied by their alpha first.
    inline bool premultiplies(Blend b) { return b == Blend::Screen || b == Blend::Lighten || b == Blend::Premultiplied; }
    enum class Cull : u8 { None, Back };
    enum class Filter : u8 { Linear, Nearest };
    // How a texture is read past its edges: Usual is as each way of drawing has it (meshes asked to repeat repeat,
    // the rest stop at the edge).
    enum class Wrap : u8 { Usual, Clamp, Repeat, Mirror };
    // A 2D draw and the stencil: Write marks where it covers with stencilRef and draws no colour; Inside and
    // Outside draw only where the stencil is (or isn't) stencilRef.
    enum class Stencil : u8 { None, Write, Inside, Outside };

    struct PipelineDesc
    {
        Topology topology = Topology::Triangles;
        Blend blend = Blend::None;
        Cull cull = Cull::None;  // front faces are counter-clockwise
        bool depthTest = false;
        bool depthWrite = false;
    };

    // Of a mesh. Laid out the same on every platform, like Vertex.
    struct MeshVertex
    {
        float x, y, z;
        float nx, ny, nz;
        u8 r, g, b, a;
        float u, v;
    };
    static_assert(sizeof(MeshVertex) == 36);

    using Mesh = Handle<struct MeshTag>;
    using Effect = Handle<struct EffectTag>;
    using Buffer = Handle<struct BufferTag>;
    using Pipeline = Handle<struct PipelineTag>;
    using Texture = Handle<struct TextureTag>;

    // Pixels from the top left. Empty means nothing is drawn.
    struct Scissor
    {
        bool enabled = false;
        i32 x = 0, y = 0, width = 0, height = 0;
    };

    struct Draw
    {
        Pipeline pipeline;
        Buffer vertices;  // none: the vertices come from stream()
        u32 first = 0;
        u32 count = 0;
        Texture texture;  // none: plain white. Multiplied by the vertex colour.
        Filter filter = Filter::Linear;
        Scissor scissor;
        Mat4 transform;  // model to clip space
        Stencil stencil = Stencil::None;
        u8 stencilRef = 0;
        bool clearStencil = false;  // the stencil of what is drawn into to 0 first, all of it
        // A drawing effect's shade() instead of the plain image times colour; none, or one this GPU hasn't, as it is.
        Effect effect;
        const float* values = nullptr;   // its kEffectValues
        float time = 0;
    };

    enum class PixelFormat : u8
    {
        Rgba8,  // 4 bytes a pixel
        Bc1,    // half a byte a pixel, no alpha (DXT1)
        Bc3     // one byte a pixel (DXT5)
    };

    inline size_t pixelBytes(PixelFormat format, u32 width, u32 height)
    {
        const size_t blocks = static_cast<size_t>((width + 3) / 4) * ((height + 3) / 4);
        return format == PixelFormat::Rgba8 ? static_cast<size_t>(width) * height * 4 : blocks * (format == PixelFormat::Bc1 ? 8 : 16);
    }

    // The image is the top left of what is stored, which may be larger.
    struct TextureData
    {
        u32 width = 0, height = 0;
        u32 fullWidth = 0, fullHeight = 0;
        PixelFormat format = PixelFormat::Rgba8;
        const u8* pixels = nullptr;  // top row first
        bool mips = false;           // smaller copies for when it is far away; Rgba8 only
        bool dynamic = false;        // changed often, by updateTexture: Rgba8, without mips, its full size its own
    };

    struct TextureInfo
    {
        u32 width = 0;   // of the image
        u32 height = 0;
        float uMax = 1;  // the image may sit in the corner of a larger texture
        float vMax = 1;
        size_t bytes = 0;
    };

    struct Stats
    {
        u32 draws = 0;     // last finished frame
        u32 vertices = 0;  // last finished frame
        u32 triangles = 0; // last finished frame, of meshes
        u32 rejected = 0;  // last finished frame: draws with a bad handle or range
        size_t bufferBytes = 0;
        size_t textureBytes = 0;
    };

    // --- Three dimensions: y up, right-handed, depth 0 near to 1 far, front faces counter-clockwise ---

#if defined(NX_GPU_D3D8) || defined(NX_GPU_D3D9)
    constexpr u32 kLights = 16;        // in a view: the old consoles light each thing by its own few
#else
    constexpr u32 kLights = 128;       // in a view, where the GPU takes so many (Device::viewLights)
#endif
    constexpr u32 kFewLights = 16;     // in a view, elsewhere, or unless Space is asked for many
    // Which lights reach each part of a view: kClusterX across, kClusterY down and kClusterZ deep, each with up to
    // kClusterLights. A picture kClusterX * kClusterLights / 4 wide and kClusterY * kClusterZ high, four lights to a pixel, by their place in
    // the view's list, 255 none; the slices deep from clusterNear, log(distance / near) * clusterScale.
    constexpr u32 kClusterX = 16, kClusterY = 9, kClusterZ = 24, kClusterLights = 32;
    // More lights' shadows, in tiles a quarter of a layer: a spotlight's one, a light all round six.
    constexpr u32 kShadowTiles = 16;
    constexpr u32 kMeshLights = 8;     // on a mesh, at most: Device::lightsPerMesh says how many
    constexpr u32 kFieldShapes = 24;
    constexpr u32 kShadowSize = 2048;

    struct PointLight
    {
        Vec3 place;
        float range = 1;
        Color color;
        // A spotlight's: the way it shines, and the cosines of the angles from it to its edge and to where it is full.
        // -2 for both: all round.
        Vec3 aim = { 0, 0, 1 };
        float outer = -2, inner = -2;
        bool shadows = false;    // cast where the GPU can: a spotlight's, or one all round, as six faces of a cube
        // A panel's: so wide along its side and so high, shining from its face the way it aims, lit as the whole of it
        // where things are lit physically, and as a spotlight of half all round elsewhere. 0 for none.
        Vec3 side = { 1, 0, 0 };
        float width = 0, height = 0;
        int tile = -1;           // its shadows, in View::tileShadows from this one: a spotlight's one, all round six
    };

    // What everything in a picture has in common.
    struct View
    {
        Mat4 view;               // world to camera
        Mat4 projection;         // camera to clip space
        Vec3 eye, right, up, forward;  // of the camera; right and up reach the edges at distance 1
        Vec3 sunDirection = { 0, 1, 0 };  // towards it
        Color sunColor, ambientSky, ambientGround;
        Color fogColor, skyTop, skyHorizon;
        float fogStart = 1e6f, fogEnd = 2e6f;
        float time = 0;
        PointLight lights[kLights];
        u32 lightCount = 0;
        Mat4 shadows;            // world to the clip space that shadows were drawn in
        float shadowStrength = 0;  // 0: none
        // Where the GPU has room for more of them: the sun's, more sharply, nearer the camera; and one spotlight's,
        // the light in the view's list whose they are, or -1.
        Mat4 shadowsNear, spotShadows;
        bool cascaded = false;
        int spotShadowLight = -1;
        // A light that shines all round and casts them: what each face of a cube around it sees (+x, -x, +y, -y, +z,
        // -z), and the light in the view's list, or -1.
        Mat4 pointShadows[6];
        int pointShadowLight = -1;
        // What each tile of more lights' shadows sees (see PointLight::tile), where the GPU has them (Device::shadowTiles).
        Mat4 tileShadows[kShadowTiles];
        // Which lights reach each part of the view, where the GPU takes many (see kClusterX); none: each thing's own few.
        Texture clusters;
        float clusterNear = 0.5f, clusterScale = 0;
        Scissor area;            // where on the screen; not enabled: all of it
        // What shiny things lit physically show of the sky: a picture all round, twice as wide as high; or the sky's
        // colours, where they are drawn; or else the ambient light.
        Texture skyPicture;
        bool skyDrawn = false;
        // Traced by rays, where the GPU can (Device::rayTracing) and the scene was given it this frame (traceScene):
        // shadows from the sun and every light; with reflections, what shiny things lit physically show is what is
        // there, not only the sky. As far as rays go, in metres.
        bool rays = false, rayReflections = false;
        float rayReach = 500;
        // Soft shadows: rays to each light and the sun, spread over how wide they are (the sun's in degrees across, a
        // light's in metres); one ray, to the middle, is sharp. How far rays look for what hides a place from the light
        // all round, in metres, 0 for not at all.
        u32 raySamples = 4;
        float raySunSize = 1.5f, rayLightSize = 0.15f, rayOcclusion = 0.8f;
        // Haze, where the GPU has it (Device::hazes): air that the sun's and each light's light shows in, in shafts where
        // shadows fall across it. How thick it is, a metre, at hazeHeight and below, 0 for none; how fast it thins above
        // that, a metre; how much more of the light goes on ahead than back, 0 to 0.95; the colour it scatters; steps
        // along each pixel's way; and how far over the sky.
        float haze = 0, hazeHeight = 0, hazeThinning = 0, hazeAhead = 0.6f, hazeReach = 120;
        Color hazeColor = { 1, 1, 1, 1 };
        u32 hazeSteps = 24;
        // Skin drawn with its alpha one half, for spaceLook to spread the light under it (SpaceLook::scatter).
        bool skinMarked = false;
    };

    // One thing rays can hit: some of a mesh's triangles (count 0: all from first), where it is, and what it looks like
    // to a ray that hits it.
    struct RayThing
    {
        Mesh mesh;
        u32 first = 0, count = 0;
        Mat4 world;
        Color color = { 1, 1, 1, 1 };
        Color emissive = { 0, 0, 0, 1 };
        float metal = 0, rough = 1;
        bool glows = false;   // a light's own: shown in what shines, but casting no shadow, so that it doesn't hide its light
        bool standIn = false; // a field's, as triangles: hiding all else, but not the field, which they are a little off
    };

    // One of many copies of a mesh drawn at once: where it is, and its tint, times the draw's.
    struct MeshCopy
    {
        Mat4 world;
        Color tint = { 1, 1, 1, 1 };
    };
    static_assert(sizeof(MeshCopy) == 80);

    struct MeshDraw
    {
        Mesh mesh;
        u32 first = 0, count = 0;  // indices; count 0 is all from first
        Mat4 world;
        Texture texture;
        Color color = { 1, 1, 1, 1 };  // multiplies the vertices' and the texture's
        float glow = 0;          // 1 is as bright as its colour whatever the light
        float shine = 0;         // of a highlight from the sun
        Blend blend = Blend::None;
        Cull cull = Cull::Back;
        bool depthWrite = true;
        bool indoors = false;    // the sun doesn't reach it
        // The wind: how far each vertex moves, along x and z, for each metre of its v, at the strongest gust. Where
        // vertices can't be moved, it stays as it is.
        float bendX = 0, bendZ = 0;
        float cutout = 0;        // where the picture's alpha is less, nothing is drawn
        // Coloured, instead of by its picture, by a volume at where each part of it is in the world, times scale, plus
        // offset: for fog, smoke and the like.
        Texture volume;
        float volumeScale = 0;
        Vec3 volumeOffset;
        bool lines = false;      // only the edges of its triangles
        bool lit = true;
        bool fogged = true;
        bool repeat = false;     // the texture
        u8 lights[kMeshLights] = {};
        u8 lightCount = 0;
        Effect effect;             // how it is coloured, and moved; none: as it is
        const float* values = nullptr;  // kEffectValues of them, for the effect
        // Lit physically, as glTF's metal and roughness have it, the sky shown in what shines, where the GPU has
        // shaders; elsewhere as glow and shine say. Maps as glTF's: its normals, metal in blue and roughness in
        // green, light of its own, and how much light reaches it in red; none for those it hasn't.
        bool physical = false;
        bool skin = false;       // lit as skin is, light coming out round its edges: a material named "skin..."
        bool eye = false;        // lit as an eye: its iris deeper than its wet front, shadowed by the lids ("eye...")
        bool hair = false;       // lit as hair, along its strands, which run down its picture ("hair...")
        float iris[3] = { 0.5f, 0.5f, 0.1f };   // an eye's: the middle of its iris in its picture, and how wide
        bool hairInRed = false;  // skin's: its metal and roughness map's red, which glTF leaves unused, says where it is hair
        float wrinkles[3] = {};  // skin's: how deep its three areas of wrinkles are, 0 to 1, in its occlusion map's
                                 // green, blue and alpha, which glTF leaves unused
        float metal = 0, rough = 1;
        float normalStrength = 1, occlusionStrength = 1;
        Color emissive = { 0, 0, 0, 0 };
        // Light probes': the light from all round where it is, from +x, -x, +y, -y, +z and -z, in place of the view's
        // sky and ground. Not probed: theirs.
        bool probed = false;
        Color probeLight[6];
        // And where the GPU can, for each pixel: the probes as volume (in place of one of its own), six slabs deep, one
        // a way, each light's square root over probeMost; their low corner, 1 / their spacing, and how many each way.
        // probeMost 0: not.
        Vec3 probeLow;
        float probeStep = 0, probeMost = 0;
        u32 probeAcross[3] = {};
        // A reflection box it is in, where the GPU has shaders: what shines shows its picture, all round as the sky's
        // is, in the sky's place, seen from reflectFrom, as if on the walls of the box from reflectLow to reflectHigh.
        Texture reflection;
        Vec3 reflectLow, reflectHigh, reflectFrom;
        float reflectMips = 0;
        Texture normalMap, materialMap, emissiveMap, occlusionMap;
        // Where the GPU tessellates: each triangle cut into up to so many pieces an edge, the most nearer than
        // tessNear metres and none from tessFar; rounded between its corners' directions by tessRound (0 to 1); and
        // pushed out along them by heightMap's red, by tessDepth metres at 1.
        float tessellate = 0;
        float tessNear = 2, tessFar = 30, tessRound = 0, tessDepth = 0;
        Texture heightMap;
    };

    enum class FieldKind : u8 { Sphere, Box, Torus, Capsule, Plane, Cylinder };
    enum class FieldOperation : u8 { Join, Cut, Keep };

    // One of the shapes in a picture drawn by marching along rays.
    struct FieldShape
    {
        FieldKind kind = FieldKind::Sphere;
        FieldOperation operation = FieldOperation::Join;
        Vec3 place;
        Vec3 size = { 1, 1, 1 };  // radius; half sizes; radii of ring and tube; radius and half height
        float soft = 0;          // how far it melts into what came before
        float turn = 0;          // radians about the vertical
        Color color;
    };

    struct Field
    {
        FieldShape shapes[kFieldShapes];
        u32 count = 0;
        u32 steps = 80;
        float farthest = 60;
        float repeat = 0;        // the whole thing again, every so far across and along; 0: not
        float shine = 0.3f;
        float reflection = 0;
    };

    // A shader that someone else has written: over a picture, or on a mesh.
    enum class EffectKind : u8 { Picture, Surface, Drawing };

    // Light that spills from what is bright.
    struct Bloom
    {
        float strength = 0.8f;
        float threshold = 0.7f;   // how bright
        float spread = 1;
    };

    // A view drawn in light brighter than white, and brought back for the screen: made brighter or darker, light spilled
    // from what is brighter than the threshold, and what is brighter than white rolled off towards it.
    struct Hdr
    {
        float exposure = 1;
        float bloom = 0.4f;      // how much spills, 0 for none
        float threshold = 1;     // how bright before it spills: 1 is white
        float spread = 1;
        bool plain = false;      // only brought back as it is, cut off at white: for a space without it on an HDR screen
    };

    // Particles kept and moved on the GPU, many more than the CPU could: their places and speeds in float pictures.
    using Swarm = Handle<struct SwarmTag>;
    struct SwarmStart
    {
        float x, y, z, age;
        float vx, vy, vz, life;
    };
    struct SwarmLook
    {
        Vec3 gravity;               // metres a second each second
        float drag = 0;             // of their speed lost each second
        float turbulence = 0;       // metres a second each second, swirling
        float sizeStart = 1, sizeEnd = 1;
        float fadeIn = 0;           // part of their life
        Color colorStart = { 1, 1, 1, 1 }, colorEnd = { 1, 1, 1, 0 };
        Color light = { 1, 1, 1, 1 };  // what their colour is lit by
        Blend blend = Blend::Additive;
        Texture texture;            // none: a soft dot
    };

    // How a view in space is finished, from how far away each pixel is: on GPUs that can see that (seesDepth).
    struct SpaceLook
    {
        float occlusion = 0;          // corners and creases darkened, 0 to 1
        float occlusionRadius = 0.6f; // metres
        float reflections = 0;        // in what faces up, 0 to 1
        float focus = 0;              // metres to what is sharp; 0 for all of it
        float focusDepth = 1;         // metres either side of that, sharp too
        float focusFalloff = 6;       // metres beyond those to the most blurred
        float focusBlur = 0;          // pixels across the most blurred, at 720 high
        float bokeh = 1;              // how much the brightest spread into discs
        float scatter = 0;            // light spread under skin, 0 to 1, where the view marked it (skinMarked)
        float scatterWidth = 0.004f;  // metres on the skin it reaches, red the furthest
        float exposure = 0;           // brightness that auto exposure aims for, 0 to 1; 0 for none
        float exposureRange = 2.5f;   // as much brighter or darker as it may make it
        float exposureAdapt = 0.05f;  // of the way there this frame
        // With reflections: the sky where nothing on the screen is found, 0 to 1, its top and horizon; puddles over
        // what faces up (0 for all of it alike, 1 for all puddle), so many metres across, and rain rippling them.
        float reflectSky = 0;
        Color skyTop = { 0.25f, 0.5f, 0.9f, 1 }, skyHorizon = { 0.75f, 0.85f, 0.95f, 1 };
        float puddles = 0, puddleSize = 3, rain = 0, time = 0;
        // Where the eye is in the world and its right, up and ahead, for where puddles are.
        float eye[3] = {}, right[3] = { 1, 0, 0 }, up[3] = { 0, 1, 0 }, ahead[3] = { 0, 0, 1 };

        // What reflectPs is given.
        void reflectValues(float (&values)[kEffectValues]) const
        {
            const float all[28] = { reflections, reflectSky, puddles, rain, skyTop.r, skyTop.g, skyTop.b, puddleSize, skyHorizon.r, skyHorizon.g,
                                    skyHorizon.b, time, eye[0], eye[1], eye[2], 0, right[0], right[1], right[2], 0, up[0], up[1], up[2], 0,
                                    ahead[0], ahead[1], ahead[2], 0 };
            for (u32 i = 0; i < kEffectValues; i++)
            {
                values[i] = i < 28 ? all[i] : 0;
            }
        }
    };

    // Vertices in one chunk of what stream() takes: the most one call can, and all a frame has until it needs more.
    constexpr u32 kStreamVertices = 65536;
    // The most chunks a frame streams into. Chunk 0 is always there; the others are made the first frame that needs them,
    // and kept.
    constexpr u32 kStreamChunks = 16;
    // Largest texture side that every target supports.
    constexpr u32 kMaxTextureSize = 2048;
    // A model's own pictures are halved down to this: on the original Xbox, with its 64 MB, a head's eight 1024 by 1024
    // pictures are more than there is room for.
#if defined(NX_GPU_D3D8)
    constexpr u32 kModelPictureSize = 512;
#else
    constexpr u32 kModelPictureSize = kMaxTextureSize;
#endif
    constexpr u32 kStreamFull = 0xFFFFFFFFu;

    // Where stream() puts count more vertices when streamed have gone before this frame: chunk * kStreamVertices + where
    // in the chunk, never across two chunks (what doesn't fit in what is left of one starts the next), or kStreamFull
    // when there is no chunk for them. The same in every backend; streamed is then that plus count. A backend whose
    // chunks are smaller (the original Xbox) gives their size, still numbered kStreamVertices apart.
    inline u32 streamPlace(u32 streamed, u32 count, u32 chunkSize = kStreamVertices)
    {
        if (count > chunkSize)
        {
            return kStreamFull;
        }
        u32 chunk = streamed / kStreamVertices;
        u32 within = streamed % kStreamVertices;
        if (count > chunkSize - within)
        {
            chunk++;
            within = 0;
        }
        return chunk < kStreamChunks ? chunk * kStreamVertices + within : kStreamFull;
    }

    class Device
    {
    public:
        virtual ~Device() = default;

        virtual const char* name() const = 0;
        virtual void size(u32& width, u32& height) const = 0;

        virtual Buffer createVertexBuffer(const Vertex* vertices, u32 count) = 0;
        virtual void destroyBuffer(Buffer buffer) = 0;

        virtual Pipeline createPipeline(const PipelineDesc& desc) = 0;
        virtual void destroyPipeline(Pipeline pipeline) = 0;

        // Compressed sizes must be multiples of four and, on the original Xbox, powers of two.
        virtual Texture createTexture(const TextureData& data) = 0;
        // A cube of pixels, r, g, b, a, size on each side (a power of two), that repeats. Destroyed as a texture. None
        // where there are none.
        virtual Texture createVolume(const u8* pixels, u32 size)
        {
            return size != 0 && (size & (size - 1)) == 0 && size <= 256 ? createVolume(pixels, size, size, size) : Texture{};
        }
        // As that, but any size up to 2048 each way, rows of width across, height of them a slice, depth slices. None
        // where it can't (the Xboxes).
        virtual Texture createVolume(const u8* pixels, u32 width, u32 height, u32 depth)
        {
            (void)pixels; (void)width; (void)height; (void)depth;
            return {};
        }
        // A table of what each colour becomes, size on each side (a power of two, up to 64): r, g, b, a, with red
        // changing fastest, then green, then blue; the first is for black and the last for white. Destroyed as a
        // texture. None where colours can't be graded.
        virtual Texture createGrade(const u8* pixels, u32 size) { return createVolume(pixels, size); }
        virtual void destroyTexture(Texture texture) = 0;
        // New pixels for a dynamic texture, all of them, top row first. False for one that isn't.
        virtual bool updateTexture(Texture texture, const u8* rgba) { (void)texture; (void)rgba; return false; }
        // Where copying them in would cost too much: the memory a dynamic texture's next pixels are written straight into,
        // shown from unlockTexture on; nullptr where there is none, and updateTexture is the way. The layout is this
        // interface's, the same on every GPU that gives one: four bytes a pixel, b, g, r, a from the lowest byte (not the
        // r, g, b, a of every other call here), top row first, rows `pitch` bytes apart (at least four times the width; what
        // is past that in a row is not shown). All of them are written each time: what was there before is not kept.
        virtual u8* lockTexture(Texture texture, u32& pitch) { (void)texture; (void)pitch; return nullptr; }
        virtual void unlockTexture(Texture texture) { (void)texture; }
        // A picture that can be drawn into, Rgba8 and see-through until something is drawn, then drawn like any other.
        // None where there are none.
        virtual Texture createTarget(u32 width, u32 height) { (void)width; (void)height; return {}; }
        // Within a frame: everything drawn until endTarget goes into it, cleared first, 2D and 3D alike, and size() is its
        // size meanwhile. Effects, bloom and grading are for the screen, and do nothing here. False if it can't be.
        // keep: drawn over what it has, not cleared (a picture never drawn into is clear).
        virtual bool beginTarget(Texture target, const Color& clear, bool keep) { (void)target; (void)clear; (void)keep; return false; }
        // A picture's pixels, RGBA, top row first: not while it is drawn into. False where it can't be read back.
        virtual bool readTarget(Texture target, u8* pixels, size_t size) { (void)target; (void)pixels; (void)size; return false; }
        virtual void endTarget() {}
        // The screen as it is now, into a picture made by createTarget as big as it is: what was drawn last frame, for
        // an effect to read (as extra1) the next. False if this GPU can't.
        virtual bool keepPicture(Texture target) { (void)target; return false; }
        virtual TextureInfo textureInfo(Texture texture) = 0;

        // False when there is nothing to draw to this frame (a minimised window); skip the frame.
        virtual bool beginFrame(const Color& clear) = 0;
        // Copies vertices that last for this frame only. Returns where they start, for Draw::first,
        // or kStreamFull.
        virtual u32 stream(const Vertex* vertices, u32 count) = 0;
        virtual void draw(const Draw& draw) = 0;
        virtual void endFrame() = 0;

        // --- Three dimensions, between beginFrame and endFrame. The 2D draws can come before and after. ---

        // Up to 65536 vertices. A dynamic one's vertices can be replaced, once a frame. More often, and what is drawn
        // between differs by GPU: some draw the last given everywhere in the frame (D3D12, Vulkan, Metal), others what was
        // given before each draw (D3D11, OpenGL, D3D9). A mesh that is drawn in more than one shape a frame needs one each.
        virtual Mesh createMesh(const MeshVertex* vertices, u32 vertexCount, const u16* indices, u32 indexCount, bool dynamic) = 0;
        // The first vertexCount of a dynamic mesh's vertices; no more than it has, or nothing changes. Fewer: only those are
        // written, and what is after them is not kept, on any GPU: draw only from those given (particles fill a few of many).
        virtual void updateMesh(Mesh mesh, const MeshVertex* vertices, u32 vertexCount) = 0;
        virtual void destroyMesh(Mesh mesh) = 0;

        // Starts a picture, over what has been drawn but nearer than all of it.
        virtual void beginView(const View& view) = 0;
        virtual void drawMesh(const MeshDraw& draw) = 0;
        // Many copies of one, each its own world and tint, with what else the draw says: at once where the GPU can,
        // one after another where it can't.
        // How many of the lights that reach a mesh light it.
        virtual u32 lightsPerMesh() const { return 4; }
        // How many lights a view may have, and whether each pixel can be lit by those of View::clusters.
        virtual u32 viewLights() const { return kFewLights; }
        // How many tiles of more lights' shadows it has: beginShadows' layers 9 on are those tiles.
        virtual u32 shadowTiles() const { return 0; }
        // Whether drawCopies draws them at once.
        virtual bool copiesAtOnce() const { return false; }
        // Whether what it draws is seen through View::haze.
        virtual bool hazes() const { return false; }
        // Whether what shines shows MeshDraw::reflection, a reflection box's picture, in place of the sky's.
        virtual bool reflectionBoxes() const { return false; }
        // Whether it cuts triangles into more as it draws them (MeshDraw::tessellate): hull and domain shaders.
        virtual bool tessellates() const { return false; }
        virtual void drawCopies(const MeshDraw& draw, const MeshCopy* copies, u32 count)
        {
            MeshDraw one = draw;
            for (u32 i = 0; i < count; i++)
            {
                one.world = copies[i].world;
                one.color = { draw.color.r * copies[i].tint.r, draw.color.g * copies[i].tint.g, draw.color.b * copies[i].tint.b, draw.color.a * copies[i].tint.a };
                drawMesh(one);
            }
        }
        // Behind everything else. False if this GPU can't: draw a dome instead.
        virtual bool drawSky() = 0;
        // Shapes by their distance, mixing with meshes. False if this GPU can't: make a mesh instead.
        virtual bool drawField(const Field& field) = 0;

        // Draws what casts shadows, seen from the sun, before beginView. False if this GPU can't.
        // Shadows drawn into a layer: 0 the sun's, 1 the sun's nearer the camera, 2 a spotlight's, as far as
        // shadowLayers goes.
        virtual bool beginShadows(const Mat4& viewProjection, u32 layer) = 0;
        virtual u32 shadowLayers() const { return 1; }
        // Whether a light all round can cast them: its six faces are drawn as layers 3 to 8 of beginShadows.
        virtual bool pointShadows() const { return false; }
        // Ray tracing: whether this GPU can. The scene as rays see it, once a frame, before beginView: false if it
        // couldn't be made, and then the view is drawn as it is without.
        virtual bool rayTracing() const { return false; }
        virtual bool traceScene(const RayThing* things, u32 count) { (void)things; (void)count; return false; }
        virtual void endShadows() = 0;
        // How many pixels across they are.
        virtual u32 shadowSize() const { return kShadowSize; }

        // --- Effects. A GPU without shaders has none: then things are drawn as they are. ---

        // From source that either shader language can read; see gpu/effect_source.h. No effect, and why, if
        // it can't be made.
        virtual Effect createEffect(EffectKind kind, const char* source, char* error, size_t errorSize)
        {
            (void)kind;
            (void)source;
            if (errorSize)
            {
                error[0] = 0;
            }
            return {};
        }
        virtual void destroyEffect(Effect effect) { (void)effect; }
        // How a texture is read from now on: past its edges, and how sharply far away at a slant, 1 to 16 (0: as
        // usual). Where a GPU can't, as it can.
        virtual void setTextureSampling(Texture texture, Wrap wrap, u32 anisotropy) { (void)texture; (void)wrap; (void)anisotropy; }
        // Two pictures more for an effect, as extra1(uv) and extra2(uv) read them, repeated: a noise, a palette, a map of
        // flow. None reads white.
        virtual void setEffectTextures(Effect effect, Texture first, Texture second) { (void)effect; (void)first; (void)second; }
        // Puts all that has been drawn so far through one. The area is none for all of it.
        virtual bool applyEffect(Effect effect, const float (&values)[kEffectValues], float time, const Scissor& area)
        {
            (void)effect;
            (void)values;
            (void)time;
            (void)area;
            return false;
        }
        virtual bool bloom(const Bloom& bloom, const Scissor& area)
        {
            (void)bloom;
            (void)area;
            return false;
        }
        // All that has been drawn so far, blurred about so many pixels across.
        virtual bool blur(float pixels, const Scissor& area)
        {
            (void)pixels;
            (void)area;
            return false;
        }
        // Whether it can see how far away what was drawn in space is: for spaceLook, and depthAt in picture effects.
        virtual bool seesDepth() const { return false; }
        // Smooth edges with many samples to a pixel: what is drawn after beginSmooth goes into a target of that many, over
        // what the screen had, and endSmooth puts it back on the screen within the area. Only on the screen, and only
        // until something reads it back: an effect, bloom, a look. False where it can't.
        virtual bool beginSmooth(u32 samples) { (void)samples; return false; }
        virtual void endSmooth(const Scissor& area) { (void)area; }
        // A console's own picture, sent to the television: each colour through a table of 256, its filters (flicker 0 to
        // 5, and softening), and its mode, the screen's size changing with it. False where there's none of it.
        virtual bool setGamma(const u8* red, const u8* green, const u8* blue) { (void)red; (void)green; (void)blue; return false; }
        virtual bool setTelevisionFilters(u32 flicker, bool soft) { (void)flicker; (void)soft; return false; }
        virtual bool setVideoMode(u32 width, u32 height, bool progressive, bool widescreen) { (void)width; (void)height; (void)progressive; (void)widescreen; return false; }

        // Light brighter than white: what is drawn from here, over what the screen has, keeps it, until endHdr brings it
        // back to the screen within the area. Only on the screen. False where it can't.
        virtual bool beginHdr() { return false; }
        // Whether it has float pictures: for light brighter than white, and particles on the GPU.
        virtual bool floatPictures() const { return false; }
        virtual void endHdr(const Hdr& hdr, const Scissor& area) { (void)hdr; (void)area; }

        // HDR10: the screen sent to a display in HDR as it wants it, so that light brighter than white (a space's with
        // hdr) is shown brighter than white, up to the display's brightest. Whether the display the window is on is in
        // HDR now, and its brightest and the system's white on it in nits, 0 where it doesn't say.
        virtual bool hdrDisplay(float& peak, float& white)
        {
            peak = white = 0;
            return false;
        }
        // On or off, from the next frame: white is how bright white is shown (the interface's, and what a space keeps
        // as white), peak the brightest anything is. False where it can't be on.
        virtual bool setHdrOutput(bool on, float white, float peak)
        {
            (void)white;
            (void)peak;
            return !on;
        }
        virtual bool hdrOutput() const { return false; }

        // Particles on the GPU, as many as `most` or a few more. None where it can't.
        virtual Swarm createSwarm(u32 most) { (void)most; return {}; }
        virtual void destroySwarm(Swarm swarm) { (void)swarm; }
        // How many it holds: the newest take the place of the oldest when it is full.
        virtual u32 swarmSize(Swarm swarm) const { (void)swarm; return 0; }
        // Within a frame, before beginView: those that are new join it, then all move on by so many seconds.
        virtual void stepSwarm(Swarm swarm, const SwarmLook& look, const SwarmStart* fresh, u32 count, float seconds, float time)
        {
            (void)swarm; (void)look; (void)fresh; (void)count; (void)seconds; (void)time;
        }
        // Within a view: drawn as squares that face the camera, as they are, in no order.
        virtual void drawSwarm(Swarm swarm, const SwarmLook& look) { (void)swarm; (void)look; }

        // Finishes the view just drawn, over its area.
        virtual bool spaceLook(const SpaceLook& look, const Scissor& area)
        {
            (void)look;
            (void)area;
            return false;
        }

        // Turns each colour of all that has been drawn so far into what a table from createGrade says, mixed with what
        // it was by strength (0 to 1).
        virtual bool grade(Texture table, float strength, const Scissor& area)
        {
            (void)table;
            (void)strength;
            (void)area;
            return false;
        }

        // Copies the last finished frame as RGBA8 rows, top row first. False if unsupported.
        virtual bool capture(u8* pixels, size_t size) = 0;

        virtual Stats stats() const = 0;

        // Whether frames wait for the display, as they do to begin with. For measuring; not every GPU can.
        virtual void setWait(bool wait) { (void)wait; }
    };

    // The GPUs this build can draw with, the best first: "d3d11", "d3d12", "vulkan", "metal", "opengl", "d3d9" or "d3d8", as their
    // devices name themselves.
    u32 backendCount();
    const char* backendName(u32 index);
    bool isBackend(const char* backend);
    // One of them, on Platform::nativeWindow(): the one asked for, or "" for the best; any that won't start is passed
    // over for the next. Both return nullptr on failure, after logging why. Release with nx::destroy.
    Device* createDevice(void* nativeWindow, const char* backend = "");
    // While createDevice makes one: whether it was asked for by name, and not only the best that starts. A GPU that is
    // only software (Mesa's Vulkan on the CPU) starts only when asked for, so that OpenGL on the real one comes first.
    bool backendAsked();
    Device* createNullDevice(u32 width, u32 height);

    inline bool validTextureSize(u32 width, u32 height)
    {
        return width > 0 && height > 0 && width <= kMaxTextureSize && height <= kMaxTextureSize;
    }

    inline bool validTexture(const TextureData& t)
    {
        return t.pixels && t.width > 0 && t.height > 0 && t.width <= t.fullWidth && t.height <= t.fullHeight && validTextureSize(t.fullWidth, t.fullHeight) &&
               (t.format == PixelFormat::Rgba8 || (t.fullWidth % 4 == 0 && t.fullHeight % 4 == 0));
    }

    inline TextureData rgbaTexture(const u8* pixels, u32 width, u32 height)
    {
        return { width, height, width, height, PixelFormat::Rgba8, pixels };
    }
}
