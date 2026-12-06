// Lit meshes, the shadows they cast, the sky, and shapes drawn by marching along rays.
#pragma pack_matrix(column_major)

static const int kLights = 128;   // gpu::kLights; with fewer, only the first are filled
static const int kShapes = 24;

cbuffer View : register(b0)
{
    float4x4 viewProjection;
    float4x4 shadowMatrix;       // world to the shadow map: 0 to 1 across, down and deep
    float4 eye;                  // w: time
    float4 sunDirection;         // towards the sun; w: how dark shadows are, 0 for none
    float4 sunColor;
    float4 ambientSky;
    float4 ambientGround;
    float4 fogColor;
    float4 fogRange;             // start, 1 / length
    float4 cameraRight;          // half the width of the picture at distance 1
    float4 cameraUp;
    float4 cameraForward;
    float4 skyTop;
    float4 skyHorizon;
    float4 lightPlace[kLights];  // w: 1 / range
    float4 lightColor[kLights];  // w: a spotlight's inner cosine
    float4 lightAim[kLights];    // a spotlight's way, and its outer cosine; -2, all round
    float4 skyInfo;              // a sky picture, its mips, the sky's colours drawn
    float4x4 shadowNear;         // world to the sun's map nearer the camera, its second layer
    float4x4 spotShadow;         // world to a spotlight's, the third
    float4 shadowMore;           // whether there is a map near the camera; the light whose shadow is the third; -1 none;
                                 // the light all round whose faces are in the fourth and fifth, -1 none
    float4x4 pointShadow[6];     // world to each face of a cube around it: +x, -x, +y, -y, +z, -z
    float4 rayInfo;              // rays: see gl/mesh_shaders.h
    float4 rayMore;              // the sun's width, a light's radius, how far occlusion reaches
    float4 haze;                 // how thick, a metre, at its height and below (0: none); that height; how fast it
                                 // thins above, a metre; how much more of the light goes on ahead than back
    float4 hazeColor;            // its colour; steps
    float4 hazeMore;             // how far it is marched over the sky; 1 when skin is marked in alpha to scatter
    float4 lightSide[kLights];   // a panel's: half its width along its side, and half its height; 0, not a panel
    float4 clusters;             // 1 if each part of the view has its own lights in clusterMap; the nearest depth of its
                                 // slices, and slices for each step of depth's log; how many lights there are
    float4 lightTile[kLights];   // the first tile of a light's shadows in the sixth layer, -1 none; 6 if all round
    float4x4 tileShadow[16];     // world to each tile, a quarter of the layer across and down
};

cbuffer Object : register(b1)
{
    float4x4 world;
    float4 tint;
    float4 surface;              // glow, shine, lit, fogged
    int4 lights;                 // indices, -1 for none
    int4 moreLights;
    float4 wind;                 // bend along x and z for each metre of v; cutout
    float4 volume;               // offset of the volume, and its scale; 0 for none
    float4 material;             // metal, rough, normal strength, physical
    float4 emissive;             // its own light; w: occlusion strength
    float4 maps;                 // a normal map, metal and roughness, emissive, occlusion: 1 for each it has
    float4 tessellation;         // most pieces an edge is cut into, metres at which it is most, and at which none; depth
    float4 tessMore;             // how much it is rounded; 1 with a height map
    float4 materialMore;         // an eye's iris: its middle in its picture, how wide, how deep; skin's: 1 if its
                                 // metal and roughness map's red says where it is hair, then how deep its three wrinkle areas
    float4 probeLight[6];        // light probes: the light from all round, +x, -x, +y, -y, +z, -z; [0].w 1 if there are
    float4 probeBox[2];          // light probes in the volume, for each pixel: their low corner, and 1 / their spacing; how
                                 // many each way, and the brightest; [1].w 0 for none
    float4 reflectBox[3];        // a reflection box it is in, its picture in skyPicture's place: its low corner, and that
                                 // picture's mips; its high corner, and 1 if there is one; where the picture was seen from
};

cbuffer Field : register(b2)
{
    float4 shapePlace[kShapes];  // w: kind + 8 * operation
    float4 shapeSize[kShapes];   // w: how softly it joins
    float4 shapeColor[kShapes];
    float4 shapeMore[kShapes];   // the cosine and sine of its turn, and the radius of a ball around it
    float4 fieldInfo;            // shapes, steps, farthest, repeated every (0: not)
    float4 fieldInfo2;           // shine, reflection
};

Texture2D image : register(t0);
Texture2DArray shadowMap : register(t1);   // the sun far, the sun near, a spotlight, and a light all round in two
Texture3D volumeImage : register(t2);
Texture2D clusterMap : register(t13);      // each part of the view's lights: eight pixels across, four lights each, 255 none
SamplerState volumeSampler : register(s2);
SamplerState imageSampler : register(s0);
SamplerState shadowSampler : register(s1);       // the nearest pixel, its edges stretched

struct MeshIn
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR;
    float2 uv : TEXCOORD;
};

struct MeshOut
{
    float4 color : COLOR;
    float3 normal : NORMAL;
    float3 place : TEXCOORD1;
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

// One of many copies drawn at once: where it is, as the columns of its world, and its tint.
struct CopyIn
{
    float4 column0 : WORLD0;
    float4 column1 : WORLD1;
    float4 column2 : WORLD2;
    float4 column3 : WORLD3;
    float4 tint : TINT;
};

float4x4 worldOf(CopyIn copy)
{
    return transpose(float4x4(copy.column0, copy.column1, copy.column2, copy.column3));
}

MeshOut meshVsAt(MeshIn input, float4x4 at, float4 tinted)
{
    MeshOut output;
    float4 place = mul(at, float4(input.position, 1.0));
    // Bent by the wind, more the higher the vertex is: v says how high, in metres. Gusts roll along the way it blows.
    if (wind.x != 0.0 || wind.y != 0.0)
    {
        float along = dot(place.xz, normalize(wind.xy)) * 0.12;
        float gust = sin(eye.w * 1.3 - along) * 0.55 + sin(eye.w * 2.9 - along * 1.7 + place.x * 0.3) * 0.2 + 0.35;
        place.xz += wind.xy * (input.uv.y * gust);
    }
    output.position = mul(viewProjection, place);
    output.place = place.xyz;
    output.normal = mul((float3x3)at, input.normal);
    output.color = input.color * tinted;
    output.uv = input.uv;
    return output;
}

MeshOut meshVs(MeshIn input)
{
    return meshVsAt(input, world, tint);
}

MeshOut meshCopiesVs(MeshIn input, CopyIn copy)
{
    return meshVsAt(input, worldOf(copy), tint * copy.tint);
}

float4 shadowVs(MeshIn input) : SV_Position
{
    return mul(viewProjection, mul(world, float4(input.position, 1.0)));
}

float4 shadowCopiesVs(MeshIn input, CopyIn copy) : SV_Position
{
    return mul(viewProjection, mul(worldOf(copy), float4(input.position, 1.0)));
}

#ifdef NX_RAYS
// Ray tracing, on Direct3D 12 (DXR 1.1, shader model 6.5): the scene as rays see it, each thing in it as a ray that hits
// it sees it, and each mesh's vertices and indices, as raw buffers. As NX_RAYS in gl/mesh_shaders.h: change them together.
RaytracingAccelerationStructure rayScene : register(t10);
struct RayThing
{
    float4 color;
    float4 material;   // metal, rough, its first index, -
    float4 emissive;
    uint4 where;       // its vertices and indices in rayBuffers; the first vertex's place in its buffer, in bytes
};
StructuredBuffer<RayThing> rayThings : register(t11);
ByteAddressBuffer rayBuffers[4096] : register(t0, space1);

// What hides the light from where is drawn: what is solid (1), and a field's triangles (4), but for the field itself.
static uint rayHides = 0x05;

// 1 if nothing is between two places, else 0. What glows casts none.
float rayClear(float3 from, float3 to)
{
    float3 d = to - from;
    float far = length(d);
    if (far < 0.0001)
    {
        return 1.0;
    }
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = d / far;
    ray.TMin = 0.0;
    ray.TMax = far;
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(rayScene, RAY_FLAG_NONE, rayHides, ray);
    q.Proceed();
    return q.CommittedStatus() == COMMITTED_NOTHING ? 1.0 : 0.0;
}

// The pixel being drawn: set by finish, for rayNoise.
static float2 rayPixel;

// A number from 0 to 1 for each pixel, the same each frame, as unlike its neighbours' as can be.
float rayNoise()
{
    return frac(52.9829189 * frac(dot(rayPixel, float2(0.06711056, 0.00583715))));
}

// Two ways across a way, at right angles to it and each other.
void rayAcross(float3 way, out float3 side, out float3 up)
{
    side = normalize(cross(way, abs(way.y) < 0.99 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)));
    up = cross(side, way);
}

// How much of something round is seen from a place, 0 to 1: rays to points spread over it, as many as rayInfo.z.
float raySoftClear(float3 from, float3 to, float radius)
{
    int n = int(rayInfo.z);
    if (n <= 1 || radius <= 0.0)
    {
        return rayClear(from, to);
    }
    float3 side, up;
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

// How open a place is to what is around it, 0 to 1: short rays over the half of all ways its normal faces, each the more
// hidden the nearer what it meets.
float rayOpen(float3 place, float3 normal)
{
    float reach = rayMore.z;
    if (rayInfo.x < 0.5 || reach <= 0.0)
    {
        return 1.0;
    }
    int n = clamp(int(rayInfo.z), 2, 16);
    float3 side, up;
    rayAcross(normal, side, up);
    float turn = rayNoise() * 6.2831853;
    float open = 0.0;
    for (int i = 0; i < n; i++)
    {
        float u = (float(i) + 0.5) / float(n);
        float a = float(i) * 2.3999632 + turn;
        RayDesc ray;
        ray.Origin = place + normal * 0.02;
        ray.Direction = normalize((side * cos(a) + up * sin(a)) * sqrt(u) + normal * sqrt(1.0 - u));
        ray.TMin = 0.0;
        ray.TMax = reach;
        RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH | RAY_FLAG_FORCE_OPAQUE> q;
        q.TraceRayInline(rayScene, RAY_FLAG_NONE, rayHides, ray);
        q.Proceed();
        open += q.CommittedStatus() == COMMITTED_NOTHING ? 1.0 : q.CommittedRayT() / reach;
    }
    return open / float(n);
}
#else
float rayOpen(float3 place, float3 normal)
{
    return 1.0;
}
#endif

// How much of a layer of the shadow maps sees a place, from 0 to 1, softened over the pixels around it.
float shadowIn(float3 at, float layer, float bias)
{
    float sum = 0.0;
    [unroll] for (int y = -1; y <= 1; y++)
    {
        [unroll] for (int x = -1; x <= 1; x++)
        {
            // Read and compared here: a layer can't be compared as it is read on the GPUs this runs on.
            float depth = shadowMap.SampleLevel(shadowSampler, float3(at.xy + float2(x, y) / 2048.0, layer), 0.0).r;
            sum += at.z - bias <= depth ? 1.0 : 0.0;
        }
    }
    return sum / 9.0;
}

// The sun's shadow: from the map near the camera where there is one and it reaches, else from the one further out.
float shadowAt(float3 place, float facing)
{
    if (sunDirection.w <= 0.0)
    {
        return 1.0;
    }
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        return lerp(1.0 - sunDirection.w, 1.0, raySoftClear(place + sunDirection.xyz * 0.03, place + sunDirection.xyz * rayInfo.w, rayInfo.w * rayMore.x));
    }
#endif
    float bias = 0.0006 + 0.0016 * (1.0 - facing);
    if (shadowMore.x > 0.5)
    {
        float3 near = mul(shadowNear, float4(place, 1.0)).xyz;
        float2 inside = abs(near.xy * 2.0 - 1.0);
        if (max(inside.x, inside.y) < 0.92 && near.z > 0.0 && near.z < 1.0)
        {
            return lerp(1.0 - sunDirection.w, 1.0, shadowIn(near, 1.0, bias * 0.6));
        }
    }
    float3 at = mul(shadowMatrix, float4(place, 1.0)).xyz;
    if (any(at < 0.0) || any(at > 1.0))
    {
        return 1.0;
    }
    // Fading out at the edge of the map, so its end isn't a line.
    float2 edge = abs(at.xy * 2.0 - 1.0);
    float fade = saturate((max(edge.x, edge.y) - 0.85) / 0.15);
    return lerp(1.0 - sunDirection.w, 1.0, max(shadowIn(at, 0.0, bias), fade));
}

// The shadow of the spotlight that casts them, seen from it.
float spotShadowAt(float3 place)
{
    if (shadowMore.y < -0.5)
    {
        return 1.0;
    }
    float4 seen = mul(spotShadow, float4(place, 1.0));
    float3 at = seen.xyz / max(seen.w, 0.0001);
    if (seen.w <= 0.0 || any(at < 0.0) || any(at > 1.0))
    {
        return 1.0;
    }
    return shadowIn(at, 2.0, 0.00012);
}

// The shadow of the light all round that casts them: from the face of the cube around it that sees the place, each a
// quarter of a layer, four in the fourth and two in the fifth.
float pointShadowAt(float3 place)
{
    if (shadowMore.z < -0.5)
    {
        return 1.0;
    }
    float3 d = place - lightPlace[int(shadowMore.z)].xyz;
    float3 a = abs(d);
    uint face = a.x >= a.y && a.x >= a.z ? (d.x > 0.0 ? 0u : 1u) : a.y >= a.z ? (d.y > 0.0 ? 2u : 3u) : (d.z > 0.0 ? 4u : 5u);
    float4 seen = mul(pointShadow[face], float4(place, 1.0));
    float3 at = seen.xyz / max(seen.w, 0.0001);
    if (seen.w <= 0.0 || at.z < 0.0 || at.z > 1.0)
    {
        return 1.0;
    }
    float tile = float(face & 3u);
    at.xy = clamp(at.xy, 2.0 / 1024.0, 1.0 - 2.0 / 1024.0) * 0.5 + float2(fmod(tile, 2.0), floor(tile / 2.0)) * 0.5;
    return shadowIn(at, 3.0 + float(face >> 2u), 0.00012);
}

// Both, read once for a place before the loops over a mesh's lights: read in them, the shader grows too large to be
// drawn right.
float2 lightShadows(float3 place)
{
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        return float2(1.0, 1.0);   // each light's, by a ray of its own
    }
#endif
    return float2(spotShadowAt(place), pointShadowAt(place));
}

// The part of the view a pixel is in, its lights' row in clusterMap: -1 when a mesh's own list of lights is used.
static int2 clusterCell = int2(-1, -1);

// Finds it for a place: 16 across, 9 down and 24 deep, slices deeper further away.
void lightsHere(float3 place)
{
    clusterCell = int2(-1, -1);
    if (clusters.x < 0.5)
    {
        return;
    }
    float3 d = place - eye.xyz;
    float depth = dot(d, cameraForward.xyz);
    float2 seen = float2(dot(d, cameraRight.xyz) / dot(cameraRight.xyz, cameraRight.xyz), dot(d, cameraUp.xyz) / dot(cameraUp.xyz, cameraUp.xyz)) / max(depth, 0.01);
    int x = clamp(int(floor((seen.x * 0.5 + 0.5) * 16.0)), 0, 15);
    int y = 8 - clamp(int(floor((seen.y * 0.5 + 0.5) * 9.0)), 0, 8);
    int z = depth <= clusters.y ? 0 : clamp(int(log(depth / clusters.y) * clusters.z), 0, 23);
    clusterCell = int2(x * 8, z * 9 + y);
}

// How many lights a pixel may have: 32 in a part of the view, or a mesh's 8.
int lightSlots()
{
    return clusterCell.x >= 0 ? 32 : 8;
}

// The light at a place in a pixel's list, -1 for none.
int lightAt(int i)
{
    int index;
    [branch] if (clusterCell.x >= 0)
    {
        float4 four = clusterMap.Load(int3(clusterCell.x + (i >> 2), clusterCell.y, 0));
        index = int(four[i & 3] * 255.0 + 0.5);
        index = index >= 255 ? -1 : index;
    }
    else
    {
        int4 eight = i < 4 ? lights : moreLights;
        index = eight[i & 3];
    }
    return index;
}

// The shadow of a light with tiles of its own: a spotlight's one, or the one of six faces round a light that sees the
// place. Sixteen tiles of 512 in the sixth layer.
float tileShadowAt(int index, float3 place)
{
    int t = int(lightTile[index].x);
    if (lightTile[index].y > 1.5)
    {
        float3 d = place - lightPlace[index].xyz;
        float3 a = abs(d);
        t += a.x >= a.y && a.x >= a.z ? (d.x > 0.0 ? 0 : 1) : a.y >= a.z ? (d.y > 0.0 ? 2 : 3) : (d.z > 0.0 ? 4 : 5);
    }
    t = clamp(t, 0, 15);
    float4 seen = mul(tileShadow[t], float4(place, 1.0));
    float3 at = seen.xyz / max(seen.w, 0.0001);
    if (seen.w <= 0.0 || at.z < 0.0 || at.z > 1.0 || (lightTile[index].y < 1.5 && (any(at.xy < 0.0) || any(at.xy > 1.0))))
    {
        return 1.0;
    }
    at.xy = clamp(at.xy, 2.0 / 512.0, 1.0 - 2.0 / 512.0) * 0.25 + float2(float(t & 3), float(t >> 2)) * 0.25;
    return shadowIn(at, 5.0, 0.00012);
}

// How much of a light reaches a place, and the way to it: less the further it is, and, from a spotlight, nothing
// outside its cone, fading in to where it is full.
float reachOf(int index, float3 place, float2 shadows, out float3 way)
{
    float3 to = lightPlace[index].xyz - place;
    float far = length(to);
    way = to / max(far, 0.0001);
    float reach = saturate(1.0 - far * lightPlace[index].w);
    reach *= reach;
    float4 aim = lightAim[index];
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
float3 ambientOf(float3 n)
{
    if (probeLight[0].w > 0.5)
    {
        float3 q = n * n;
        return q.x * (n.x >= 0.0 ? probeLight[0].rgb : probeLight[1].rgb) + q.y * (n.y >= 0.0 ? probeLight[2].rgb : probeLight[3].rgb) +
               q.z * (n.z >= 0.0 ? probeLight[4].rgb : probeLight[5].rgb);
    }
    return lerp(ambientGround.rgb, ambientSky.rgb, n.y * 0.5 + 0.5);
}

// One of the six ways' light, at a place among the probes in steps: the volume has six slabs, one a way, each light's
// square root over the brightest. Kept to the middles of a slab's edge pixels, so that none blends with the next.
float3 probeSlab(float3 g, float slab)
{
    float3 c = volumeImage.SampleLevel(volumeSampler, float3(g.xy / probeBox[1].xy, (g.z + slab * probeBox[1].z) / (6.0 * probeBox[1].z)), 0).rgb;
    return c * c;
}

// The light from all round a way at a place: from the probes round that very place, where they are in the volume.
float3 ambientAt(float3 place, float3 n)
{
    float3 light = ambientOf(n);
    if (probeBox[1].w > 0.0)
    {
        float3 g = clamp((place - probeBox[0].xyz) * probeBox[0].w, 0.0, probeBox[1].xyz - 1.0) + 0.5;
        float3 q = n * n;
        light = (q.x * probeSlab(g, n.x >= 0.0 ? 0.0 : 1.0) + q.y * probeSlab(g, n.y >= 0.0 ? 2.0 : 3.0) + q.z * probeSlab(g, n.z >= 0.0 ? 4.0 : 5.0)) * probeBox[1].w;
    }
    return light;
}

float3 shade(float3 albedo, float3 normal, float3 place, float shine, float shadow)
{
    float3 toEye = normalize(eye.xyz - place);
    float3 light = ambientAt(place, normal) * rayOpen(place, normal);
    float facing = saturate(dot(normal, sunDirection.xyz));
    light += sunColor.rgb * (facing * shadow);
    float3 result = albedo * light;
    if (shine > 0.0)
    {
        float3 half3 = normalize(sunDirection.xyz + toEye);
        result += sunColor.rgb * (pow(saturate(dot(normal, half3)), 8.0 + shine * 120.0) * shine * shadow * step(0.001, facing));
    }
    return result;
}

float3 sky(float3 direction)
{
    float up = max(direction.y + 0.08, 0.0);
    float3 color = lerp(skyHorizon.rgb, skyTop.rgb, 1.0 - exp(-3.6 * up * up / (up + 0.2)));
    float sun = saturate(dot(direction, sunDirection.xyz));
    color += sunColor.rgb * (pow(sun, 900.0) * 2.0 + pow(sun, 24.0) * 0.18);
    return color;
}

// --- Haze: air with light in it ---
// Between the eye and a place, each step hides some of what is behind and sends some light on toward the eye: of the
// light all round, of the sun's where its shadows don't fall, and of each light that reaches there, inside a
// spotlight's cone. More of it goes on ahead than back, as haze.w says. Each pixel starts its steps a little further
// on than its neighbours, so that they don't show as bands.

// How much of the light goes from one way into another, the cosine between them: 1 on average.
float hazeAhead(float cosine)
{
    float g = haze.w;
    float d = max(1.0 + g * g - 2.0 * g * cosine, 0.0001);
    return (1.0 - g * g) / (d * sqrt(d));
}

float hazeThickness(float3 p)
{
    return haze.x * exp(-max(p.y - haze.y, 0.0) * haze.z);
}

// Whether the sun reaches a place in the haze: one look at a map, the near one where it covers the place.
float hazeSun(float3 p)
{
    if (sunDirection.w <= 0.0)
    {
        return 1.0;
    }
#ifdef NX_RAYS
    if (rayInfo.x > 0.5)
    {
        return lerp(1.0 - sunDirection.w, 1.0, rayClear(p, p + sunDirection.xyz * rayInfo.w));
    }
#endif
    float layer = 0.0;
    float3 at = mul(shadowMatrix, float4(p, 1.0)).xyz;
    if (shadowMore.x > 0.5)
    {
        float3 near = mul(shadowNear, float4(p, 1.0)).xyz;
        float2 inside = abs(near.xy * 2.0 - 1.0);
        if (max(inside.x, inside.y) < 0.95 && near.z > 0.0 && near.z < 1.0)
        {
            at = near;
            layer = 1.0;
        }
    }
    if (any(at < 0.0) || any(at > 1.0))
    {
        return 1.0;
    }
    float depth = shadowMap.SampleLevel(shadowSampler, float3(at.xy, layer), 0.0).r;
    return at.z - 0.001 <= depth ? 1.0 : 1.0 - sunDirection.w;
}

// Whether a light reaches a place in the haze, for the one whose shadows are drawn.
float hazeLightShadow(int index, float3 p)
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

float3 hazeOver(float3 color, float3 place, float2 pixel)
{
    float3 result = color;
    [branch] if (haze.x > 0.0)
    {
        float3 ray = place - eye.xyz;
        float far = length(ray);
        float3 way = ray / max(far, 0.0001);
        int steps = int(hazeColor.w);
        float stride = far / float(steps);
        float start = frac(52.9829189 * frac(dot(floor(pixel), float2(0.06711056, 0.00583715))));
        float3 around = (ambientSky.rgb + ambientGround.rgb) * 0.5;
        float sunAhead = hazeAhead(dot(way, sunDirection.xyz));
        float3 sent = 0.0;
        float through = 1.0;
        [loop] for (int i = 0; i < steps; i++)
        {
            float3 p = eye.xyz + way * ((float(i) + start) * stride);
            float thick = hazeThickness(p) * stride;
            float3 light = around + sunColor.rgb * (sunAhead * hazeSun(p));
            sent += light * (thick * through);
            through *= exp(-thick);
        }
        // Each light, only along the part of the way within its reach.
        int lightCount = min(int(clusters.w), kLights);
        [loop] for (int k = 0; k < lightCount; k++)
        {
            float4 at = lightPlace[k];
            float3 c = lightColor[k].rgb;
            if (dot(c, c) <= 0.0)
            {
                continue;
            }
            float range = 1.0 / at.w;
            float along = dot(at.xyz - eye.xyz, way);
            float3 nearest = eye.xyz + way * along - at.xyz;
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
            float3 got = 0.0;
            [loop] for (int j = 0; j < lightSteps; j++)
            {
                float t = from + (float(j) + start) * bit;
                float3 p = eye.xyz + way * t;
                float3 toLight = at.xyz - p;
                float d = length(toLight);
                float3 w = toLight / max(d, 0.0001);
                float reach = saturate(1.0 - d * at.w);
                reach *= reach;
                float4 aim = lightAim[k];
                if (aim.w > -1.5)
                {
                    reach *= smoothstep(aim.w, lightColor[k].w, dot(-w, aim.xyz));
                }
                [branch] if (reach > 0.0001)
                {
                    got += reach * hazeAhead(dot(way, w)) * hazeThickness(p) * exp(-haze.x * t) * hazeLightShadow(k, p);
                }
            }
            sent += c * (got * bit);
        }
        result = color * through + sent * hazeColor.rgb;
    }
    return result;
}

Texture2D normalMap : register(t3);
Texture2D materialMap : register(t4);
Texture2D emissiveMap : register(t7);
Texture2D occlusionMap : register(t8);
Texture2D skyPicture : register(t9);
SamplerState skySampler : register(s6);
float4 readNormal(float2 uv) { return normalMap.Sample(imageSampler, uv); }
float4 readMaterial(float2 uv) { return materialMap.Sample(imageSampler, uv); }
float4 readEmissive(float2 uv) { return emissiveMap.Sample(imageSampler, uv); }
float4 readOcclusion(float2 uv) { return occlusionMap.Sample(imageSampler, uv); }
float3 readSky(float2 at, float lod) { return skyPicture.SampleLevel(skySampler, at, lod).rgb; }

// --- Lit physically, as glTF's metal and roughness: the sun and lights by GGX, the sky shown in what shines. ---
static const float kPi = 3.14159265;

// A normal map's, as glTF's: across its picture and up it, found from how place and uv change from pixel to pixel.
float3 mapped(float3 normal, float3 place, float2 uv)
{
    float3 dx = ddx(place);
    float3 dy = ddy(place);
    float2 tx = ddx(uv);
    float2 ty = ddy(uv);
    float3 px = cross(dy, normal);
    float3 py = cross(normal, dx);
    // Which way round the screen's rows go, as the GPU draws: the frame turned to match.
    float side = dot(dx, px) < 0.0 ? -1.0 : 1.0;
    float3 across = (px * tx.x + py * ty.x) * side;
    float3 along = (px * tx.y + py * ty.y) * side;
    float most = max(dot(across, across), dot(along, along));
    float scale = most > 1e-20 ? rsqrt(most) : 0.0;
    float3 m = readNormal(uv).xyz * 2.0 - 1.0;
    m.xy *= material.z * step(1e-20, most);
    return normalize(across * (m.x * scale) - along * (m.y * scale) + normal * m.z);
}

// Which ways its picture runs over a surface, across it and down it, each of length 1.
void pictureWays(float3 normal, float3 place, float2 uv, out float3 across, out float3 along)
{
    float3 dx = ddx(place);
    float3 dy = ddy(place);
    float2 tx = ddx(uv);
    float2 ty = ddy(uv);
    float3 px = cross(dy, normal);
    float3 py = cross(normal, dx);
    float side = dot(dx, px) < 0.0 ? -1.0 : 1.0;
    across = (px * tx.x + py * ty.x) * side;
    along = (px * tx.y + py * ty.y) * side;
    across *= rsqrt(max(dot(across, across), 1e-20));
    along *= rsqrt(max(dot(along, along), 1e-20));
}

// An eye's iris lies deeper than its clear front: where in its picture is seen through the front, from where the eye is.
float2 irisSeen(float3 normal, float3 place, float2 uv)
{
    float3 across, along;
    pictureWays(normal, place, uv, across, along);
    float3 toEye = normalize(eye.xyz - place);
    float inside = 1.0 - smoothstep(0.85, 1.15, length(uv - materialMore.xy) / materialMore.z);
    float2 way = float2(dot(toEye, across), dot(toEye, along));
    return uv - way / max(dot(normal, toEye), 0.3) * (materialMore.w * inside);
}

// An eye's clear front, rounder than the eye, so it bulges over the iris: the way it faces here.
static float3 corneaWay = float3(0.0, 0.0, 1.0);

// How much light an eye's lids let reach it: less away from the iris, least from above.
float lidShade(float2 uv)
{
    float2 d = (uv - materialMore.xy) / materialMore.z;
    d.y *= d.y < 0.0 ? 1.5 : 1.0;
    return lerp(1.0, 0.45, smoothstep(1.3, 3.2, length(d)));
}

// Hair: the way its strands run here, and how much light they catch from a way, the most where it falls across them
// (Kajiya and Kay's).
static float3 hairWay = float3(0.0, 1.0, 0.0);
static float hairHere = 0.0;   // skin: how much of it is hair here
float strandShine(float3 t, float3 h, float sharp)
{
    float th = dot(t, h);
    return pow(sqrt(saturate(1.0 - th * th)), sharp) * smoothstep(-1.0, 0.0, th);
}

// Where a way is in a sky picture: round it across, top to bottom down it.
float2 skyPlace(float3 way)
{
    return float2(frac(atan2(-way.z, -way.x) / (2.0 * kPi)), acos(clamp(way.y, -1.0, 1.0)) / kPi);
}

// What is seen of the sky a way: its picture, blurred the rougher; its colours; or else the light around.
float3 skyAt(float3 way, float rough)
{
    float3 around = ambientOf(way);
    float3 seen = around;
    if (skyInfo.x > 0.5)
    {
        seen = readSky(skyPlace(way), rough * skyInfo.y);
        // A picture without smaller copies: the rougher, the wider a ring of ways round it, all together.
        if (skyInfo.y < 1.0 && rough > 0.1)
        {
            float3 side = normalize(cross(way, abs(way.y) < 0.9 ? float3(0.0, 1.0, 0.0) : float3(1.0, 0.0, 0.0)));
            float3 other = cross(way, side);
            float spread = rough * rough * 0.9;
            for (int i = 0; i < 8; i++)
            {
                float turn = float(i) * 0.785398;
                float3 near = normalize(way + (side * cos(turn) + other * sin(turn)) * spread);
                seen += readSky(skyPlace(near), 0.0);
            }
            seen /= 9.0;
        }
    }
    else if (skyInfo.z > 0.5)
    {
        float up = max(way.y + 0.08, 0.0);
        float3 clear = lerp(skyHorizon.rgb, skyTop.rgb, 1.0 - exp(-3.6 * up * up / (up + 0.2)));
        clear = way.y < -0.05 ? around : clear;
        seen = lerp(clear, around, rough);
    }
    return seen;
}

// What shines in a reflection box shows its picture: the way it looks, from where it is, to the box's walls, and that
// place seen from where the picture was taken, so that the room is where it is rather than far off. Elsewhere, the sky.
float3 mirroredAt(float3 place, float3 way, float rough)
{
    float3 seen;
    if (reflectBox[1].w > 0.5)
    {
        float3 w = lerp(float3(1e-5, 1e-5, 1e-5), way, step(1e-5, abs(way)));
        float3 far = max((reflectBox[1].xyz - place) / w, (reflectBox[0].xyz - place) / w);
        float t = max(min(min(far.x, far.y), far.z), 0.0);
        seen = readSky(skyPlace(normalize(place + way * t - reflectBox[2].xyz)), rough * reflectBox[0].w);
    }
    else
    {
        seen = skyAt(way, rough);
    }
    return seen;
}

// One light, from a way: what it gives, spread and caught as a surface so rough and so metal does.
float3 litBy(float3 albedo, float3 f0, float metal, float a2, float k, float3 normal, float3 toEye, float nv, float3 way, float3 light)
{
    float nl = saturate(dot(normal, way));
    float3 h = normalize(way + toEye);
    float nh = saturate(dot(normal, h));
    float vh = saturate(dot(toEye, h));
    float d = nh * nh * (a2 - 1.0) + 1.0;
    float spread = a2 / (kPi * d * d);
    float seen = (nv / (nv * (1.0 - k) + k)) * (nl / (nl * (1.0 - k) + k));
    float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    float3 specular = fresnel * (spread * seen / max(4.0 * nv * nl, 0.0001));
    // Skin: light goes in and comes out further round, red furthest, so its edge between lit and not is soft and warm.
    float3 diffuse = float3(nl, nl, nl);
    float3 shine = specular * kPi * nl;
    if (abs(material.w - 2.0) < 0.5)
    {
        float3 wrap = float3(0.5, 0.22, 0.12);
        diffuse = saturate((dot(normal, way) + wrap) / (1.0 + wrap)) / (1.0 + wrap * 0.5);
    }
    else if (abs(material.w - 3.0) < 0.5)
    {
        // An eye's wet front: a small sharp highlight over what is under it.
        float wh = saturate(dot(corneaWay, h));
        float wd = wh * wh * (0.0039 - 1.0) + 1.0;   // as rough as 0.25
        shine += (0.04 + 0.96 * pow(1.0 - vh, 5.0)) * (0.0039 / (kPi * wd * wd)) * 0.25 * kPi * saturate(dot(corneaWay, way));
    }
    float hair = abs(material.w - 4.0) < 0.5 ? 1.0 : hairHere;
    if (hair > 0.0)
    {
        // Hair: light comes round it, and its strands shine across, white, and further down them in their own colour.
        float wrapped = saturate((dot(normal, way) + 0.5) / 1.5);
        diffuse = lerp(diffuse, float3(wrapped, wrapped, wrapped) * 0.85, hair);
        shine = lerp(shine, (strandShine(normalize(hairWay + normal * 0.1), h, 90.0) * 0.2 + albedo * strandShine(normalize(hairWay - normal * 0.15), h, 20.0) * 0.5) * wrapped, hair);
    }
    return ((1.0 - fresnel) * (1.0 - metal) * albedo * diffuse + shine) * light;
}

// How much of the sky a surface shows, all ways at once: Karis's fit.
float3 shown(float3 f0, float rough, float nv)
{
    float4 r = rough * float4(-1.0, -0.0275, -0.572, 0.022) + float4(1.0, 0.0425, 1.04, -0.04);
    float most = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    float2 ab = float2(-1.04, 1.04) * most + r.zw;
    return f0 * ab.x + ab.y;
}


// A panel of light (Entity::panelLight): a rectangle shining from its face, the way its aim says, half its width along
// side.xyz and half its height in side.w. What it lights sees it whole: how much of a surface's sky it fills, by the
// panel's outline (its form factor), and a highlight from the point on it nearest where the surface mirrors, as wide
// as it is (Karis's representative point), rather than from a point.
float panelEdge(float3 a, float3 b)
{
    float c = clamp(dot(a, b), -0.9999, 0.9999);
    return acos(c) / max(sqrt(1.0 - c * c), 0.0001);
}

float3 panelLit(float4 lightAt, float3 color, float3 aim, float4 side, float3 albedo, float3 f0, float metal, float a2, float k,
                float3 normal, float3 toEye, float nv, float3 place)
{
    float3 middle = lightAt.xyz;
    float3 across = side.xyz;
    float3 up = normalize(cross(aim, across)) * side.w;
    float3 toMiddle = middle - place;
    float window = saturate(1.0 - length(toMiddle) * lightAt.w);
    window *= window;
    if (dot(toMiddle, aim) >= 0.0 || window <= 0.0)
    {
        return float3(0.0, 0.0, 0.0);
    }
    float area = max(4.0 * length(across) * side.w, 0.0001);
    // How much of what the surface sees the panel fills, cosine weighted: Lambert's sum over its edges.
    // Its corners go round the way it aims, so the sum points away from it, seen from in front: hence the minus.
    float3 first = normalize(toMiddle - across - up);
    float3 c1 = normalize(toMiddle + across - up);
    float sum = dot(cross(first, c1), normal) * panelEdge(first, c1);
    float3 c2 = normalize(toMiddle + across + up);
    sum += dot(cross(c1, c2), normal) * panelEdge(c1, c2);
    c1 = normalize(toMiddle - across + up);
    sum += dot(cross(c2, c1), normal) * panelEdge(c2, c1);
    sum += dot(cross(c1, first), normal) * panelEdge(c1, first);
    float filled = max(-sum, 0.0) / (2.0 * kPi);
    float3 diffuse = albedo * (1.0 - metal) * (filled * kPi / area);
    // The highlight: where the mirrored way meets the panel, kept on it.
    float3 mirrored = reflect(-toEye, normal);
    float meets = dot(mirrored, aim);
    float3 hit = meets < -0.0001 ? place + mirrored * (dot(toMiddle, aim) / meets) : place + mirrored * length(toMiddle);
    float3 off = hit - middle;
    float3 nearest = middle + across * clamp(dot(off, across) / dot(across, across), -1.0, 1.0) + up * clamp(dot(off, up) / dot(up, up), -1.0, 1.0);
    float3 toNearest = nearest - place;
    float far = max(length(toNearest), 0.0001);
    float3 way = toNearest / far;
    float nl = saturate(dot(normal, way));
    float alpha = sqrt(a2);
    float wide = saturate(alpha + sqrt(area / kPi) / (2.0 * far));
    float wide2 = wide * wide;
    float3 h = normalize(way + toEye);
    float nh = saturate(dot(normal, h));
    float vh = saturate(dot(toEye, h));
    float d = nh * nh * (wide2 - 1.0) + 1.0;
    float spread = wide2 / (kPi * d * d) * (alpha * alpha) / wide2;
    float seen = (nv / (nv * (1.0 - k) + k)) * (nl / (nl * (1.0 - k) + k));
    float3 fresnel = f0 + (1.0 - f0) * pow(1.0 - vh, 5.0);
    float3 shine = fresnel * (spread * seen / max(4.0 * nv * nl, 0.0001)) * kPi * nl;
    float faces = saturate(dot(-way, aim));
    shine *= faces / max(far * far, area / kPi);
    return ((1.0 - fresnel) * diffuse + shine) * color * window;
}

float3 pointLit(float3 albedo, float3 f0, float metal, float a2, float k, float3 normal, float3 toEye, float nv, float3 place)
{
    float3 color = float3(0.0, 0.0, 0.0);
    float2 shadows = lightShadows(place);
    lightsHere(place);
    int slots = lightSlots();
    // A loop as it is: unrolled, NVIDIA's drivers lit what is drawn physically outside a spotlight's cone.
    [loop] for (int i = 0; i < slots; i++)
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
            float3 way;
            float reach = reachOf(index, place, shadows, way);
            color += litBy(albedo, f0, metal, a2, k, normal, toEye, nv, way, lightColor[index].rgb * reach);
        }
    }
    return color;
}

#ifdef NX_RAYS
// Halfway between two ways, or nothing where they are opposite.
float3 halfWay(float3 a)
{
    return a * (1.0 / sqrt(max(dot(a, a), 1e-8)));
}

// What a ray hits: the thing, where, which way it faces (towards the ray) and its colour; false for nothing.
bool rayHitAt(float3 from, float3 way, out RayThing thing, out float3 place, out float3 normal, out float3 albedo)
{
    RayDesc ray;
    ray.Origin = from;
    ray.Direction = way;
    ray.TMin = 0.0;
    ray.TMax = rayInfo.w;
    RayQuery<RAY_FLAG_FORCE_OPAQUE> q;
    q.TraceRayInline(rayScene, RAY_FLAG_NONE, 0xFF, ray);
    q.Proceed();
    thing = rayThings[0];
    place = from;
    normal = -way;
    albedo = float3(0.0, 0.0, 0.0);
    if (q.CommittedStatus() != COMMITTED_TRIANGLE_HIT)
    {
        return false;
    }
    thing = rayThings[q.CommittedInstanceID()];
    uint first = asuint(thing.material.z) + q.CommittedPrimitiveIndex() * 3;
    float2 b = q.CommittedTriangleBarycentrics();
    float3 weights = float3(1.0 - b.x - b.y, b.x, b.y);
    float3 n = float3(0.0, 0.0, 0.0);
    float4 tint = float4(0.0, 0.0, 0.0, 0.0);
    // Its three corners: each a vertex of 36 bytes, read through its indices, two to a word.
    [unroll] for (int k = 0; k < 3; k++)
    {
        uint i = first + uint(k);
        uint pair = rayBuffers[NonUniformResourceIndex(thing.where.y)].Load((i >> 1) * 4);
        uint v = thing.where.z + ((i & 1) == 0 ? pair & 0xFFFF : pair >> 16) * 36;
        n += asfloat(rayBuffers[NonUniformResourceIndex(thing.where.x)].Load3(v + 12)) * weights[k];
        uint c = rayBuffers[NonUniformResourceIndex(thing.where.x)].Load(v + 24);
        tint += float4(c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF, c >> 24) / 255.0 * weights[k];
    }
    normal = normalize(mul((float3x3)q.CommittedObjectToWorld3x4(), n));
    normal = dot(normal, way) > 0.0 ? -normal : normal;
    place = from + way * q.CommittedRayT();
    albedo = thing.color.rgb * tint.rgb;
    return true;
}

// The light reaching a place facing a way: the sun's (by a ray of its own), the lights', and from all round; and the
// highlights they make there, seen from a way, as sharp as power says.
float3 rayLight(float3 place, float3 normal, float3 toEye, float power, out float3 shine)
{
    float3 light = lerp(ambientGround.rgb, ambientSky.rgb, normal.y * 0.5 + 0.5);
    shine = float3(0.0, 0.0, 0.0);
    float facing = max(dot(normal, sunDirection.xyz), 0.0);
    if (facing > 0.0)
    {
        float3 sun = sunColor.rgb * facing * lerp(1.0 - max(sunDirection.w, 0.0), 1.0, rayClear(place + normal * 0.03, place + sunDirection.xyz * rayInfo.w));
        light += sun;
        shine += sun * pow(saturate(dot(normal, halfWay(sunDirection.xyz + toEye))), power);
    }
    [loop] for (int l = 0; l < 16; l++)
    {
        float3 to = lightPlace[l].xyz - place;
        float far = length(to);
        float reach = saturate(1.0 - far * lightPlace[l].w);
        reach *= reach;
        float3 w = to / max(far, 0.0001);
        float4 aim = lightAim[l];
        if (aim.w > -1.5)
        {
            reach *= smoothstep(aim.w, lightColor[l].w, dot(-w, aim.xyz));
        }
        float3 lit = lightColor[l].rgb * (reach * max(dot(normal, w), 0.0));
        light += lit;
        shine += lit * pow(saturate(dot(normal, halfWay(w + toEye))), power);
    }
    return light;
}

// What a ray sees, its colour only: what it hits, lit; or else the sky. What a mirror seen in a mirror shows.
float3 rayColorOnce(float3 from, float3 way, float rough)
{
    RayThing thing;
    float3 place, normal, albedo;
    if (!rayHitAt(from, way, thing, place, normal, albedo))
    {
        return skyAt(way, rough);
    }
    float3 shine;
    return albedo * rayLight(place, normal, -way, 1.0, shine) + thing.emissive.rgb;
}

// What a ray sees: what it hits, lit, with its shine as well as its colour: metal mirrors in its own colour, all else a
// little, more at a slant; the lights' highlights in it, and what it mirrors, by one more ray where it is smooth (else
// the sky); or else the sky.
float3 rayColor(float3 from, float3 way, float rough)
{
    RayThing thing;
    float3 place, normal, albedo;
    if (!rayHitAt(from, way, thing, place, normal, albedo))
    {
        return skyAt(way, rough);
    }
    float metal = saturate(thing.material.x);
    float shiny = max(thing.material.y, 0.12);
    float power = clamp(2.0 / (shiny * shiny * shiny * shiny) - 2.0, 1.0, 512.0);   // not 0: the GPU takes 0 to the 0th as nothing
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metal);
    float3 toEye = -way;
    float nv = saturate(dot(normal, toEye));
    float3 shine;
    float3 light = rayLight(place, normal, toEye, power, shine);
    float3 fresnel = f0 + (max(float3(1.0 - shiny, 1.0 - shiny, 1.0 - shiny), f0) - f0) * pow(1.0 - nv, 5.0);
    float3 again = reflect(way, normal);
    float3 mirrored = skyAt(again, shiny);
    [branch] if (shiny < 0.5 && max(fresnel.r, max(fresnel.g, fresnel.b)) > 0.1)
    {
        mirrored = lerp(rayColorOnce(place + normal * 0.03, again, shiny), mirrored, smoothstep(0.25, 0.5, shiny));
    }
    // Highlights kept below what a picture of light brighter than white can hold, summed over many pixels.
    float3 glints = min(shine * f0 * ((power + 8.0) / 8.0), float3(16.0, 16.0, 16.0));
    return albedo * light * (1.0 - metal) + glints + mirrored * fresnel + thing.emissive.rgb;
}
#endif

float3 physical(float3 albedo, float3 normal, float3 place, float2 uv)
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
        float3 across, along;
        pictureWays(normal, place, uv, across, along);
        float2 d = (uv - materialMore.xy) / materialMore.z;
        corneaWay = normalize(normal + (across * d.x + along * d.y) * (0.55 * (1.0 - smoothstep(0.9, 1.3, length(d)))));
    }
    // Over all of it, not only where it is hair: how the picture runs is found from neighbouring pixels.
    if (abs(material.w - 4.0) < 0.5 || (abs(material.w - 2.0) < 0.5 && materialMore.x > 0.5))
    {
        float3 across;
        pictureWays(normal, place, uv, across, hairWay);
    }
    // Skin's wrinkles: its occlusion map's green, blue and alpha, each as deep as its area's morphs say, are grooves
    // its normal bends into (as Mikkelsen bumps from a height) and that are darker inside.
    float wrinkle = 0.0;
    if (abs(material.w - 2.0) < 0.5 && maps.w > 0.5 && materialMore.y + materialMore.z + materialMore.w > 0.001)
    {
        wrinkle = dot(readOcclusion(uv).gba, materialMore.yzw);
        float3 dx = ddx(place);
        float3 dy = ddy(place);
        float3 r1 = cross(dy, normal);
        float3 r2 = cross(normal, dx);
        float det = dot(dx, r1);
        float3 grad = sign(det) * (ddx(wrinkle) * r1 + ddy(wrinkle) * r2);
        normal = normalize(abs(det) * normal + grad * 0.0012);
    }
    float metal = material.x;
    float rough = material.y;
    if (maps.y > 0.5)
    {
        float4 m = readMaterial(uv);
        metal *= m.b;
        rough *= m.g;
        hairHere = abs(material.w - 2.0) < 0.5 && materialMore.x > 0.5 ? m.r : 0.0;
    }
    rough = clamp(rough, 0.045, 1.0);
    float a = rough * rough;
    float a2 = a * a;
    float k = (rough + 1.0) * (rough + 1.0) / 8.0;
    float3 toEye = normalize(eye.xyz - place);
    float nv = max(dot(normal, toEye), 0.0001);
    float3 f0 = lerp(float3(0.04, 0.04, 0.04), albedo, metal);
    float shadow = shadowAt(place, saturate(dot(normal, sunDirection.xyz)));
    shadow = surface.z > 1.5 ? 0.0 : shadow;
    float3 color = litBy(albedo, f0, metal, a2, k, normal, toEye, nv, sunDirection.xyz, sunColor.rgb * shadow);
    color += pointLit(albedo, f0, metal, a2, k, normal, toEye, nv, place);
    float occluded = 1.0;
    if (maps.w > 0.5)
    {
        occluded = lerp(1.0, readOcclusion(uv).r, emissive.w);
    }
    occluded *= 1.0 - 0.35 * wrinkle;
    occluded *= rayOpen(place, normal);
    float3 around = ambientAt(place, normal);
    float3 mirrored = mirroredAt(place, reflect(-toEye, normal), rough);
#ifdef NX_RAYS
    // What is really there, where it is smooth enough to show it: the rougher, the more only the sky.
    if (rayInfo.y > 0.5 && rough < 0.7)
    {
        mirrored = lerp(rayColor(place + normal * 0.03, reflect(-toEye, normal), rough), mirrored, smoothstep(0.25, 0.7, rough));
    }
#endif
    color += (albedo * (1.0 - metal) * around + mirrored * shown(f0, rough, nv)) * occluded;
    if (abs(material.w - 3.0) < 0.5)
    {
        // And the sky in its wet front.
        color += skyAt(reflect(-toEye, corneaWay), 0.1) * ((0.04 + 0.96 * pow(1.0 - saturate(dot(corneaWay, toEye)), 5.0)) * occluded * lid);
    }
    float3 own = emissive.rgb;
    if (maps.z > 0.5)
    {
        own *= readEmissive(uv).rgb;
    }
    return color + own;
}

float4 finish(MeshOut input, float4 base, float glow)
{
#ifdef NX_RAYS
    rayPixel = input.position.xy;
#endif
    float3 color = base.rgb;
    if (surface.z > 0.5 && material.w > 0.5)
    {
        color = physical(base.rgb, normalize(input.normal), input.place, input.uv);
    }
    else if (surface.z > 0.5)
    {
        float3 normal = normalize(input.normal);
        float shadow = shadowAt(input.place, saturate(dot(normal, sunDirection.xyz)));
        shadow = surface.z > 1.5 ? 0.0 : shadow;
        color = shade(base.rgb, normal, input.place, surface.y, shadow);
        float2 shadows = lightShadows(input.place);
        lightsHere(input.place);
        int slots = lightSlots();
        [loop] for (int i = 0; i < slots; i++)
        {
            int index = lightAt(i);
            if (index < 0 && clusterCell.x >= 0)
            {
                break;   // the rest of a part's are empty
            }
            if (index >= 0)
            {
                float3 way;
                float reach = reachOf(index, input.place, shadows, way);
                color += base.rgb * lightColor[index].rgb * (saturate(dot(normal, way)) * reach);
            }
        }
    }
    color = lerp(color, base.rgb, glow);
    if (surface.w > 0.5)
    {
        float fog = saturate((distance(eye.xyz, input.place) - fogRange.x) * fogRange.y);
        color = lerp(color, fogColor.rgb, fog);
        color = hazeOver(color, input.place, input.position.xy);
    }
    // Skin, marked for the light under it to be spread after (Space::skinScatter): alpha one half, but not its hair.
    float alpha = base.a;
    if (hazeMore.y > 0.5 && surface.z > 0.5 && abs(material.w - 2.0) < 0.5 && hairHere < 0.5)
    {
        alpha = 0.5;
    }
    return float4(color, alpha);
}

float4 meshPs(MeshOut input) : SV_Target
{
    float2 uv = input.uv;
    if (surface.z > 0.5 && abs(material.w - 3.0) < 0.5)
    {
        uv = irisSeen(normalize(input.normal), input.place, uv);
    }
    float4 base = volume.w > 0 ? volumeImage.Sample(volumeSampler, input.place * volume.w + volume.xyz) * input.color : image.Sample(imageSampler, uv) * input.color;
    if (base.a < wind.z)
    {
        discard;
    }
    return finish(input, base, surface.x);
}

struct ScreenOut
{
    float2 at : TEXCOORD0;
    float4 position : SV_Position;
};

// A triangle that covers the screen, as far away as can be.
ScreenOut screenVs(uint id : SV_VertexID)
{
    ScreenOut output;
    float2 corner = float2(id == 1 ? 3.0 : -1.0, id == 2 ? 3.0 : -1.0);
    output.at = corner;
    output.position = float4(corner, 1.0, 1.0);
    return output;
}

float3 rayOf(float2 at)
{
    return normalize(cameraForward.xyz + cameraRight.xyz * at.x + cameraUp.xyz * at.y);
}

float4 skyPs(ScreenOut input) : SV_Target
{
    float3 way = rayOf(input.at);
    return float4(hazeOver(sky(way), eye.xyz + way * hazeMore.x, input.position.xy), 1.0);
}

// --- Shapes by their distance ---

// How far it is to a shape.
float shapeDistance(int i, float3 p)
{
    uint kind = uint(shapePlace[i].w) % 8u;
    float3 d = p - shapePlace[i].xyz;
    float2 turn = shapeMore[i].xy;
    d.xz = float2(d.x * turn.x - d.z * turn.y, d.x * turn.y + d.z * turn.x);
    float3 size = shapeSize[i].xyz;
    if (kind == 0)
    {
        return length(d) - size.x;
    }
    if (kind == 1)
    {
        float3 q = abs(d) - size;
        return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0) - 0.03;
    }
    if (kind == 2)
    {
        return length(float2(length(d.xz) - size.x, d.y)) - size.y;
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
    float2 w = abs(float2(length(d.xz), d.y)) - size.xy;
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

Near nearTo(float3 from, float3 way, float far)
{
    Near found;
    found.mask = 0u;
    found.first = far;
    found.last = 0.0;
    found.plane = -1.0;
    int count = int(fieldInfo.x);
    bool everywhere = fieldInfo.w > 0.0;
    [loop] for (int i = 0; i < count; i++)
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
            float3 d = shapePlace[i].xyz - from;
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

float fieldDistance(float3 p, uint mask)
{
    float again = fieldInfo.w;
    if (again > 0.0)
    {
        p.xz -= again * floor(p.xz / again + 0.5);
    }
    float found = 500.0;
    int count = int(fieldInfo.x);
    [loop] for (int i = 0; i < count; i++)
    {
        if ((mask & (1u << uint(i))) == 0u)
        {
            continue;
        }
        float far = shapeDistance(i, p);
        float soft = max(shapeSize[i].w, 0.0001);
        uint operation = uint(shapePlace[i].w) / 8u;
        far = operation == 1 ? -far : far;
        // Joined is the nearest of the two; cut and kept are the farthest.
        float way_ = operation == 0 ? 1.0 : -1.0;
        float h = clamp(0.5 + 0.5 * way_ * (found - far) / soft, 0.0, 1.0);
        found = lerp(found, far, h) - way_ * soft * h * (1.0 - h);
    }
    return found;
}

float3 fieldAlbedo(float3 p, uint mask)
{
    float again = fieldInfo.w;
    if (again > 0.0)
    {
        p.xz -= again * floor(p.xz / again + 0.5);
    }
    float found = 500.0;
    float3 color = float3(0.0, 0.0, 0.0);
    int count = int(fieldInfo.x);
    [loop] for (int i = 0; i < count; i++)
    {
        if ((mask & (1u << uint(i))) == 0u)
        {
            continue;
        }
        float far = shapeDistance(i, p);
        float soft = max(shapeSize[i].w, 0.0001);
        uint operation = uint(shapePlace[i].w) / 8u;
        far = operation == 1 ? -far : far;
        float way_ = operation == 0 ? 1.0 : -1.0;
        float h = clamp(0.5 + 0.5 * way_ * (found - far) / soft, 0.0, 1.0);
        found = lerp(found, far, h) - way_ * soft * h * (1.0 - h);
        color = operation == 2 ? color : lerp(color, shapeColor[i].rgb, h);
    }
    return color;
}

float march(float3 from, float3 way, float far, int steps, Near close)
{
    float t = max(0.02, close.first);
    float last = close.last;
    [loop] for (int i = 0; i < steps; i++)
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

float3 fieldNormal(float3 p, uint mask)
{
    float2 e = float2(0.0015, -0.0015);
    return normalize(e.xyy * fieldDistance(p + e.xyy, mask) + e.yyx * fieldDistance(p + e.yyx, mask) + e.yxy * fieldDistance(p + e.yxy, mask) + e.xxx * fieldDistance(p + e.xxx, mask));
}

float fieldShadow(float3 from, float3 way)
{
    Near close = nearTo(from, way, 9.0);
    float lit = 1.0, t = max(0.06, close.first);
    [loop] for (int i = 0; i < 18; i++)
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

float3 fieldColor(float3 place, float3 way, Near close, out float3 normal)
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

struct FieldOut
{
    float4 color : SV_Target;
    float depth : SV_Depth;
};

FieldOut fieldPs(ScreenOut input)
{
    FieldOut output;
#ifdef NX_RAYS
    rayHides = 0x01;
    rayPixel = input.position.xy;
#endif
    float3 way = rayOf(input.at);
    Near close = nearTo(eye.xyz, way, fieldInfo.z);
    float t = march(eye.xyz, way, fieldInfo.z, int(fieldInfo.y), close);
    if (t < 0.0)
    {
        discard;
    }
    float3 place = eye.xyz + way * t;
    float3 normal;
    float3 color = fieldColor(place, way, close, normal);
    if (fieldInfo2.y > 0.0)
    {
        float3 bounce = reflect(way, normal);
        float3 start = place + normal * 0.03;
        Near there = nearTo(start, bounce, fieldInfo.z * 0.5);
        float t2 = march(start, bounce, fieldInfo.z * 0.5, 28, there);
        float3 seen = sky(bounce);
        [branch] if (t2 > 0.0)
        {
            float3 n2;
            seen = fieldColor(start + bounce * t2, bounce, there, n2);
        }
        float edge = pow(1.0 - saturate(dot(normal, -way)), 3.0);
        color = lerp(color, seen, fieldInfo2.y * (0.25 + 0.75 * edge));
    }
    float fog = saturate((t - fogRange.x) * fogRange.y);
    output.color = float4(hazeOver(lerp(color, fogColor.rgb, fog), place, input.position.xy), 1.0);
    float4 clip = mul(viewProjection, float4(place, 1.0));
    output.depth = saturate(clip.z / clip.w);
    return output;
}


#ifdef NX_TESS
// --- Tessellation, where the GPU has hull and domain shaders (feature level 11): each triangle cut into more, the
// nearer the more, rounded between its corners' directions and pushed out along them by a height map. ---
Texture2D heightMap : register(t12);
SamplerState heightSampler : register(s7);

struct TessPoint
{
    float4 color : COLOR;
    float3 normal : NORMAL;
    float3 place : TEXCOORD1;
    float2 uv : TEXCOORD0;
};

struct TessEdges
{
    float edges[3] : SV_TessFactor;
    float inside : SV_InsideTessFactor;
};

TessPoint meshTessVs(MeshIn input)
{
    MeshOut o = meshVs(input);
    TessPoint t;
    t.color = o.color;
    t.normal = o.normal;
    t.place = o.place;
    t.uv = o.uv;
    return t;
}

// How many pieces an edge is cut into: the most near, one far away, by its middle's distance from the eye.
float tessFactor(float3 a, float3 b)
{
    float far = distance((a + b) * 0.5, eye.xyz);
    float t = saturate((tessellation.z - far) / max(tessellation.z - tessellation.y, 0.001));
    return clamp(tessellation.x * t, 1.0, 64.0);
}

TessEdges meshEdges(InputPatch<TessPoint, 3> p)
{
    TessEdges e;
    e.edges[0] = tessFactor(p[1].place, p[2].place);
    e.edges[1] = tessFactor(p[2].place, p[0].place);
    e.edges[2] = tessFactor(p[0].place, p[1].place);
    e.inside = (e.edges[0] + e.edges[1] + e.edges[2]) / 3.0;
    return e;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("meshEdges")]
TessPoint meshHs(InputPatch<TessPoint, 3> p, uint i : SV_OutputControlPointID)
{
    return p[i];
}

// The map as finely as the triangles are cut: a smaller copy where its pixels are finer than they are.
static float heightLevel = 0.0;

float heightAt(float2 uv)
{
    return heightMap.SampleLevel(heightSampler, uv, heightLevel).r;
}

[domain("tri")]
MeshOut meshDs(TessEdges e, float3 b : SV_DomainLocation, const OutputPatch<TessPoint, 3> p)
{
    float3 place = p[0].place * b.x + p[1].place * b.y + p[2].place * b.z;
    float3 normal = normalize(p[0].normal * b.x + p[1].normal * b.y + p[2].normal * b.z);
    float2 uv = p[0].uv * b.x + p[1].uv * b.y + p[2].uv * b.z;
    // Phong's: the place on each corner's flat, mixed as the place was, so the triangle bulges as its directions say.
    if (tessMore.x > 0.0)
    {
        float3 n0 = normalize(p[0].normal), n1 = normalize(p[1].normal), n2 = normalize(p[2].normal);
        float3 q0 = place - dot(place - p[0].place, n0) * n0;
        float3 q1 = place - dot(place - p[1].place, n1) * n1;
        float3 q2 = place - dot(place - p[2].place, n2) * n2;
        place = lerp(place, q0 * b.x + q1 * b.y + q2 * b.z, tessMore.x * 0.75);
    }
    if (tessMore.y > 0.5)
    {
        // Out along its direction by the map, so its shadow (of it as made) is never above it; and turned as the map slopes, from the
        // way place changes with uv across the triangle.
        float3 e1 = p[1].place - p[0].place, e2 = p[2].place - p[0].place;
        float2 t1 = p[1].uv - p[0].uv, t2 = p[2].uv - p[0].uv;
        float mapWidth, mapHeight;
        heightMap.GetDimensions(mapWidth, mapHeight);
        float pieces = max(max(e.edges[0], e.edges[1]), max(e.edges[2], 1.0));
        float across = max(length(t1 * float2(mapWidth, mapHeight)), length(t2 * float2(mapWidth, mapHeight))) / pieces;
        heightLevel = max(0.0, log2(max(across, 1.0)) + 0.5);
        float h = heightAt(uv);
        place += normal * (h * tessellation.w);
        float det = t1.x * t2.y - t2.x * t1.y;
        if (abs(det) > 1e-12)
        {
            float3 du = (e1 * t2.y - e2 * t1.y) / det;
            float3 dv = (e2 * t1.x - e1 * t2.x) / det;
            float2 step = exp2(heightLevel) / float2(mapWidth, mapHeight);
            float hu = (heightAt(uv + float2(step.x, 0.0)) - heightAt(uv - float2(step.x, 0.0))) / (2.0 * step.x);
            float hv = (heightAt(uv + float2(0.0, step.y)) - heightAt(uv - float2(0.0, step.y))) / (2.0 * step.y);
            float3 along = du + normal * (hu * tessellation.w);
            float3 up = dv + normal * (hv * tessellation.w);
            float3 n = cross(along, up);
            normal = dot(n, normal) < 0.0 ? -normalize(n) : normalize(n);
        }
    }
    MeshOut o;
    o.position = mul(viewProjection, float4(place, 1.0));
    o.place = place;
    o.normal = normal;
    o.color = p[0].color * b.x + p[1].color * b.y + p[2].color * b.z;
    o.uv = uv;
    return o;
}
#endif
