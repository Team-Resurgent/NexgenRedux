#pragma once

// The Xbox 360's shaders: HLSL for shader model 3, compiled when the device starts. The constants are laid out as
// ViewUniforms (c0 to c51) and the object's (c52 on), in gpu/mesh_uniforms.h, so one upload serves every shader.
namespace nx::gpu::shaders360
{
    // 2D: a coloured, textured triangle.
    inline const char kFlat[] = R"(
float4x4 transform : register(c0);
sampler2D image : register(s0);

struct FlatIn
{
    float3 position : POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

struct FlatOut
{
    float4 position : POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

struct FlatPixel
{
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

FlatOut flatVs(FlatIn input)
{
    FlatOut output;
    output.position = mul(transform, float4(input.position, 1.0));
    output.color = input.color.wzyx;  // the bytes of each colour arrive the other way round
    output.uv = input.uv;
    return output;
}

float4 flatPs(FlatPixel input) : COLOR0
{
    return tex2D(image, input.uv) * input.color;
}
)";

    // What meshes, the sky and effects on things share.
    inline const char kMeshCommon[] = R"(
float4x4 viewProjection : register(c0);
float4x4 shadowMatrix : register(c4);   // world to the shadow map: 0 to 1 across, down and deep
float4 eye : register(c8);              // w: time
float4 sunDirection : register(c9);     // towards the sun; w: how dark shadows are, 0 for none
float4 sunColor : register(c10);
float4 ambientSky : register(c11);
float4 ambientGround : register(c12);
float4 fogColor : register(c13);
float4 fogRange : register(c14);        // start, 1 / length
float4 cameraRight : register(c15);     // half the width of the picture at distance 1
float4 cameraUp : register(c16);
float4 cameraForward : register(c17);
float4 skyTop : register(c18);
float4 skyHorizon : register(c19);

float4x4 world : register(c52);
float4 tint : register(c56);
float4 surface : register(c57);         // glow, shine, lit, fogged
float4 materialMore : register(c58);    // an eye's iris: its middle, how wide, how deep; skin's: 1 with hair in its map's red, wrinkles
float4 wind : register(c59);            // bend along x and z for each metre of v; cutout
float4 volume : register(c60);          // offset of the volume, and its scale; 0 for none
float4 objectLightPlace[4] : register(c61);  // this mesh's lights; w: 1 / range, 0 for none
float4 objectLightColor[4] : register(c65);
float4 shadowInfo : register(c69);      // whether there is a shadow map, and the size of a texel of it
float4 material : register(c70);        // metal, rough, normal strength, physical
float4 emissive : register(c71);        // its own light; w: occlusion strength
float4 maps : register(c72);            // a normal map, metal and roughness, emissive, occlusion: 1 for each it has
float4 skyInfo : register(c73);         // a sky picture, its mips, the sky's colours drawn; skin marked in alpha
float4 objectLightSide[4] : register(c93); // a panel's: half its width along its side, and half its height (after effects' c80 to c92)
float4 objectLightAim[4] : register(c74);  // a spotlight's way, and its outer cosine; -2, all round. Color w: inner
float4 probeLight[6] : register(c97);   // light probes: the light from all round, +x, -x, +y, -y, +z, -z; [0].w 1 if there are

sampler2D image : register(s0);
sampler2D shadowMap : register(s1);
sampler3D volumeImage : register(s2);

struct MeshIn
{
    float3 position : POSITION;
    float3 normal : NORMAL;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
};

struct MeshPixel
{
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float3 place : TEXCOORD1;
    float3 normal : TEXCOORD2;
};

struct MeshOut
{
    float4 position : POSITION;
    float4 color : COLOR0;
    float2 uv : TEXCOORD0;
    float3 place : TEXCOORD1;
    float3 normal : TEXCOORD2;
};

MeshOut meshVsWith(MeshIn input)
{
    MeshOut output;
    float4 place = mul(world, float4(input.position, 1.0));
    // Bent by the wind, more the higher the vertex is: v says how high, in metres. Gusts roll along the way it blows.
    if (wind.x != 0.0 || wind.y != 0.0)
    {
        float along = dot(place.xz, normalize(wind.xy)) * 0.12;
        float gust = sin(eye.w * 1.3 - along) * 0.55 + sin(eye.w * 2.9 - along * 1.7 + place.x * 0.3) * 0.2 + 0.35;
        place.xz += wind.xy * (input.uv.y * gust);
    }
    output.position = mul(viewProjection, place);
    output.place = place.xyz;
    output.normal = mul((float3x3)world, input.normal);
    output.color = input.color.wzyx * tint;  // the bytes of each colour arrive the other way round
    output.uv = input.uv;
    return output;
}

float shadowAt(float3 place, float facing)
{
    if (sunDirection.w <= 0.0 || shadowInfo.x <= 0.0)
    {
        return 1.0;
    }
    float3 at = mul(shadowMatrix, float4(place, 1.0)).xyz;
    if (any(at < 0.0) || any(at > 1.0))
    {
        return 1.0;
    }
    float sum = 0.0;
    float bias = 0.0012 + 0.003 * (1.0 - facing);  // a coarser map than elsewhere
    for (int y = -1; y <= 1; y++)
    {
        for (int x = -1; x <= 1; x++)
        {
            sum += tex2Dlod(shadowMap, float4(at.xy + float2(x, y) * shadowInfo.y, 0.0, 0.0)).r >= at.z - bias ? 1.0 : 0.0;
        }
    }
    // Fading out at the edge of the map, so its end isn't a line.
    float2 edge = abs(at.xy * 2.0 - 1.0);
    float fade = saturate((max(edge.x, edge.y) - 0.85) / 0.15);
    return lerp(1.0 - sunDirection.w, 1.0, max(sum / 9.0, fade));
}

// The light from all round a way: the light probes' near it, or else the sky's above and the ground's below.
float3 ambientOf(float3 n)
{
    float3 q = n * n;
    float3 probed = q.x * (n.x >= 0.0 ? probeLight[0].rgb : probeLight[1].rgb) + q.y * (n.y >= 0.0 ? probeLight[2].rgb : probeLight[3].rgb) +
                    q.z * (n.z >= 0.0 ? probeLight[4].rgb : probeLight[5].rgb);
    return probeLight[0].w > 0.5 ? probed : lerp(ambientGround.rgb, ambientSky.rgb, n.y * 0.5 + 0.5);
}

float3 shade(float3 albedo, float3 normal, float3 place, float shine, float shadow)
{
    float3 toEye = normalize(eye.xyz - place);
    float3 light = ambientOf(normal);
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

sampler2D normalMap : register(s3);
sampler2D materialMap : register(s4);
sampler2D emissiveMap : register(s7);
sampler2D occlusionMap : register(s8);
sampler2D skyPicture : register(s9);
float4 readNormal(float2 uv) { return tex2D(normalMap, uv); }
float4 readMaterial(float2 uv) { return tex2D(materialMap, uv); }
float4 readEmissive(float2 uv) { return tex2D(emissiveMap, uv); }
float4 readOcclusion(float2 uv) { return tex2D(occlusionMap, uv); }
float3 readSky(float2 at, float lod) { return tex2Dlod(skyPicture, float4(at, 0.0, lod)).rgb; }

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
// side.xyz and half its height in side.w: lit from its middle, softened as near as it is wide, with a highlight from
// the point on it nearest where the surface mirrors, as wide as it is (Karis's representative point).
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
    // How much of what the surface sees the panel fills, from its middle: the outline's sum other GPUs take has too
    // many registers live here.
    float midFar = length(toMiddle);
    float3 toward = toMiddle / max(midFar, 0.0001);
    float filled = saturate(dot(normal, toward)) * saturate(-dot(toward, aim)) / max(midFar * midFar, area / kPi);
    float3 diffuse = albedo * (1.0 - metal) * filled;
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
    for (int i = 0; i < 4; i++)
    {
        float4 lightPlace = objectLightPlace[i];
        if (lightPlace.w > 0.0 && objectLightSide[i].w > 0.0)
        {
            color += panelLit(lightPlace, objectLightColor[i].rgb, objectLightAim[i].xyz, objectLightSide[i], albedo, f0, metal, a2, k, normal, toEye, nv, place);
        }
        else if (lightPlace.w > 0.0)
        {
            float3 to = lightPlace.xyz - place;
            float far = length(to);
            float3 way = to / max(far, 0.0001);
            float reach = saturate(1.0 - far * lightPlace.w);
            reach *= reach;
            float4 aim = objectLightAim[i];
            if (aim.w > -1.5)
            {
                reach *= smoothstep(aim.w, objectLightColor[i].w, dot(-way, aim.xyz));
            }
            color += litBy(albedo, f0, metal, a2, k, normal, toEye, nv, way, objectLightColor[i].rgb * reach);
        }
    }
    return color;
}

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
    float3 around = ambientOf(normal);
    color += (albedo * (1.0 - metal) * around + skyAt(reflect(-toEye, normal), rough) * shown(f0, rough, nv)) * occluded;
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

float4 finish(MeshPixel input, float4 base, float glow)
{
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
        for (int i = 0; i < 4; i++)
        {
            float4 lightPlace = objectLightPlace[i];
            if (lightPlace.w > 0.0)
            {
                float3 to = lightPlace.xyz - input.place;
                float far = length(to);
                float3 way = to / max(far, 0.0001);
                float reach = saturate(1.0 - far * lightPlace.w);
                reach *= reach;
                float4 aim = objectLightAim[i];
                if (aim.w > -1.5)
                {
                    reach *= smoothstep(aim.w, objectLightColor[i].w, dot(-way, aim.xyz));
                }
                color += base.rgb * objectLightColor[i].rgb * (saturate(dot(normal, way)) * reach);
            }
        }
    }
    color = lerp(color, base.rgb, glow);
    if (surface.w > 0.5)
    {
        float fog = saturate((distance(eye.xyz, input.place) - fogRange.x) * fogRange.y);
        color = lerp(color, fogColor.rgb, fog);
    }
    // Skin, marked for the light under it to be spread after (Space::skinScatter): alpha one half, but not its hair.
    float alpha = base.a;
    if (skyInfo.w > 0.5 && surface.z > 0.5 && abs(material.w - 2.0) < 0.5 && hairHere < 0.5)
    {
        alpha = 0.5;
    }
    return float4(color, alpha);
}
)";

    inline const char kMeshMain[] = R"(
MeshOut meshVs(MeshIn input)
{
    return meshVsWith(input);
}

float4 meshPs(MeshPixel input) : COLOR0
{
    float2 uv = input.uv;
    if (surface.z > 0.5 && abs(material.w - 3.0) < 0.5)
    {
        uv = irisSeen(normalize(input.normal), input.place, uv);
    }
    float4 base = volume.w > 0.0 ? tex3D(volumeImage, input.place * volume.w + volume.xyz) * input.color : tex2D(image, uv) * input.color;
    clip(base.a - wind.z);
    return finish(input, base, surface.x);
}

// What casts shadows: only how far it is from the sun.
struct ShadowOut
{
    float4 position : POSITION;
    float2 depth : TEXCOORD0;
};

ShadowOut shadowVs(MeshIn input)
{
    ShadowOut output;
    output.position = mul(viewProjection, mul(world, float4(input.position, 1.0)));
    output.depth = output.position.zw;
    return output;
}

float4 shadowPs(float2 depth : TEXCOORD0) : COLOR0
{
    return float4(depth.x / depth.y, 0.0, 0.0, 1.0);
}

// A triangle over the whole screen, as far away as can be: the corners say where it is, -1 to 1.
struct ScreenOut
{
    float4 position : POSITION;
    float2 at : TEXCOORD0;
};

ScreenOut screenVs(float2 corner : POSITION)
{
    ScreenOut output;
    output.position = float4(corner, 1.0, 1.0);
    output.at = corner;
    return output;
}

float3 rayOf(float2 at)
{
    return normalize(cameraForward.xyz + cameraRight.xyz * at.x + cameraUp.xyz * at.y);
}

float4 skyPs(float2 at : TEXCOORD0) : COLOR0
{
    return float4(sky(rayOf(at)), 1.0);
}

)";

    // After kMeshCommon and kMeshMain, on its own so that a compiler without it costs only tessellation.
    inline const char kMeshTess[] = R"(
// Tessellation on Xenos's own tessellator (indexed triangle lists, continuous): each triangle cut evenly, as finely as the
// CPU chose for the whole draw by how near it comes; its corners fetched by index, put in the world as meshVs does,
// rounded between their directions and pushed out by the height map's red. As meshDs in mesh.hlsl: change them together.
sampler2D heightMap : register(s0);    // the vertex shader's first (D3DVERTEXTEXTURESAMPLER0)
float4 tessellation : register(c78);   // most pieces an edge, near, far; depth
float4 tessMore : register(c79);       // how much it is rounded; 1 with a height map; the level it is cut to

float heightLevel = 0.0;

float heightAt(float2 uv)
{
    return tex2Dlod(heightMap, float4(uv, 0.0, heightLevel)).r;
}

MeshOut meshTessVs(int3 index : INDEX, float3 uvw : BARYCENTRIC)
{
    float4 fetchPlace0, fetchNormal0, fetchColor0, fetchUv0, fetchPlace1, fetchNormal1, fetchColor1, fetchUv1, fetchPlace2, fetchNormal2, fetchColor2, fetchUv2;
    asm
    {
        vfetch fetchPlace0, index.x, position
        vfetch fetchNormal0, index.x, normal
        vfetch fetchColor0, index.x, color
        vfetch fetchUv0, index.x, texcoord
        vfetch fetchPlace1, index.y, position
        vfetch fetchNormal1, index.y, normal
        vfetch fetchColor1, index.y, color
        vfetch fetchUv1, index.y, texcoord
        vfetch fetchPlace2, index.z, position
        vfetch fetchNormal2, index.z, normal
        vfetch fetchColor2, index.z, color
        vfetch fetchUv2, index.z, texcoord
    };
    MeshIn i0, i1, i2;
    i0.position = fetchPlace0.xyz; i0.normal = fetchNormal0.xyz; i0.color = fetchColor0; i0.uv = fetchUv0.xy;
    i1.position = fetchPlace1.xyz; i1.normal = fetchNormal1.xyz; i1.color = fetchColor1; i1.uv = fetchUv1.xy;
    i2.position = fetchPlace2.xyz; i2.normal = fetchNormal2.xyz; i2.color = fetchColor2; i2.uv = fetchUv2.xy;
    MeshOut a = meshVsWith(i0), b = meshVsWith(i1), c = meshVsWith(i2);
    float3 w = uvw.zyx;   // the first corner's weight last, as Xenos gives them
    float3 place = a.place * w.x + b.place * w.y + c.place * w.z;
    float3 normal = normalize(a.normal * w.x + b.normal * w.y + c.normal * w.z);
    float2 uv = a.uv * w.x + b.uv * w.y + c.uv * w.z;
    if (tessMore.x > 0.0)
    {
        float3 na = normalize(a.normal), nb = normalize(b.normal), nc = normalize(c.normal);
        float3 qa = place - dot(place - a.place, na) * na;
        float3 qb = place - dot(place - b.place, nb) * nb;
        float3 qc = place - dot(place - c.place, nc) * nc;
        place = lerp(place, qa * w.x + qb * w.y + qc * w.z, tessMore.x * 0.75);
    }
    if (tessMore.y > 0.5)
    {
        float3 e1 = b.place - a.place, e2 = c.place - a.place;
        float2 s1 = b.uv - a.uv, s2 = c.uv - a.uv;
        float size = 512.0;   // the height map's, near enough: the level only needs to be about right
        float across = max(length(s1 * size), length(s2 * size)) / max(tessMore.z, 1.0);
        heightLevel = max(0.0, log2(max(across, 1.0)) + 0.5);
        float h = heightAt(uv);
        place += normal * (h * tessellation.w);
        float det = s1.x * s2.y - s2.x * s1.y;
        if (abs(det) > 1e-12)
        {
            float3 du = (e1 * s2.y - e2 * s1.y) / det;
            float3 dv = (e2 * s1.x - e1 * s2.x) / det;
            float2 step = exp2(heightLevel) / float2(size, size);
            float hu = (heightAt(uv + float2(step.x, 0.0)) - heightAt(uv - float2(step.x, 0.0))) / (2.0 * step.x);
            float hv = (heightAt(uv + float2(0.0, step.y)) - heightAt(uv - float2(0.0, step.y))) / (2.0 * step.y);
            float3 n = cross(du + normal * (hu * tessellation.w), dv + normal * (hv * tessellation.w));
            normal = dot(n, normal) < 0.0 ? -normalize(n) : normalize(n);
        }
    }
    MeshOut o;
    o.position = mul(viewProjection, float4(place, 1.0));
    o.place = place;
    o.normal = normal;
    o.color = a.color * w.x + b.color * w.y + c.color * w.z;
    o.uv = uv;
    return o;
}
)";

    // Over the picture: what was drawn, made brighter, blurred, added, graded. The corners say where, -1 to 1.
    inline const char kPost[] = R"(
float4 post[4] : register(c0);
sampler2D source : register(s0);
sampler3D table : register(s2);

struct PostOut
{
    float4 position : POSITION;
    float2 at : TEXCOORD0;
};

PostOut postVs(float2 corner : POSITION)
{
    PostOut output;
    output.position = float4(corner, 0.0, 1.0);
    output.at = corner;
    return output;
}

float2 uvOf(float2 at)
{
    return float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
}

// Smaller, and only what is brighter than post[0].z. post[0].xy: a pixel of what is read.
float4 brightPs(float2 at : TEXCOORD0) : COLOR0
{
    float2 uv = uvOf(at);
    float2 t = post[0].xy;
    float3 c = (tex2D(source, uv + t * float2(-1.0, -1.0)).rgb + tex2D(source, uv + t * float2(1.0, -1.0)).rgb +
                tex2D(source, uv + t * float2(-1.0, 1.0)).rgb + tex2D(source, uv + t * float2(1.0, 1.0)).rgb) * 0.25;
    float bright = max(c.r, max(c.g, c.b));
    return float4(c * smoothstep(post[0].z, post[0].z + 0.3, bright), 1.0);
}

// Spread along post[0].xy.
float4 blurPs(float2 at : TEXCOORD0) : COLOR0
{
    float2 uv = uvOf(at);
    float2 d = post[0].xy;
    float3 sum = tex2D(source, uv).rgb * 0.2270270270;
    sum += (tex2D(source, uv + d).rgb + tex2D(source, uv - d).rgb) * 0.1945945946;
    sum += (tex2D(source, uv + d * 2.0).rgb + tex2D(source, uv - d * 2.0).rgb) * 0.1216216216;
    sum += (tex2D(source, uv + d * 3.0).rgb + tex2D(source, uv - d * 3.0).rgb) * 0.0540540541;
    sum += (tex2D(source, uv + d * 4.0).rgb + tex2D(source, uv - d * 4.0).rgb) * 0.0162162162;
    return float4(sum, 1.0);
}

// Just what it was, to put the screen back after a picture was drawn in its place.
float4 copyPs(float2 at : TEXCOORD0) : COLOR0
{
    return float4(tex2D(source, uvOf(at)).rgb, 1.0);
}

// Added to what is there, post[0].x of it.
float4 addPs(float2 at : TEXCOORD0) : COLOR0
{
    return float4(tex2D(source, uvOf(at)).rgb * post[0].x, 1.0);
}

// Each colour looked up in a table post[0].y a side, and mixed with what it was by post[0].x.
float4 gradePs(float2 at : TEXCOORD0) : COLOR0
{
    float3 color = saturate(tex2D(source, uvOf(at)).rgb);
    float n = post[0].y;
    float3 graded = tex3D(table, color * ((n - 1.0) / n) + 0.5 / n).rgb;
    return float4(lerp(color, graded, post[0].x), 1.0);
}
)";

    // The words of an effect (see gpu/effect_source.h), here.
    inline const char kEffectWords[] = R"(
float4 values[8] : register(c80);
float4 effectArea : register(c88);
float4 effectInfo : register(c89);
float4 effectScene : register(c90);
float4 effectUp : register(c91);
float4 effectSun : register(c92);
#define size effectInfo.xy
#define time effectInfo.z
#define sunPlace effectSun.xy
#define sunInFront effectSun.z
#define upward effectUp.xyz
#define farthest effectUp.w
)";

    inline const char kExtras[] = R"(
sampler2D effectExtra1 : register(s5);
sampler2D effectExtra2 : register(s6);
float4 extra1(float2 uv) { return tex2D(effectExtra1, uv); }
float4 extra2(float2 uv) { return tex2D(effectExtra2, uv); }
)";

    inline const char kPictureStart[] = R"(
sampler2D effectExtra1 : register(s5);
sampler2D effectExtra2 : register(s6);
float4 extra1(float2 uv) { return tex2Dlod(effectExtra1, float4(uv, 0.0, 0.0)); }
float4 extra2(float2 uv) { return tex2Dlod(effectExtra2, float4(uv, 0.0, 0.0)); }
sampler2D image : register(s0);
sampler2D effectDepth : register(s3);
float4 picture(float2 uv) { return tex2Dlod(image, float4(effectArea.xy + saturate(uv) * effectArea.zw, 0.0, 0.0)); }
float depthAt(float2 uv)
{
    if (effectScene.x == 0.0)
    {
        return farthest;
    }
    float d = tex2Dlod(effectDepth, float4(effectArea.xy + saturate(uv) * effectArea.zw, 0.0, 0.0)).r;
    return d > 0.99995 ? farthest : min(effectScene.w / (d + effectScene.z), farthest);
}
)";

    inline const char kPictureMain[] = R"(
struct EffectOut
{
    float4 position : POSITION;
    float2 at : TEXCOORD0;
};

EffectOut effectVs(float2 corner : POSITION)
{
    EffectOut output;
    output.position = float4(corner, 0.0, 1.0);
    output.at = corner;
    return output;
}

float4 effectPs(float2 at : TEXCOORD0) : COLOR0
{
    float2 uv = float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
    return float4(effect(uv, picture(uv)).rgb, 1.0);
}
)";

    inline const char kSurfacePixelStart[] = R"(
float4 picture(float2 uv) { return tex2D(image, uv); }
sampler2D effectExtra1 : register(s5);
sampler2D effectExtra2 : register(s6);
float4 extra1(float2 uv) { return tex2D(effectExtra1, uv); }
float4 extra2(float2 uv) { return tex2D(effectExtra2, uv); }
)";

    inline const char kSurfaceVertexStart[] = R"(
float4 picture(float2 uv) { return float4(1.0, 1.0, 1.0, 1.0); }
float4 extra1(float2 uv) { return float4(1.0, 1.0, 1.0, 1.0); }
float4 extra2(float2 uv) { return float4(1.0, 1.0, 1.0, 1.0); }
)";

    inline const char kSurfacePixelMain[] = R"(
float4 effectPs(MeshPixel input) : COLOR0
{
    float glow = surface.x;
    float4 base = paint(tex2D(image, input.uv) * input.color, input.uv, input.place, normalize(input.normal), glow);
    clip(base.a - 0.004);
    return finish(input, base, glow);
}
)";

    inline const char kSurfaceVertexMain[] = R"(
MeshOut effectVs(MeshIn input)
{
#ifdef MOVES
    input.position = move(input.position, input.normal, input.uv);
#endif
    return meshVsWith(input);
}
)";
}
