#pragma once

// The same as mesh.hlsl, for OpenGL. Change them together.
namespace nx::gpu::shaders
{
    inline const char kMeshCommon[] = R"(#version 330 core
layout(std140) uniform View
{
    mat4 viewProjection;
    mat4 shadowMatrix;
    vec4 eye;
    vec4 sunDirection;
    vec4 sunColor;
    vec4 ambientSky;
    vec4 ambientGround;
    vec4 fogColor;
    vec4 fogRange;
    vec4 cameraRight;
    vec4 cameraUp;
    vec4 cameraForward;
    vec4 skyTop;
    vec4 skyHorizon;
    vec4 lightPlace[128];   // gpu::kLights; with fewer, only the first are filled
    vec4 lightColor[128];
    vec4 lightAim[128];
    vec4 skyInfo;
    mat4 shadowNear;
    mat4 spotShadow;
    vec4 shadowMore;
    mat4 pointShadow[6];
    vec4 rayInfo;   // traced by rays; with reflections; rays to each light; as far as rays go (NX_RAYS)
    vec4 rayMore;   // how wide the sun is (its radius at a distance of 1); a light's radius; how far occlusion reaches, 0 none
    vec4 haze;      // how thick, a metre, at its height and below (0: none); that height; how fast it thins above; how much goes on ahead
    vec4 hazeColor; // its colour; steps
    vec4 hazeMore;  // how far it is marched over the sky; 1 when skin is marked in alpha to scatter
    vec4 lightSide[128];  // a panel's: half its width along its side, and half its height; 0, not a panel
    vec4 clusters;        // 1 if each part of the view has its own lights in clusterMap; the nearest depth of its slices,
                          // and slices for each step of depth's log; how many lights there are
    vec4 lightTile[128];  // the first tile of a light's shadows in the sixth layer, -1 none; 6 if all round
    mat4 tileShadow[16];  // world to each tile, a quarter of the layer across and down
};
layout(std140) uniform Object
{
    mat4 world;
    vec4 tint;
    vec4 surface;
    ivec4 lights;
    ivec4 moreLights;
    vec4 wind;
    vec4 volume;
    vec4 material;
    vec4 emissive;
    vec4 maps;
    vec4 tessellation;   // most pieces an edge, metres at which it is most, and at which none; depth
    vec4 tessMore;       // how much it is rounded; 1 with a height map
    vec4 materialMore;   // an eye's iris: its middle in its picture, how wide, how deep; skin's: 1 if its metal
                         // and roughness map's red says where it is hair, then how deep its three wrinkle areas
    vec4 probeLight[6];  // light probes: the light from all round, +x, -x, +y, -y, +z, -z; [0].w 1 if there are
    vec4 probeBox[2];    // light probes in the volume, for each pixel: their low corner, and 1 / their spacing; how many
                         // each way, and the brightest; [1].w 0 for none
    vec4 reflectBox[3];  // a reflection box it is in, its picture in skyPicture's place: its low corner, and that
                         // picture's mips; its high corner, and 1 if there is one; where the picture was seen from
};
)";

    inline const char kMeshVertex[] = R"(
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 uv;
out vec4 vertexColor;
out vec3 vertexNormal;
out vec3 vertexPlace;
out vec2 vertexUv;
void main()
{
    vec4 place = world * vec4(position, 1.0);
    // Bent by the wind, more the higher the vertex is: v says how high, in metres. Gusts roll along the way it blows.
    if (wind.x != 0.0 || wind.y != 0.0)
    {
        float along = dot(place.xz, normalize(wind.xy)) * 0.12;
        float gust = sin(eye.w * 1.3 - along) * 0.55 + sin(eye.w * 2.9 - along * 1.7 + place.x * 0.3) * 0.2 + 0.35;
        place.xz += wind.xy * (uv.y * gust);
    }
    gl_Position = viewProjection * place;
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
    vertexPlace = place.xyz;
    vertexNormal = mat3(world) * normal;
    vertexColor = color * tint;
    vertexUv = uv;
}
)";

    // Tessellation, after kMeshVertex, where the GPU has it (OpenGL 4, Vulkan): each triangle cut into more, the nearer
    // the more, rounded between its corners' directions and pushed out along them by a height map. As meshHs and meshDs
    // in mesh.hlsl: change them together. Their version line is made 4.00 for OpenGL.
    inline const char kMeshTessFactor[] = R"(
// How many pieces an edge is cut into: the most near, one far away, by its middle's distance from the eye.
float tessFactor(vec3 a, vec3 b)
{
    float far = distance((a + b) * 0.5, eye.xyz);
    float t = clamp((tessellation.z - far) / max(tessellation.z - tessellation.y, 0.001), 0.0, 1.0);
    return clamp(tessellation.x * t, 1.0, 64.0);
}
)";

    // After kMeshTessFactor.
    inline const char kMeshTessControl[] = R"(
layout(vertices = 3) out;
in vec4 vertexColor[];
in vec3 vertexNormal[];
in vec3 vertexPlace[];
in vec2 vertexUv[];
out vec4 tessColor[];
out vec3 tessNormal[];
out vec3 tessPlace[];
out vec2 tessUv[];
void main()
{
    tessColor[gl_InvocationID] = vertexColor[gl_InvocationID];
    tessNormal[gl_InvocationID] = vertexNormal[gl_InvocationID];
    tessPlace[gl_InvocationID] = vertexPlace[gl_InvocationID];
    tessUv[gl_InvocationID] = vertexUv[gl_InvocationID];
    if (gl_InvocationID == 0)
    {
        gl_TessLevelOuter[0] = tessFactor(vertexPlace[1], vertexPlace[2]);
        gl_TessLevelOuter[1] = tessFactor(vertexPlace[2], vertexPlace[0]);
        gl_TessLevelOuter[2] = tessFactor(vertexPlace[0], vertexPlace[1]);
        gl_TessLevelInner[0] = (gl_TessLevelOuter[0] + gl_TessLevelOuter[1] + gl_TessLevelOuter[2]) / 3.0;
    }
}
)";

    // What the evaluation shader is given: each corner as the control shader passed it on, and the cut it chose.
    inline const char kMeshTessEvaluationIn[] = R"(
in vec4 tessColor[];
in vec3 tessNormal[];
in vec3 tessPlace[];
in vec2 tessUv[];
vec4 cornerColor(int i) { return tessColor[i]; }
vec3 cornerNormal(int i) { return tessNormal[i]; }
vec3 cornerPlace(int i) { return tessPlace[i]; }
vec2 cornerUv(int i) { return tessUv[i]; }
float tessLevel(int i) { return gl_TessLevelOuter[i]; }
)";

    // Metal's instead, after kMeshTessFactor: it has no stage between fetching vertices and cutting them, so the corners
    // are the mesh's own vertices, put in the world here, and the cut is worked out again (as the CPU did it).
    inline const char kMeshTessEvaluationMetalIn[] = R"(
layout(location = 0) in vec3 inPosition[];
layout(location = 1) in vec3 inNormal[];
layout(location = 2) in vec4 inColor[];
layout(location = 3) in vec2 inUv[];
vec4 cornerColor(int i) { return inColor[i] * tint; }
vec3 cornerNormal(int i) { return mat3(world) * inNormal[i]; }
vec3 cornerPlace(int i) { return (world * vec4(inPosition[i], 1.0)).xyz; }
vec2 cornerUv(int i) { return inUv[i]; }
float tessLevel(int i)
{
    return i == 0 ? tessFactor(cornerPlace(1), cornerPlace(2)) : i == 1 ? tessFactor(cornerPlace(2), cornerPlace(0)) : tessFactor(cornerPlace(0), cornerPlace(1));
}
)";

    // After kMeshTessEvaluationIn (or Metal's).
    inline const char kMeshTessEvaluation[] = R"(
layout(triangles, fractional_odd_spacing, ccw) in;   // cw for Vulkan, whose y is the other way up (vulkanShader)
out vec4 vertexColor;
out vec3 vertexNormal;
out vec3 vertexPlace;
out vec2 vertexUv;
uniform sampler2D heightMap;
// The map as finely as the triangles are cut: a smaller copy where its pixels are finer than they are.
float heightLevel = 0.0;
float heightAt(vec2 uv)
{
    return textureLod(heightMap, uv, heightLevel).r;
}
void main()
{
    vec3 b = gl_TessCoord;
    vec3 place = cornerPlace(0) * b.x + cornerPlace(1) * b.y + cornerPlace(2) * b.z;
    vec3 normal = normalize(cornerNormal(0) * b.x + cornerNormal(1) * b.y + cornerNormal(2) * b.z);
    vec2 uv = cornerUv(0) * b.x + cornerUv(1) * b.y + cornerUv(2) * b.z;
    // Phong's: the place on each corner's flat, mixed as the place was, so the triangle bulges as its directions say.
    if (tessMore.x > 0.0)
    {
        vec3 n0 = normalize(cornerNormal(0)), n1 = normalize(cornerNormal(1)), n2 = normalize(cornerNormal(2));
        vec3 q0 = place - dot(place - cornerPlace(0), n0) * n0;
        vec3 q1 = place - dot(place - cornerPlace(1), n1) * n1;
        vec3 q2 = place - dot(place - cornerPlace(2), n2) * n2;
        place = mix(place, q0 * b.x + q1 * b.y + q2 * b.z, tessMore.x * 0.75);
    }
    if (tessMore.y > 0.5)
    {
        // Out along its direction by the map, and turned as the map slopes, from the way place changes with uv.
        vec3 e1 = cornerPlace(1) - cornerPlace(0), e2 = cornerPlace(2) - cornerPlace(0);
        vec2 t1 = cornerUv(1) - cornerUv(0), t2 = cornerUv(2) - cornerUv(0);
        vec2 mapSize = vec2(textureSize(heightMap, 0));
        float pieces = max(max(tessLevel(0), tessLevel(1)), max(tessLevel(2), 1.0));
        float across = max(length(t1 * mapSize), length(t2 * mapSize)) / pieces;
        heightLevel = max(0.0, log2(max(across, 1.0)) + 0.5);
        float h = heightAt(uv);
        place += normal * (h * tessellation.w);
        float det = t1.x * t2.y - t2.x * t1.y;
        if (abs(det) > 1e-12)
        {
            vec3 du = (e1 * t2.y - e2 * t1.y) / det;
            vec3 dv = (e2 * t1.x - e1 * t2.x) / det;
            vec2 step = exp2(heightLevel) / mapSize;
            float hu = (heightAt(uv + vec2(step.x, 0.0)) - heightAt(uv - vec2(step.x, 0.0))) / (2.0 * step.x);
            float hv = (heightAt(uv + vec2(0.0, step.y)) - heightAt(uv - vec2(0.0, step.y))) / (2.0 * step.y);
            vec3 along = du + normal * (hu * tessellation.w);
            vec3 up = dv + normal * (hv * tessellation.w);
            vec3 n = cross(along, up);
            normal = dot(n, normal) < 0.0 ? -normalize(n) : normalize(n);
        }
    }
    gl_Position = viewProjection * vec4(place, 1.0);
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
    vertexPlace = place;
    vertexNormal = normal;
    vertexColor = cornerColor(0) * b.x + cornerColor(1) * b.y + cornerColor(2) * b.z;
    vertexUv = uv;
}
)";

    // Before a vertex shader, for many copies at once: each one's world and tint, a step for each copy, read where
    // the shader reads the object's.
    inline const char kCopies[] = R"(
layout(location = 4) in vec4 copyColumn0;
layout(location = 5) in vec4 copyColumn1;
layout(location = 6) in vec4 copyColumn2;
layout(location = 7) in vec4 copyColumn3;
layout(location = 8) in vec4 copyTint;
#define world mat4(copyColumn0, copyColumn1, copyColumn2, copyColumn3)
#define tint (tint * copyTint)
)";

    inline const char kShadowVertex[] = R"(
layout(location = 0) in vec3 position;
void main()
{
    gl_Position = viewProjection * world * vec4(position, 1.0);
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
}
)";

    inline const char kShadowFragment[] = R"(
void main() {}
)";

    inline const char kScreenVertex[] = R"(
out vec2 at;
void main()
{
    at = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    gl_Position = vec4(at, 1.0, 1.0);
}
)";

    inline const char kShade[] = R"(
uniform sampler2D image;
uniform sampler2DArrayShadow shadowMap;   // the sun far, the sun near, a spotlight, and a light all round in two
uniform sampler3D volumeImage;
uniform sampler2D clusterMap;   // each part of the view's lights: eight pixels across, four lights each, 255 none
uniform sampler2D normalMap;
uniform sampler2D materialMap;
uniform sampler2D emissiveMap;
uniform sampler2D occlusionMap;
uniform sampler2D skyPicture;
layout(location = 0) out vec4 result;

#ifdef NX_RAYS
// Ray tracing, on Vulkan: the scene as rays see it, and each thing in it as a ray that hits it sees it.
layout(set = 0, binding = 19) uniform accelerationStructureEXT rayScene;
struct RayThing
{
    vec4 color;
    vec4 material;   // metal, rough, its first index, -
    vec4 emissive;
    uvec4 where;     // its vertices' address, its indices'
};
layout(std430, set = 0, binding = 20) readonly buffer RayThings { RayThing rayThings[]; };
layout(buffer_reference, std430, buffer_reference_align = 4) readonly buffer RayWords { uint words[]; };

// What hides the light from where is drawn: what is solid (1), and a field's triangles (4), but for the field itself,
// which is hidden only by what is solid, as its triangles are a little off it.
uint rayHides = 0x05u;

// 1 if nothing is between two places, else 0.
float rayClear(vec3 from, vec3 to)
{
    vec3 d = to - from;
    float far = length(d);
    if (far < 0.0001)
    {
        return 1.0;
    }
    rayQueryEXT q;
    rayQueryInitializeEXT(q, rayScene, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, rayHides, from, 0.0, d / far, far);   // what glows casts none
    while (rayQueryProceedEXT(q))
    {
    }
    return rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : 0.0;
}

// A number from 0 to 1 for each pixel, the same each frame, as unlike its neighbours' as can be.
float rayNoise()
{
    return fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
}

// Two ways across a way, at right angles to it and each other.
void rayAcross(vec3 way, out vec3 side, out vec3 up)
{
    side = normalize(cross(way, abs(way.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    up = cross(side, way);
}

// How much of something round is seen from a place, 0 to 1: rays to points spread over it (a sunflower's, turned by the
// pixel's own amount), as many as rayInfo.z. One, to its middle, where it has no size.
float raySoftClear(vec3 from, vec3 to, float radius)
{
    int n = int(rayInfo.z);
    if (n <= 1 || radius <= 0.0)
    {
        return rayClear(from, to);
    }
    vec3 side, up;
    rayAcross(normalize(to - from), side, up);
    float turn = rayNoise() * 6.2831853;
    float clear = 0.0;
    for (int i = 0; i < n; i++)
    {
        float r = sqrt((float(i) + 0.5) / float(n)) * radius;
        float a = float(i) * 2.3999632 + turn;
        clear += rayClear(from, to + (side * cos(a) + up * sin(a)) * r);
    }
    return clear / float(n);
}

// How open a place is to what is around it, 0 to 1: short rays over the half of all ways its normal faces, more of them
// towards it, each the more hidden the nearer what it meets. Light from all round (the sky's and the ground's) is this
// much of itself there.
float rayOpen(vec3 place, vec3 normal)
{
    float reach = rayMore.z;
    if (rayInfo.x < 0.5 || reach <= 0.0)
    {
        return 1.0;
    }
    int n = clamp(int(rayInfo.z), 2, 16);
    vec3 side, up;
    rayAcross(normal, side, up);
    float turn = rayNoise() * 6.2831853;
    vec3 from = place + normal * 0.02;
    float open = 0.0;
    for (int i = 0; i < n; i++)
    {
        float u = (float(i) + 0.5) / float(n);
        float a = float(i) * 2.3999632 + turn;
        vec3 way = normalize((side * cos(a) + up * sin(a)) * sqrt(u) + normal * sqrt(1.0 - u));
        rayQueryEXT q;
        rayQueryInitializeEXT(q, rayScene, gl_RayFlagsTerminateOnFirstHitEXT | gl_RayFlagsOpaqueEXT, rayHides, from, 0.0, way, reach);
        while (rayQueryProceedEXT(q))
        {
        }
        open += rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT ? 1.0 : rayQueryGetIntersectionTEXT(q, true) / reach;
    }
    return open / float(n);
}
#else
float rayOpen(vec3 place, vec3 normal)
{
    return 1.0;
}
#endif

// How much of a layer of the shadow maps sees a place, from 0 to 1, softened over the pixels around it.
float shadowIn(vec3 at, float layer, float bias)
{
    float sum = 0.0;
    for (int y = -1; y <= 1; y++)
    {
        for (int x = -1; x <= 1; x++)
        {
            sum += texture(shadowMap, vec4(at.xy + vec2(x, y) / 2048.0, layer, at.z - bias));
        }
    }
    return sum / 9.0;
}

// The sun's shadow: from the map near the camera where there is one and it reaches, else from the one further out.
float shadowAt(vec3 place, float facing)
{
    if (sunDirection.w <= 0.0)
    {
        return 1.0;
    }
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        return mix(1.0 - sunDirection.w, 1.0, raySoftClear(place + sunDirection.xyz * 0.03, place + sunDirection.xyz * rayInfo.w, rayInfo.w * rayMore.x));
    }
#endif
    float bias = 0.0006 + 0.0016 * (1.0 - facing);
    if (shadowMore.x > 0.5)
    {
        vec3 near = (shadowNear * vec4(place, 1.0)).xyz;
        vec2 inside = abs(near.xy * 2.0 - 1.0);
        if (max(inside.x, inside.y) < 0.92 && near.z > 0.0 && near.z < 1.0)
        {
            return mix(1.0 - sunDirection.w, 1.0, shadowIn(near, 1.0, bias * 0.6));
        }
    }
    vec3 at = (shadowMatrix * vec4(place, 1.0)).xyz;
    if (any(lessThan(at, vec3(0.0))) || any(greaterThan(at, vec3(1.0))))
    {
        return 1.0;
    }
    vec2 edge = abs(at.xy * 2.0 - 1.0);
    float fade = clamp((max(edge.x, edge.y) - 0.85) / 0.15, 0.0, 1.0);
    return mix(1.0 - sunDirection.w, 1.0, max(shadowIn(at, 0.0, bias), fade));
}

// The shadow of the spotlight that casts them, seen from it.
float spotShadowAt(vec3 place)
{
    if (shadowMore.y < -0.5)
    {
        return 1.0;
    }
    vec4 seen = spotShadow * vec4(place, 1.0);
    vec3 at = seen.xyz / max(seen.w, 0.0001);
    if (seen.w <= 0.0 || any(lessThan(at, vec3(0.0))) || any(greaterThan(at, vec3(1.0))))
    {
        return 1.0;
    }
    return shadowIn(at, 2.0, 0.00012);
}

// The shadow of the light all round that casts them: from the face of the cube around it that sees the place, each a
// quarter of a layer, four in the fourth and two in the fifth.
float pointShadowAt(vec3 place)
{
    if (shadowMore.z < -0.5)
    {
        return 1.0;
    }
    vec3 d = place - lightPlace[int(shadowMore.z)].xyz;
    vec3 a = abs(d);
    int face = a.x >= a.y && a.x >= a.z ? (d.x > 0.0 ? 0 : 1) : a.y >= a.z ? (d.y > 0.0 ? 2 : 3) : (d.z > 0.0 ? 4 : 5);
    vec4 seen = pointShadow[face] * vec4(place, 1.0);
    vec3 at = seen.xyz / max(seen.w, 0.0001);
    if (seen.w <= 0.0 || at.z < 0.0 || at.z > 1.0)
    {
        return 1.0;
    }
    int tile = face - (face / 4) * 4;
    at.xy = clamp(at.xy, 2.0 / 1024.0, 1.0 - 2.0 / 1024.0) * 0.5 + vec2(float(tile - (tile / 2) * 2), float(tile / 2)) * 0.5;
    return shadowIn(at, 3.0 + float(face / 4), 0.00012);
}

// Both, read once for a place before the loops over a mesh's lights: read in them, the shader grows too large to be
// drawn right.
vec2 lightShadows(vec3 place)
{
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        return vec2(1.0);   // each light's, by a ray of its own
    }
#endif
    return vec2(spotShadowAt(place), pointShadowAt(place));
}

)"
    R"(// The part of the view a pixel is in, its lights' row in clusterMap: -1 when a mesh's own list of lights is used.
ivec2 clusterCell = ivec2(-1, -1);

// Finds it for a place: 16 across, 9 down and 24 deep, slices deeper further away.
void lightsHere(vec3 place)
{
    clusterCell = ivec2(-1, -1);
    if (clusters.x < 0.5)
    {
        return;
    }
    vec3 d = place - eye.xyz;
    float depth = dot(d, cameraForward.xyz);
    vec2 seen = vec2(dot(d, cameraRight.xyz) / dot(cameraRight.xyz, cameraRight.xyz), dot(d, cameraUp.xyz) / dot(cameraUp.xyz, cameraUp.xyz)) / max(depth, 0.01);
    int x = clamp(int(floor((seen.x * 0.5 + 0.5) * 16.0)), 0, 15);
    int y = 8 - clamp(int(floor((seen.y * 0.5 + 0.5) * 9.0)), 0, 8);
    int z = depth <= clusters.y ? 0 : clamp(int(log(depth / clusters.y) * clusters.z), 0, 23);
    clusterCell = ivec2(x * 8, z * 9 + y);
}

// How many lights a pixel may have: 32 in a part of the view, or a mesh's 8.
int lightSlots()
{
    return clusterCell.x >= 0 ? 32 : 8;
}

// The light at a place in a pixel's list, -1 for none. The map's rows are as they were given, the first at the start.
int lightAt(int i)
{
    if (clusterCell.x >= 0)
    {
        vec4 four = texelFetch(clusterMap, ivec2(clusterCell.x + i / 4, clusterCell.y), 0);
        int part = i - (i / 4) * 4;
        int index = int((part == 0 ? four.x : part == 1 ? four.y : part == 2 ? four.z : four.w) * 255.0 + 0.5);
        return index >= 255 ? -1 : index;
    }
    return i < 4 ? lights[i] : moreLights[i - 4];
}

// The shadow of a light with tiles of its own: a spotlight's one, or the one of six faces round a light that sees the
// place. Sixteen tiles of 512 in the sixth layer.
float tileShadowAt(int index, vec3 place)
{
    int t = int(lightTile[index].x);
    if (lightTile[index].y > 1.5)
    {
        vec3 d = place - lightPlace[index].xyz;
        vec3 a = abs(d);
        t += a.x >= a.y && a.x >= a.z ? (d.x > 0.0 ? 0 : 1) : a.y >= a.z ? (d.y > 0.0 ? 2 : 3) : (d.z > 0.0 ? 4 : 5);
    }
    t = clamp(t, 0, 15);
    vec4 seen = tileShadow[t] * vec4(place, 1.0);
    vec3 at = seen.xyz / max(seen.w, 0.0001);
    if (seen.w <= 0.0 || at.z < 0.0 || at.z > 1.0 || (lightTile[index].y < 1.5 && (any(lessThan(at.xy, vec2(0.0))) || any(greaterThan(at.xy, vec2(1.0))))))
    {
        return 1.0;
    }
    at.xy = clamp(at.xy, 2.0 / 512.0, 1.0 - 2.0 / 512.0) * 0.25 + vec2(float(t - (t / 4) * 4), float(t / 4)) * 0.25;
    return shadowIn(at, 5.0, 0.00012);
}

// How much of a light reaches a place, and the way to it: less the further it is, and, from a spotlight, nothing
// outside its cone, fading in to where it is full.
float reachOf(int index, vec3 place, vec2 shadows, out vec3 way)
{
    vec3 to = lightPlace[index].xyz - place;
    float far = length(to);
    way = to / max(far, 0.0001);
    float reach = clamp(1.0 - far * lightPlace[index].w, 0.0, 1.0);
    reach *= reach;
    vec4 aim = lightAim[index];
    if (aim.w > -1.5)
    {
        reach *= smoothstep(aim.w, lightColor[index].w, dot(-way, aim.xyz));
    }
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        // Every light's shadow: a ray to it, short of it, so that what it glows in doesn't hide it.
        return reach > 0.001 ? reach * raySoftClear(place + way * 0.03, lightPlace[index].xyz - way * 0.05, rayMore.y) : reach;
    }
#endif
    reach *= index == int(shadowMore.y) ? shadows.x : index == int(shadowMore.z) ? shadows.y : 1.0;
    if (lightTile[index].x >= 0.0 && reach > 0.001)
    {
        reach *= tileShadowAt(index, place);
    }
    return reach;
}

// The light from all round a way: the light probes' near it, or else the sky's above and the ground's below.
vec3 ambientOf(vec3 n)
{
    if (probeLight[0].w > 0.5)
    {
        vec3 q = n * n;
        return q.x * (n.x >= 0.0 ? probeLight[0].rgb : probeLight[1].rgb) + q.y * (n.y >= 0.0 ? probeLight[2].rgb : probeLight[3].rgb) +
               q.z * (n.z >= 0.0 ? probeLight[4].rgb : probeLight[5].rgb);
    }
    return mix(ambientGround.rgb, ambientSky.rgb, n.y * 0.5 + 0.5);
}

// One of the six ways' light, at a place among the probes in steps: the volume has six slabs, one a way, each light's
// square root over the brightest. Kept to the middles of a slab's edge pixels, so that none blends with the next.
vec3 probeSlab(vec3 g, float slab)
{
    vec3 c = textureLod(volumeImage, vec3(g.xy / probeBox[1].xy, (g.z + slab * probeBox[1].z) / (6.0 * probeBox[1].z)), 0.0).rgb;
    return c * c;
}

// The light from all round a way at a place: from the probes round that very place, where they are in the volume.
vec3 ambientAt(vec3 place, vec3 n)
{
    if (probeBox[1].w > 0.0)
    {
        vec3 g = clamp((place - probeBox[0].xyz) * probeBox[0].w, vec3(0.0), probeBox[1].xyz - 1.0) + 0.5;
        vec3 q = n * n;
        return (q.x * probeSlab(g, n.x >= 0.0 ? 0.0 : 1.0) + q.y * probeSlab(g, n.y >= 0.0 ? 2.0 : 3.0) + q.z * probeSlab(g, n.z >= 0.0 ? 4.0 : 5.0)) * probeBox[1].w;
    }
    return ambientOf(n);
}

vec3 shade(vec3 albedo, vec3 normal, vec3 place, float shine, float shadow)
{
    vec3 toEye = normalize(eye.xyz - place);
    vec3 light = ambientAt(place, normal) * rayOpen(place, normal);
    float facing = clamp(dot(normal, sunDirection.xyz), 0.0, 1.0);
    light += sunColor.rgb * (facing * shadow);
    vec3 color = albedo * light;
    if (shine > 0.0)
    {
        vec3 middle = normalize(sunDirection.xyz + toEye);
        color += sunColor.rgb * (pow(clamp(dot(normal, middle), 0.0, 1.0), 8.0 + shine * 120.0) * shine * shadow * step(0.001, facing));
    }
    return color;
}

vec3 sky(vec3 direction)
{
    float up = max(direction.y + 0.08, 0.0);
    vec3 color = mix(skyHorizon.rgb, skyTop.rgb, 1.0 - exp(-3.6 * up * up / (up + 0.2)));
    float sun = clamp(dot(direction, sunDirection.xyz), 0.0, 1.0);
    color += sunColor.rgb * (pow(sun, 900.0) * 2.0 + pow(sun, 24.0) * 0.18);
    return color;
}

// --- Haze: air with light in it (see mesh.hlsl) ---

float hazeAhead(float cosine)
{
    float g = haze.w;
    float d = max(1.0 + g * g - 2.0 * g * cosine, 0.0001);
    return (1.0 - g * g) / (d * sqrt(d));
}

float hazeThickness(vec3 p)
{
    return haze.x * exp(-max(p.y - haze.y, 0.0) * haze.z);
}

float hazeSun(vec3 p)
{
    if (sunDirection.w <= 0.0)
    {
        return 1.0;
    }
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        return mix(1.0 - sunDirection.w, 1.0, rayClear(p, p + sunDirection.xyz * rayInfo.w));
    }
#endif
    float layer = 0.0;
    vec3 at = (shadowMatrix * vec4(p, 1.0)).xyz;
    if (shadowMore.x > 0.5)
    {
        vec3 near = (shadowNear * vec4(p, 1.0)).xyz;
        vec2 inside = abs(near.xy * 2.0 - 1.0);
        if (max(inside.x, inside.y) < 0.95 && near.z > 0.0 && near.z < 1.0)
        {
            at = near;
            layer = 1.0;
        }
    }
    if (any(lessThan(at, vec3(0.0))) || any(greaterThan(at, vec3(1.0))))
    {
        return 1.0;
    }
    return mix(1.0 - sunDirection.w, 1.0, texture(shadowMap, vec4(at.xy, layer, at.z - 0.001)));
}

float hazeLightShadow(int index, vec3 p)
{
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        return rayClear(p, lightPlace[index].xyz - normalize(lightPlace[index].xyz - p) * 0.05);
    }
#endif
    return index == int(shadowMore.y) ? spotShadowAt(p) : index == int(shadowMore.z) ? pointShadowAt(p) :
           lightTile[index].x >= 0.0 ? tileShadowAt(index, p) : 1.0;
}

vec3 hazeOver(vec3 color, vec3 place, vec2 pixel)
{
    if (haze.x <= 0.0)
    {
        return color;
    }
    vec3 ray = place - eye.xyz;
    float far = length(ray);
    vec3 way = ray / max(far, 0.0001);
    int steps = int(hazeColor.w);
    float stride = far / float(steps);
    float start = fract(52.9829189 * fract(dot(floor(pixel), vec2(0.06711056, 0.00583715))));
    vec3 around = (ambientSky.rgb + ambientGround.rgb) * 0.5;
    float sunAhead = hazeAhead(dot(way, sunDirection.xyz));
    vec3 sent = vec3(0.0);
    float through = 1.0;
    for (int i = 0; i < steps; i++)
    {
        vec3 p = eye.xyz + way * ((float(i) + start) * stride);
        float thick = hazeThickness(p) * stride;
        vec3 light = around + sunColor.rgb * (sunAhead * hazeSun(p));
        sent += light * (thick * through);
        through *= exp(-thick);
    }
    int lightCount = min(int(clusters.w), 128);
    for (int k = 0; k < lightCount; k++)
    {
        vec4 at = lightPlace[k];
        vec3 c = lightColor[k].rgb;
        if (dot(c, c) <= 0.0)
        {
            continue;
        }
        float range = 1.0 / at.w;
        float along = dot(at.xyz - eye.xyz, way);
        vec3 nearest = eye.xyz + way * along - at.xyz;
        float across = range * range - dot(nearest, nearest);
        if (across <= 0.0)
        {
            continue;
        }
        float inside = sqrt(across);
        float from = max(along - inside, 0.0), to = min(along + inside, far);
        if (to <= from)
        {
            continue;
        }
        int lightSteps = max(int(hazeColor.w * 0.5), 4);
        float bit = (to - from) / float(lightSteps);
        vec3 got = vec3(0.0);
        for (int j = 0; j < lightSteps; j++)
        {
            float t = from + (float(j) + start) * bit;
            vec3 p = eye.xyz + way * t;
            vec3 toLight = at.xyz - p;
            float d = length(toLight);
            vec3 w = toLight / max(d, 0.0001);
            float reach = clamp(1.0 - d * at.w, 0.0, 1.0);
            reach *= reach;
            vec4 aim = lightAim[k];
            if (aim.w > -1.5)
            {
                reach *= smoothstep(aim.w, lightColor[k].w, dot(-w, aim.xyz));
            }
            if (reach > 0.0001)
            {
                got += vec3(reach * hazeAhead(dot(way, w)) * hazeThickness(p) * exp(-haze.x * t) * hazeLightShadow(k, p));
            }
        }
        sent += c * (got * bit);
    }
    return color * through + sent * hazeColor.rgb;
}

vec3 rayOf(vec2 at)
{
    return normalize(cameraForward.xyz + cameraRight.xyz * at.x + cameraUp.xyz * at.y);
}
)";

    inline const char kMeshFinish[] = R"(
in vec4 vertexColor;
in vec3 vertexNormal;
in vec3 vertexPlace;
in vec2 vertexUv;

// --- Lit physically, as glTF's metal and roughness: the sun and lights by GGX, the sky shown in what shines. ---
const float kPi = 3.14159265;

// A normal map's, as glTF's: across its picture and up it, found from how place and uv change from pixel to pixel.
vec3 mapped(vec3 normal, vec3 place, vec2 uv)
{
    vec3 dx = dFdx(place);
    vec3 dy = dFdy(place);
    vec2 tx = dFdx(uv);
    vec2 ty = dFdy(uv);
    vec3 px = cross(dy, normal);
    vec3 py = cross(normal, dx);
    // Which way round the screen's rows go, as the GPU draws: the frame turned to match.
    float side = dot(dx, px) < 0.0 ? -1.0 : 1.0;
    vec3 across = (px * tx.x + py * ty.x) * side;
    vec3 along = (px * tx.y + py * ty.y) * side;
    float most = max(dot(across, across), dot(along, along));
    float scale = most > 1e-20 ? inversesqrt(most) : 0.0;
    vec3 m = texture(normalMap, uv).xyz * 2.0 - 1.0;
    m.xy *= material.z * step(1e-20, most);
    return normalize(across * (m.x * scale) - along * (m.y * scale) + normal * m.z);
}

// Which ways its picture runs over a surface, across it and down it, each of length 1.
void pictureWays(vec3 normal, vec3 place, vec2 uv, out vec3 across, out vec3 along)
{
    vec3 dx = dFdx(place);
    vec3 dy = dFdy(place);
    vec2 tx = dFdx(uv);
    vec2 ty = dFdy(uv);
    vec3 px = cross(dy, normal);
    vec3 py = cross(normal, dx);
    float side = dot(dx, px) < 0.0 ? -1.0 : 1.0;
    across = (px * tx.x + py * ty.x) * side;
    along = (px * tx.y + py * ty.y) * side;
    across *= inversesqrt(max(dot(across, across), 1e-20));
    along *= inversesqrt(max(dot(along, along), 1e-20));
}

// An eye's iris lies deeper than its clear front: where in its picture is seen through the front, from where the eye is.
vec2 irisSeen(vec3 normal, vec3 place, vec2 uv)
{
    vec3 across, along;
    pictureWays(normal, place, uv, across, along);
    vec3 toEye = normalize(eye.xyz - place);
    float inside = 1.0 - smoothstep(0.85, 1.15, length(uv - materialMore.xy) / materialMore.z);
    vec2 way = vec2(dot(toEye, across), dot(toEye, along));
    return uv - way / max(dot(normal, toEye), 0.3) * (materialMore.w * inside);
}

// An eye's clear front, rounder than the eye, so it bulges over the iris: the way it faces here.
vec3 corneaWay = vec3(0.0, 0.0, 1.0);

// How much light an eye's lids let reach it: less away from the iris, least from above.
float lidShade(vec2 uv)
{
    vec2 d = (uv - materialMore.xy) / materialMore.z;
    d.y *= d.y < 0.0 ? 1.5 : 1.0;
    return mix(1.0, 0.45, smoothstep(1.3, 3.2, length(d)));
}

// Hair: the way its strands run here, and how much light they catch from a way, the most where it falls across them
// (Kajiya and Kay's).
vec3 hairWay = vec3(0.0, 1.0, 0.0);
float hairHere = 0.0;   // skin: how much of it is hair here
float strandShine(vec3 t, vec3 h, float sharp)
{
    float th = dot(t, h);
    return pow(sqrt(clamp(1.0 - th * th, 0.0, 1.0)), sharp) * smoothstep(-1.0, 0.0, th);
}

// Where a way is in a sky picture: round it across, top to bottom down it.
vec2 skyPlace(vec3 way)
{
    return vec2(fract(atan(-way.z, -way.x) / (2.0 * kPi)), acos(clamp(way.y, -1.0, 1.0)) / kPi);
}

// What is seen of the sky a way: its picture, blurred the rougher; its colours; or else the light around.
vec3 skyAt(vec3 way, float rough)
{
    vec3 around = ambientOf(way);
    vec3 seen = around;
    if (skyInfo.x > 0.5)
    {
        seen = textureLod(skyPicture, skyPlace(way), rough * skyInfo.y).rgb;
        // A picture without smaller copies: the rougher, the wider a ring of ways round it, all together.
        if (skyInfo.y < 1.0 && rough > 0.1)
        {
            vec3 side = normalize(cross(way, abs(way.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
            vec3 other = cross(way, side);
            float spread = rough * rough * 0.9;
            for (int i = 0; i < 8; i++)
            {
                float turn = float(i) * 0.785398;
                vec3 near = normalize(way + (side * cos(turn) + other * sin(turn)) * spread);
                seen += textureLod(skyPicture, skyPlace(near), 0.0).rgb;
            }
            seen /= 9.0;
        }
    }
    else if (skyInfo.z > 0.5)
    {
        float up = max(way.y + 0.08, 0.0);
        vec3 clear = mix(skyHorizon.rgb, skyTop.rgb, 1.0 - exp(-3.6 * up * up / (up + 0.2)));
        clear = way.y < -0.05 ? around : clear;
        seen = mix(clear, around, rough);
    }
    return seen;
}

// What shines in a reflection box shows its picture: the way it looks, from where it is, to the box's walls, and that
// place seen from where the picture was taken, so that the room is where it is rather than far off. Elsewhere, the sky.
vec3 mirroredAt(vec3 place, vec3 way, float rough)
{
    if (reflectBox[1].w > 0.5)
    {
        vec3 w = mix(vec3(1e-5), way, step(vec3(1e-5), abs(way)));
        vec3 far = max((reflectBox[1].xyz - place) / w, (reflectBox[0].xyz - place) / w);
        float t = max(min(min(far.x, far.y), far.z), 0.0);
        return textureLod(skyPicture, skyPlace(normalize(place + way * t - reflectBox[2].xyz)), rough * reflectBox[0].w).rgb;
    }
    return skyAt(way, rough);
}

// One light, from a way: what it gives, spread and caught as a surface so rough and so metal does.
vec3 litBy(vec3 albedo, vec3 f0, float metal, float a2, float k, vec3 normal, vec3 toEye, float nv, vec3 way, vec3 light)
{
    float nl = clamp(dot(normal, way), 0.0, 1.0);
    vec3 h = normalize(way + toEye);
    float nh = clamp(dot(normal, h), 0.0, 1.0);
    float vh = clamp(dot(toEye, h), 0.0, 1.0);
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float spread = a2 / (kPi * d * d);
    float seen = (nv / (nv * (1.0 - k) + k)) * (nl / (nl * (1.0 - k) + k));
    vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 specular = fresnel * (spread * seen / max(4.0 * nv * nl, 0.0001));
    // Skin: light goes in and comes out further round, red furthest, so its edge between lit and not is soft and warm.
    vec3 diffuse = vec3(nl);
    vec3 shine = specular * kPi * nl;
    if (abs(material.w - 2.0) < 0.5)
    {
        vec3 wrap = vec3(0.5, 0.22, 0.12);
        diffuse = clamp((dot(normal, way) + wrap) / (1.0 + wrap), 0.0, 1.0) / (1.0 + wrap * 0.5);
    }
    else if (abs(material.w - 3.0) < 0.5)
    {
        // An eye's wet front: a small sharp highlight over what is under it.
        float wh = clamp(dot(corneaWay, h), 0.0, 1.0);
        float wd = wh * wh * (0.0039 - 1.0) + 1.0;   // as rough as 0.25
        shine += (0.04 + 0.96 * pow(1.0 - vh, 5.0)) * (0.0039 / (kPi * wd * wd)) * 0.25 * kPi * clamp(dot(corneaWay, way), 0.0, 1.0);
    }
    float hair = abs(material.w - 4.0) < 0.5 ? 1.0 : hairHere;
    if (hair > 0.0)
    {
        // Hair: light comes round it, and its strands shine across, white, and further down them in their own colour.
        float wrapped = clamp((dot(normal, way) + 0.5) / 1.5, 0.0, 1.0);
        diffuse = mix(diffuse, vec3(wrapped) * 0.85, hair);
        shine = mix(shine, (strandShine(normalize(hairWay + normal * 0.1), h, 90.0) * 0.2 + albedo * strandShine(normalize(hairWay - normal * 0.15), h, 20.0) * 0.5) * wrapped, hair);
    }
    return ((1.0 - fresnel) * (1.0 - metal) * albedo * diffuse + shine) * light;
}

// How much of the sky a surface shows, all ways at once: Karis's fit.
vec3 shown(vec3 f0, float rough, float nv)
{
    vec4 r = rough * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float most = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * most + r.zw;
    return f0 * ab.x + ab.y;
}

)"  // split: MSVC takes no longer literal
    R"(// A panel of light (Entity::panelLight): a rectangle shining from its face, the way its aim says, half its width along
// side.xyz and half its height in side.w. What it lights sees it whole: how much of a surface's sky it fills, by the
// panel's outline (its form factor), and a highlight from the point on it nearest where the surface mirrors, as wide
// as it is (Karis's representative point), rather than from a point.
float panelEdge(vec3 a, vec3 b)
{
    float c = clamp(dot(a, b), -0.9999, 0.9999);
    return acos(c) / max(sqrt(1.0 - c * c), 0.0001);
}

vec3 panelLit(vec4 lightAt, vec3 color, vec3 aim, vec4 side, vec3 albedo, vec3 f0, float metal, float a2, float k,
                vec3 normal, vec3 toEye, float nv, vec3 place)
{
    vec3 middle = lightAt.xyz;
    vec3 across = side.xyz;
    vec3 up = normalize(cross(aim, across)) * side.w;
    vec3 toMiddle = middle - place;
    float window = clamp(1.0 - length(toMiddle) * lightAt.w, 0.0, 1.0);
    window *= window;
    if (dot(toMiddle, aim) >= 0.0 || window <= 0.0)
    {
        return vec3(0.0, 0.0, 0.0);
    }
    float area = max(4.0 * length(across) * side.w, 0.0001);
    // How much of what the surface sees the panel fills, cosine weighted: Lambert's sum over its edges.
    // Its corners go round the way it aims, so the sum points away from it, seen from in front: hence the minus.
    vec3 first = normalize(toMiddle - across - up);
    vec3 c1 = normalize(toMiddle + across - up);
    float sum = dot(cross(first, c1), normal) * panelEdge(first, c1);
    vec3 c2 = normalize(toMiddle + across + up);
    sum += dot(cross(c1, c2), normal) * panelEdge(c1, c2);
    c1 = normalize(toMiddle - across + up);
    sum += dot(cross(c2, c1), normal) * panelEdge(c2, c1);
    sum += dot(cross(c1, first), normal) * panelEdge(c1, first);
    float filled = max(-sum, 0.0) / (2.0 * kPi);
    vec3 diffuse = albedo * (1.0 - metal) * (filled * kPi / area);
    // The highlight: where the mirrored way meets the panel, kept on it.
    vec3 mirrored = reflect(-toEye, normal);
    float meets = dot(mirrored, aim);
    vec3 hit = meets < -0.0001 ? place + mirrored * (dot(toMiddle, aim) / meets) : place + mirrored * length(toMiddle);
    vec3 off = hit - middle;
    vec3 nearest = middle + across * clamp(dot(off, across) / dot(across, across), -1.0, 1.0) + up * clamp(dot(off, up) / dot(up, up), -1.0, 1.0);
    vec3 toNearest = nearest - place;
    float far = max(length(toNearest), 0.0001);
    vec3 way = toNearest / far;
    float nl = clamp(dot(normal, way), 0.0, 1.0);
    float alpha = sqrt(a2);
    float wide = clamp(alpha + sqrt(area / kPi) / (2.0 * far), 0.0, 1.0);
    float wide2 = wide * wide;
    vec3 h = normalize(way + toEye);
    float nh = clamp(dot(normal, h), 0.0, 1.0);
    float vh = clamp(dot(toEye, h), 0.0, 1.0);
    float d = nh * nh * (wide2 - 1.0) + 1.0;
    float spread = wide2 / (kPi * d * d) * (alpha * alpha) / wide2;
    float seen = (nv / (nv * (1.0 - k) + k)) * (nl / (nl * (1.0 - k) + k));
    vec3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    vec3 shine = fresnel * (spread * seen / max(4.0 * nv * nl, 0.0001)) * kPi * nl;
    float faces = clamp(dot(-way, aim), 0.0, 1.0);
    shine *= faces / max(far * far, area / kPi);
    return ((1.0 - fresnel) * diffuse + shine) * color * window;
}


#ifdef NX_RAYS
// Halfway between two ways, or nothing where they are opposite.
vec3 halfWay(vec3 a)
{
    return a * (1.0 / sqrt(max(dot(a, a), 1e-8)));
}

// What a ray hits: the thing, where, which way it faces (towards the ray) and its colour; false for nothing.
bool rayHitAt(vec3 from, vec3 way, out RayThing thing, out vec3 place, out vec3 normal, out vec3 albedo)
{
    rayQueryEXT q;
    rayQueryInitializeEXT(q, rayScene, gl_RayFlagsOpaqueEXT, 0xFF, from, 0.0, way, rayInfo.w);
    while (rayQueryProceedEXT(q))
    {
    }
    thing = rayThings[0];
    place = from;
    normal = -way;
    albedo = vec3(0.0);
    if (rayQueryGetIntersectionTypeEXT(q, true) == gl_RayQueryCommittedIntersectionNoneEXT)
    {
        return false;
    }
    thing = rayThings[rayQueryGetIntersectionInstanceCustomIndexEXT(q, true)];
    RayWords indices = RayWords(thing.where.zw);
    RayWords vertices = RayWords(thing.where.xy);
    uint first = floatBitsToUint(thing.material.z) + uint(rayQueryGetIntersectionPrimitiveIndexEXT(q, true)) * 3u;
    vec2 b = rayQueryGetIntersectionBarycentricsEXT(q, true);
    vec3 weights = vec3(1.0 - b.x - b.y, b.x, b.y);
    vec3 n = vec3(0.0);
    vec4 tint = vec4(0.0);
    // Its three corners: each a vertex of nine words, read through its indices, two to a word.
    for (int k = 0; k < 3; k++)
    {
        uint i = first + uint(k);
        uint pair = indices.words[i >> 1];
        uint v = ((i & 1u) == 0u ? pair & 0xFFFFu : pair >> 16) * 9u;
        n += vec3(uintBitsToFloat(vertices.words[v + 3u]), uintBitsToFloat(vertices.words[v + 4u]), uintBitsToFloat(vertices.words[v + 5u])) * weights[k];
        tint += unpackUnorm4x8(vertices.words[v + 6u]) * weights[k];
    }
    normal = normalize(mat3(rayQueryGetIntersectionObjectToWorldEXT(q, true)) * n);
    normal = dot(normal, way) > 0.0 ? -normal : normal;
    place = from + way * rayQueryGetIntersectionTEXT(q, true);
    albedo = thing.color.rgb * tint.rgb;
    return true;
}

// The light reaching a place facing a way: the sun's (by a ray of its own), the lights', and from all round; and the
// highlights they make there, seen from a way, as sharp as power says.
vec3 rayLight(vec3 place, vec3 normal, vec3 toEye, float power, out vec3 shine)
{
    vec3 light = mix(ambientGround.rgb, ambientSky.rgb, normal.y * 0.5 + 0.5);
    shine = vec3(0.0);
    float facing = max(dot(normal, sunDirection.xyz), 0.0);
    if (facing > 0.0)
    {
        vec3 sun = sunColor.rgb * facing * mix(1.0 - max(sunDirection.w, 0.0), 1.0, rayClear(place + normal * 0.03, place + sunDirection.xyz * rayInfo.w));
        light += sun;
        shine += sun * pow(clamp(dot(normal, halfWay(sunDirection.xyz + toEye)), 0.0, 1.0), power);
    }
    for (int l = 0; l < 16; l++)
    {
        vec3 to = lightPlace[l].xyz - place;
        float far = length(to);
        float reach = clamp(1.0 - far * lightPlace[l].w, 0.0, 1.0);
        reach *= reach;
        vec3 w = to / max(far, 0.0001);
        vec4 aim = lightAim[l];
        if (aim.w > -1.5)
        {
            reach *= smoothstep(aim.w, lightColor[l].w, dot(-w, aim.xyz));
        }
        vec3 lit = lightColor[l].rgb * (reach * max(dot(normal, w), 0.0));
        light += lit;
        shine += lit * pow(clamp(dot(normal, halfWay(w + toEye)), 0.0, 1.0), power);
    }
    return light;
}

// What a ray sees, its colour only: what it hits, lit; or else the sky. What a mirror seen in a mirror shows.
vec3 rayColorOnce(vec3 from, vec3 way, float rough)
{
    RayThing thing;
    vec3 place, normal, albedo;
    if (!rayHitAt(from, way, thing, place, normal, albedo))
    {
        return skyAt(way, rough);
    }
    vec3 shine;
    return albedo * rayLight(place, normal, -way, 1.0, shine) + thing.emissive.rgb;
}

// What a ray sees: what it hits, lit, with its shine as well as its colour: metal mirrors in its own colour, all else a
// little, more at a slant; the lights' highlights in it, and what it mirrors, by one more ray where it is smooth (else
// the sky); or else the sky.
vec3 rayColor(vec3 from, vec3 way, float rough)
{
    RayThing thing;
    vec3 place, normal, albedo;
    if (!rayHitAt(from, way, thing, place, normal, albedo))
    {
        return skyAt(way, rough);
    }
    float metal = clamp(thing.material.x, 0.0, 1.0);
    float shiny = max(thing.material.y, 0.12);
    float power = clamp(2.0 / (shiny * shiny * shiny * shiny) - 2.0, 1.0, 512.0);   // not 0: the GPU takes 0 to the 0th as nothing
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    vec3 toEye = -way;
    float nv = clamp(dot(normal, toEye), 0.0, 1.0);
    vec3 shine;
    vec3 light = rayLight(place, normal, toEye, power, shine);
    vec3 fresnel = f0 + (max(vec3(1.0 - shiny), f0) - f0) * pow(1.0 - nv, 5.0);
    vec3 again = reflect(way, normal);
    vec3 mirrored = skyAt(again, shiny);
    if (shiny < 0.5 && max(fresnel.r, max(fresnel.g, fresnel.b)) > 0.1)
    {
        mirrored = mix(rayColorOnce(place + normal * 0.03, again, shiny), mirrored, smoothstep(0.25, 0.5, shiny));
    }
    // Highlights kept below what a picture of light brighter than white can hold, summed over many pixels.
    vec3 glints = min(shine * f0 * ((power + 8.0) / 8.0), vec3(16.0));
    return albedo * light * (1.0 - metal) + glints + mirrored * fresnel + thing.emissive.rgb;
}
#endif

vec3 physical(vec3 albedo, vec3 normal, vec3 place, vec2 uv)
{
    if (maps.x > 0.5)
    {
        normal = mapped(normal, place, uv);
    }
    float lid = 1.0;
    if (abs(material.w - 3.0) < 0.5)
    {
        lid = lidShade(uv);
        albedo *= lid;
        vec3 across, along;
        pictureWays(normal, place, uv, across, along);
        vec2 d = (uv - materialMore.xy) / materialMore.z;
        corneaWay = normalize(normal + (across * d.x + along * d.y) * (0.55 * (1.0 - smoothstep(0.9, 1.3, length(d)))));
    }
    // Over all of it, not only where it is hair: how the picture runs is found from neighbouring pixels.
    if (abs(material.w - 4.0) < 0.5 || (abs(material.w - 2.0) < 0.5 && materialMore.x > 0.5))
    {
        vec3 across;
        pictureWays(normal, place, uv, across, hairWay);
    }
    // Skin's wrinkles: its occlusion map's green, blue and alpha, each as deep as its area's morphs say, are grooves
    // its normal bends into (as Mikkelsen bumps from a height) and that are darker inside.
    float wrinkle = 0.0;
    if (abs(material.w - 2.0) < 0.5 && maps.w > 0.5 && materialMore.y + materialMore.z + materialMore.w > 0.001)
    {
        wrinkle = dot(texture(occlusionMap, uv).gba, materialMore.yzw);
        vec3 dx = dFdx(place);
        vec3 dy = dFdy(place);
        vec3 r1 = cross(dy, normal);
        vec3 r2 = cross(normal, dx);
        float det = dot(dx, r1);
        vec3 grad = sign(det) * (dFdx(wrinkle) * r1 + dFdy(wrinkle) * r2);
        normal = normalize(abs(det) * normal + grad * 0.0012);
    }
    float metal = material.x;
    float rough = material.y;
    if (maps.y > 0.5)
    {
        vec4 m = texture(materialMap, uv);
        metal *= m.b;
        rough *= m.g;
        hairHere = abs(material.w - 2.0) < 0.5 && materialMore.x > 0.5 ? m.r : 0.0;
    }
    rough = clamp(rough, 0.045, 1.0);
    float a = rough * rough;
    float a2 = a * a;
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    vec3 toEye = normalize(eye.xyz - place);
    float nv = max(dot(normal, toEye), 0.0001);
    vec3 f0 = mix(vec3(0.04), albedo, metal);
    float shadow = shadowAt(place, clamp(dot(normal, sunDirection.xyz), 0.0, 1.0));
    shadow = surface.z > 1.5 ? 0.0 : shadow;
    vec3 color = litBy(albedo, f0, metal, a2, k, normal, toEye, nv, sunDirection.xyz, sunColor.rgb * shadow);
    vec2 shadows = lightShadows(place);
    lightsHere(place);
    int slots = lightSlots();
    for (int i = 0; i < slots; i++)
    {
        int index = lightAt(i);
        if (index < 0 && clusterCell.x >= 0)
        {
            break;   // the rest of a part's are empty
        }
        if (index >= 0 && lightSide[index].w > 0.0)
        {
            color += panelLit(lightPlace[index], lightColor[index].rgb, lightAim[index].xyz, lightSide[index], albedo, f0, metal, a2, k, normal, toEye, nv, place);
        }
        else if (index >= 0)
        {
            vec3 way;
            float reach = reachOf(index, place, shadows, way);
            color += litBy(albedo, f0, metal, a2, k, normal, toEye, nv, way, lightColor[index].rgb * reach);
        }
    }
    float occluded = 1.0;
    if (maps.w > 0.5)
    {
        occluded = mix(1.0, texture(occlusionMap, uv).r, emissive.w);
    }
    occluded *= 1.0 - 0.35 * wrinkle;
    occluded *= rayOpen(place, normal);
    vec3 around = ambientAt(place, normal);
    vec3 mirrored = mirroredAt(place, reflect(-toEye, normal), rough);
#ifdef NX_RAYS
    // What is really there, where it is smooth enough to show it: the rougher, the more only the sky.
    if (rayInfo.y > 0.5 && rough < 0.7)
    {
        mirrored = mix(rayColor(place + normal * 0.03, reflect(-toEye, normal), rough), mirrored, smoothstep(0.25, 0.7, rough));
    }
#endif
    color += (albedo * (1.0 - metal) * around + mirrored * shown(f0, rough, nv)) * occluded;
    if (abs(material.w - 3.0) < 0.5)
    {
        // And the sky in its wet front.
        color += skyAt(reflect(-toEye, corneaWay), 0.1) * ((0.04 + 0.96 * pow(1.0 - clamp(dot(corneaWay, toEye), 0.0, 1.0), 5.0)) * occluded * lid);
    }
    vec3 own = emissive.rgb;
    if (maps.z > 0.5)
    {
        own *= texture(emissiveMap, uv).rgb;
    }
    return color + own;
}

vec4 finish(vec4 base, float glow)
{
    vec3 color = base.rgb;
    if (surface.z > 0.5 && material.w > 0.5)
    {
        color = physical(base.rgb, normalize(vertexNormal), vertexPlace, vertexUv);
    }
    else if (surface.z > 0.5)
    {
        vec3 normal = normalize(vertexNormal);
        float shadow = shadowAt(vertexPlace, clamp(dot(normal, sunDirection.xyz), 0.0, 1.0));
        shadow = surface.z > 1.5 ? 0.0 : shadow;
        color = shade(base.rgb, normal, vertexPlace, surface.y, shadow);
        vec2 shadows = lightShadows(vertexPlace);
        lightsHere(vertexPlace);
        int slots = lightSlots();
        for (int i = 0; i < slots; i++)
        {
            int index = lightAt(i);
            if (index < 0 && clusterCell.x >= 0)
            {
                break;   // the rest of a part's are empty
            }
            if (index >= 0)
            {
                vec3 way;
                float reach = reachOf(index, vertexPlace, shadows, way);
                color += base.rgb * lightColor[index].rgb * (clamp(dot(normal, way), 0.0, 1.0) * reach);
            }
        }
    }
    color = mix(color, base.rgb, glow);
    if (surface.w > 0.5)
    {
        float fog = clamp((distance(eye.xyz, vertexPlace) - fogRange.x) * fogRange.y, 0.0, 1.0);
        color = mix(color, fogColor.rgb, fog);
        color = hazeOver(color, vertexPlace, gl_FragCoord.xy);
    }
    // Skin, marked for the light under it to be spread after (Space::skinScatter): alpha one half, but not its hair.
    float alpha = base.a;
    if (hazeMore.y > 0.5 && surface.z > 0.5 && abs(material.w - 2.0) < 0.5 && hairHere < 0.5)
    {
        alpha = 0.5;
    }
    return vec4(color, alpha);
}
)";

    inline const char kMeshFragment[] = R"(
void main()
{
    vec2 uv = vertexUv;
    if (surface.z > 0.5 && abs(material.w - 3.0) < 0.5)
    {
        uv = irisSeen(normalize(vertexNormal), vertexPlace, uv);
    }
    vec4 base = volume.w > 0.0 ? texture(volumeImage, vertexPlace * volume.w + volume.xyz) * vertexColor : texture(image, uv) * vertexColor;
    if (base.a < wind.z)
    {
        discard;
    }
    result = finish(base, surface.x);
}
)";

    // Effects: what others write goes between.
    inline const char kEffectVertexMain[] = R"(
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 uv;
out vec4 vertexColor;
out vec3 vertexNormal;
out vec3 vertexPlace;
out vec2 vertexUv;
void main()
{
#ifdef MOVES
    vec4 place = world * vec4(move(position, normal, uv), 1.0);
#else
    vec4 place = world * vec4(position, 1.0);
#endif
    gl_Position = viewProjection * place;
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
    vertexPlace = place.xyz;
    vertexNormal = mat3(world) * normal;
    vertexColor = color * tint;
    vertexUv = uv;
}
)";

    inline const char kEffectVertexStart[] = R"(
vec4 picture(vec2 uv) { return vec4(1.0); }
)";

    inline const char kEffectSurfaceStart[] = R"(
vec4 picture(vec2 uv) { return texture(image, uv); }
)";

    inline const char kEffectSurfaceMain[] = R"(
void main()
{
    float glow = surface.x;
    vec4 base = paint(texture(image, vertexUv) * vertexColor, vertexUv, vertexPlace, normalize(vertexNormal), glow);
    if (base.a < 0.004)
    {
        discard;
    }
    result = finish(base, glow);
}
)";

    inline const char kEffectPictureStart[] = R"(
uniform sampler2D image;
layout(location = 0) out vec4 result;
in vec2 at;
vec4 picture(vec2 uv)
{
    vec2 p = effectArea.xy + clamp(uv, 0.0, 1.0) * effectArea.zw;
    return textureLod(image, vec2(p.x, 1.0 - p.y), 0.0);
}
uniform sampler2D effectDepth;
float depthAt(vec2 uv)
{
    if (effectScene.x == 0.0)
    {
        return farthest;
    }
    vec2 p = effectArea.xy + clamp(uv, 0.0, 1.0) * effectArea.zw;
    float d = textureLod(effectDepth, vec2(p.x, 1.0 - p.y), 0.0).r;
    return d > 0.99995 ? farthest : min(effectScene.w / (d + effectScene.z), farthest);
}
)";

    inline const char kEffectPictureMain[] = R"(
void main()
{
    vec2 uv = vec2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
    result = vec4(effect(uv, picture(uv)).rgb, 1.0);
}
)";

    // Bloom: only what is bright, smaller and smaller, and then larger again and added up.
    // A picture as it is, one sample a pixel: for copying where a blit can't, as into a target of many samples.
    inline const char kCopyFragment[] = R"(
uniform sampler2D image;
layout(location = 0) out vec4 result;
in vec2 at;
void main()
{
    result = texture(image, at * 0.5 + 0.5);
}
)";

    inline const char kBlurFragment[] = R"(
uniform sampler2D image;
layout(location = 0) out vec4 result;
in vec2 at;
layout(std140) uniform EffectValues
{
    vec4 values[8];
    vec4 effectArea;
    vec4 effectInfo;
};
void main()
{
    vec2 uv = at * 0.5 + 0.5;
    vec2 step = values[1].xy;
    if (values[0].x < 1.5)
    {
        vec4 sum = texture(image, uv) * 4.0 + texture(image, uv + step) + texture(image, uv - step) + texture(image, uv + vec2(step.x, -step.y)) + texture(image, uv + vec2(-step.x, step.y));
        vec3 color = sum.rgb / 8.0;
        if (values[0].x < 0.5)
        {
            float bright = max(color.r, max(color.g, color.b));
            color *= smoothstep(values[0].y, values[0].y + 0.3, bright);
        }
        result = vec4(color, 1.0);
        return;
    }
    vec3 sum = texture(image, uv + vec2(-step.x * 2.0, 0.0)).rgb + texture(image, uv + vec2(step.x * 2.0, 0.0)).rgb + texture(image, uv + vec2(0.0, step.y * 2.0)).rgb + texture(image, uv + vec2(0.0, -step.y * 2.0)).rgb;
    sum += (texture(image, uv + step).rgb + texture(image, uv - step).rgb + texture(image, uv + vec2(step.x, -step.y)).rgb + texture(image, uv + vec2(-step.x, step.y)).rgb) * 2.0;
    result = vec4(sum / 12.0 * values[0].z, 1.0);
}
)";

    // Light brighter than white brought back for the screen, as tonemapPs in post.hlsl.
    inline const char kTonemapFragment[] = R"(
uniform sampler2D image;
layout(location = 0) out vec4 result;
in vec2 at;
layout(std140) uniform EffectValues
{
    vec4 values[8];
    vec4 effectArea;
    vec4 effectInfo;
};
void main()
{
    vec4 source = texture(image, at * 0.5 + 0.5);
    vec3 color = source.rgb * values[0].x;
    const float knee = 0.6;
    float most = max(values[0].y, 1.0);
    vec3 over = max(color - knee, 0.0);
    color = values[0].z > 0.5 ? min(color, vec3(1.0)) : min(color, vec3(knee)) + (most - knee) * (1.0 - exp(-over / (most - knee)));
    // Skin marked to scatter stays marked.
    result = vec4(color, abs(source.a - 0.5) < 0.04 ? 0.5 : 1.0);
}
)";

    // The screen as an HDR display wants it, as presentPs in post.hlsl.
    inline const char kPresentFragment[] = R"(
uniform sampler2D image;
layout(location = 0) out vec4 result;
in vec2 at;
layout(std140) uniform EffectValues
{
    vec4 values[8];
    vec4 effectArea;
    vec4 effectInfo;
};
void main()
{
    vec3 color = clamp(texture(image, at * 0.5 + 0.5).rgb, 0.0, values[0].y);
    vec3 light = mix(pow((color + 0.055) / 1.055, vec3(2.4)), color / 12.92, lessThanEqual(color, vec3(0.04045)));
    if (values[0].z > 0.5)
    {
        result = vec4(light, 1.0);
        return;
    }
    vec3 wide = vec3(dot(vec3(0.6274040, 0.3292820, 0.0433136), light), dot(vec3(0.0690970, 0.9195400, 0.0113612), light),
                     dot(vec3(0.0163916, 0.0880132, 0.8955950), light));
    vec3 y = pow(clamp(wide * (values[0].x / 10000.0), 0.0, 1.0), vec3(0.1593017578125));
    result = vec4(pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), vec3(78.84375)), 1.0);
}
)";

    // Particles kept on the GPU, as swarm.hlsl. Rows go up here, as framebuffers do, and stay so throughout.
    inline const char kSwarmCommon[] = R"(#version 330 core
layout(std140) uniform Swarm
{
    mat4 swarmViewProjection;
    vec4 cameraRight;
    vec4 cameraUp;
    vec4 colorStart;
    vec4 colorEnd;
    vec4 light;
    vec4 sizes;
    vec4 move;
    vec4 more;
    vec4 fresh;
};
uniform sampler2D places;
uniform sampler2D speeds;
uniform sampler2D picture;
)";

    inline const char kSwarmStepFragment[] = R"(
layout(location = 0) out vec4 placeOut;
layout(location = 1) out vec4 speedOut;
vec3 swirl(vec3 p, float t)
{
    return vec3(sin(p.y * 0.73 + t * 0.9) + cos(p.z * 1.31 - t * 0.5),
                sin(p.z * 0.89 - t * 0.7) + cos(p.x * 1.13 + t * 0.6),
                sin(p.x * 0.97 + t * 0.8) + cos(p.y * 1.27 - t * 0.4));
}
void main()
{
    ivec2 at = ivec2(gl_FragCoord.xy);
    vec4 place = texelFetch(places, at, 0);
    vec4 speed = texelFetch(speeds, at, 0);
    float seconds = more.y;
    if (place.w < speed.w)
    {
        speed.xyz = (speed.xyz + move.xyz * seconds + swirl(place.xyz, more.z) * (more.x * seconds)) * max(0.0, 1.0 - move.w * seconds);
        place.xyz += speed.xyz * seconds;
        place.w += seconds;
    }
    placeOut = place;
    speedOut = speed;
}
)";

    inline const char kSwarmFreshVertex[] = R"(
layout(location = 0) in vec4 freshPlace;
layout(location = 1) in vec4 freshSpeed;
out vec4 place;
out vec4 speed;
void main()
{
    uint side = uint(more.w);
    uint index = (uint(fresh.x) + uint(gl_VertexID)) % uint(fresh.y);
    vec2 pixel = vec2(float(index % side), float(index / side)) + 0.5;
    place = freshPlace;
    speed = freshSpeed;
    gl_Position = vec4(pixel / more.w * 2.0 - 1.0, 0.0, 1.0);
}
)";

    inline const char kSwarmFreshFragment[] = R"(
in vec4 place;
in vec4 speed;
layout(location = 0) out vec4 placeOut;
layout(location = 1) out vec4 speedOut;
void main()
{
    placeOut = place;
    speedOut = speed;
}
)";

    inline const char kSwarmVertex[] = R"(
out vec2 uv;
out vec4 color;
void main()
{
    const vec2 corners[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    int side = int(more.w);
    int index = gl_VertexID / 6;
    vec2 corner = corners[gl_VertexID % 6];
    ivec2 at = ivec2(index % side, index / side);
    vec4 place = texelFetch(places, at, 0);
    vec4 speed = texelFetch(speeds, at, 0);
    uv = vec2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5);
    if (place.w >= speed.w)
    {
        color = vec4(0.0);
        gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
        return;
    }
    float t = place.w / speed.w;
    float size = mix(sizes.x, sizes.y, t) * 0.5;
    vec3 world = place.xyz + (cameraRight.xyz * corner.x + cameraUp.xyz * corner.y) * size;
    gl_Position = swarmViewProjection * vec4(world, 1.0);
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
    color = mix(colorStart, colorEnd, t);
    color.a *= sizes.z > 0.0 && t < sizes.z ? t / sizes.z : 1.0;
    color.rgb *= light.rgb;
}
)";

    inline const char kSwarmFragment[] = R"(
in vec2 uv;
in vec4 color;
layout(location = 0) out vec4 result;
void main()
{
    vec4 c = color;
    if (sizes.w > 0.5)
    {
        c *= texture(picture, uv);
    }
    else
    {
        vec2 d = uv * 2.0 - 1.0;
        float soft = clamp(1.0 - dot(d, d), 0.0, 1.0);
        c.a *= soft * soft;
    }
    result = c;
}
)";

    // Grading: each colour looked up in a table of what it becomes, and mixed with what it was.
    inline const char kGradeFragment[] = R"(
uniform sampler2D image;
uniform sampler3D volumeImage;
layout(location = 0) out vec4 result;
in vec2 at;
layout(std140) uniform EffectValues
{
    vec4 values[8];
    vec4 effectArea;
    vec4 effectInfo;
};
void main()
{
    vec2 uv = at * 0.5 + 0.5;
    vec3 color = clamp(texture(image, uv).rgb, 0.0, 1.0);
    float n = values[0].y;
    vec3 graded = texture(volumeImage, color * ((n - 1.0) / n) + 0.5 / n).rgb;
    result = vec4(mix(color, graded, values[0].x), 1.0);
}
)";

    inline const char kSkyFragment[] = R"(
in vec2 at;
void main()
{
    vec3 way = rayOf(at);
    result = vec4(hazeOver(sky(way), eye.xyz + way * hazeMore.x, gl_FragCoord.xy), 1.0);
}
)";

    inline const char kFieldFragment[] = R"(
in vec2 at;
layout(std140) uniform Field
{
    vec4 shapePlace[24];
    vec4 shapeSize[24];
    vec4 shapeColor[24];
    vec4 shapeMore[24];
    vec4 fieldInfo;
    vec4 fieldInfo2;
};

// How far it is to a shape.
float shapeDistance(int i, vec3 p)
{
    int kind = int(shapePlace[i].w) % 8;
    vec3 d = p - shapePlace[i].xyz;
    vec2 turn = shapeMore[i].xy;
    d.xz = vec2(d.x * turn.x - d.z * turn.y, d.x * turn.y + d.z * turn.x);
    vec3 size = shapeSize[i].xyz;
    if (kind == 0)
    {
        return length(d) - size.x;
    }
    if (kind == 1)
    {
        vec3 q = abs(d) - size;
        return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0) - 0.03;
    }
    if (kind == 2)
    {
        return length(vec2(length(d.xz) - size.x, d.y)) - size.y;
    }
    if (kind == 3)
    {
        d.y -= clamp(d.y, -size.y, size.y);
        return length(d) - size.x;
    }
    if (kind == 4)
    {
        return d.y;
    }
    vec2 w = abs(vec2(length(d.xz), d.y)) - size.xy;
    return min(max(w.x, w.y), 0.0) + length(max(w, 0.0));
}

// Which shapes a line goes close, and between where and where. The rest needn't be looked at. Planes go
// on for ever: where there are no others, the line meets them without any marching.
struct Near
{
    uint mask;
    float first;
    float last;
    float plane;
};

Near nearTo(vec3 from, vec3 way, float far)
{
    Near found;
    found.mask = 0u;
    found.first = far;
    found.last = 0.0;
    found.plane = -1.0;
    int count = int(fieldInfo.x);
    bool everywhere = fieldInfo.w > 0.0;
    for (int i = 0; i < count; i++)
    {
        int code = int(shapePlace[i].w);
        if (everywhere || code >= 16)
        {
            found.mask |= 1u << uint(i);
        }
        else if (code == 4)
        {
            found.mask |= 1u << uint(i);
            float down = way.y < -0.0001 ? (shapePlace[i].y - from.y) / way.y : -1.0;
            found.plane = down > 0.0 && (found.plane < 0.0 || down < found.plane) ? down : found.plane;
        }
        else
        {
            vec3 d = shapePlace[i].xyz - from;
            float along = dot(d, way);
            float off = dot(d, d) - along * along;
            float radius = shapeMore[i].z;
            if (off < radius * radius)
            {
                float reach = sqrt(radius * radius - off);
                if (along + reach > 0.0)
                {
                    found.mask |= 1u << uint(i);
                    if (code < 8)
                    {
                        found.first = min(found.first, along - reach);
                        found.last = max(found.last, along + reach);
                    }
                }
            }
        }
    }
    if (everywhere)
    {
        found.first = 0.0;
        found.last = far;
    }
    found.first = max(found.first, 0.0);
    found.last = min(found.last, far);
    return found;
}

float fieldDistance(vec3 p, uint mask)
{
    float again = fieldInfo.w;
    if (again > 0.0)
    {
        p.xz -= again * floor(p.xz / again + 0.5);
    }
    float found = 500.0;
    int count = int(fieldInfo.x);
    for (int i = 0; i < count; i++)
    {
        if ((mask & (1u << uint(i))) == 0u)
        {
            continue;
        }
        float far = shapeDistance(i, p);
        float soft = max(shapeSize[i].w, 0.0001);
        int operation = int(shapePlace[i].w) / 8;
        far = operation == 1 ? -far : far;
        // Joined is the nearest of the two; cut and kept are the farthest.
        float way_ = operation == 0 ? 1.0 : -1.0;
        float h = clamp(0.5 + 0.5 * way_ * (found - far) / soft, 0.0, 1.0);
        found = mix(found, far, h) - way_ * soft * h * (1.0 - h);
    }
    return found;
}

vec3 fieldAlbedo(vec3 p, uint mask)
{
    float again = fieldInfo.w;
    if (again > 0.0)
    {
        p.xz -= again * floor(p.xz / again + 0.5);
    }
    float found = 500.0;
    vec3 color = vec3(0.0, 0.0, 0.0);
    int count = int(fieldInfo.x);
    for (int i = 0; i < count; i++)
    {
        if ((mask & (1u << uint(i))) == 0u)
        {
            continue;
        }
        float far = shapeDistance(i, p);
        float soft = max(shapeSize[i].w, 0.0001);
        int operation = int(shapePlace[i].w) / 8;
        far = operation == 1 ? -far : far;
        float way_ = operation == 0 ? 1.0 : -1.0;
        float h = clamp(0.5 + 0.5 * way_ * (found - far) / soft, 0.0, 1.0);
        found = mix(found, far, h) - way_ * soft * h * (1.0 - h);
        color = operation == 2 ? color : mix(color, shapeColor[i].rgb, h);
    }
    return color;
}

float march(vec3 from, vec3 way, float far, int steps, Near close)
{
    float t = max(0.02, close.first);
    float last = close.last;
    for (int i = 0; i < steps; i++)
    {
        if (t > last)
        {
            break;
        }
        float d = fieldDistance(from + way * t, close.mask);
        if (d < 0.0012 * t + 0.0004)
        {
            return t;
        }
        t += d;
    }
    // Past everything else.
    return close.plane > 0.0 && close.plane < far && fieldInfo.w <= 0.0 && (t > last || close.plane < t + 0.05) ? close.plane : -1.0;
}

vec3 fieldNormal(vec3 p, uint mask)
{
    vec2 e = vec2(0.0015, -0.0015);
    return normalize(e.xyy * fieldDistance(p + e.xyy, mask) + e.yyx * fieldDistance(p + e.yyx, mask) + e.yxy * fieldDistance(p + e.yxy, mask) + e.xxx * fieldDistance(p + e.xxx, mask));
}

float fieldShadow(vec3 from, vec3 way)
{
    Near close = nearTo(from, way, 9.0);
    float lit = 1.0, t = max(0.06, close.first);
    for (int i = 0; i < 18; i++)
    {
        if (t > close.last || lit < 0.01)
        {
            break;
        }
        float d = fieldDistance(from + way * t, close.mask);
        lit = min(lit, 10.0 * d / t);
        t += clamp(d, 0.04, 0.7);
    }
    return clamp(lit, 0.0, 1.0);
}

vec3 fieldColor(vec3 place, vec3 way, Near close, out vec3 normal)
{
    normal = fieldNormal(place, close.mask);
    float shadow = fieldShadow(place + normal * 0.02, sunDirection.xyz);
#ifdef NX_RAYS
    // And the shadows of all else, by rays.
    if (rayInfo.x > 0.5)
    {
        shadow *= raySoftClear(place + normal * 0.03, place + sunDirection.xyz * rayInfo.w, rayInfo.w * rayMore.x);
    }
#endif
    // Darker where other surfaces are close.
    float open = clamp(fieldDistance(place + normal * 0.25, close.mask) / 0.25, 0.0, 1.0) * 0.5 + 0.5;
    return shade(fieldAlbedo(place, close.mask), normal, place, fieldInfo2.x, shadow) * open;
}

void main()
{
#ifdef NX_RAYS
    rayHides = 0x01u;
#endif
    vec3 way = rayOf(at);
    Near close = nearTo(eye.xyz, way, fieldInfo.z);
    float t = march(eye.xyz, way, fieldInfo.z, int(fieldInfo.y), close);
    if (t < 0.0)
    {
        discard;
    }
    vec3 place = eye.xyz + way * t;
    vec3 normal;
    vec3 color = fieldColor(place, way, close, normal);
    if (fieldInfo2.y > 0.0)
    {
        vec3 bounce = reflect(way, normal);
        vec3 start = place + normal * 0.03;
        Near there = nearTo(start, bounce, fieldInfo.z * 0.5);
        float t2 = march(start, bounce, fieldInfo.z * 0.5, 28, there);
        vec3 seen = sky(bounce);
        if (t2 > 0.0)
        {
            vec3 n2;
            seen = fieldColor(start + bounce * t2, bounce, there, n2);
        }
        float edge = pow(1.0 - clamp(dot(normal, -way), 0.0, 1.0), 3.0);
        color = mix(color, seen, fieldInfo2.y * (0.25 + 0.75 * edge));
    }
    float fog = clamp((t - fogRange.x) * fogRange.y, 0.0, 1.0);
    result = vec4(hazeOver(mix(color, fogColor.rgb, fog), place, gl_FragCoord.xy), 1.0);
    vec4 clip = viewProjection * vec4(place, 1.0);
    gl_FragDepth = clamp(clip.z / clip.w, 0.0, 1.0);
}
)";
}
