// Particles kept on the GPU: each one's place and age, and speed and life, a pixel of two float pictures. Each frame
// they move on into the other two, those that are new are put in after the newest, and then each is drawn as a square.
#pragma pack_matrix(column_major)

cbuffer Swarm : register(b4)
{
    float4x4 viewProjection;
    float4 cameraRight;          // across the picture, a metre long
    float4 cameraUp;
    float4 colorStart;
    float4 colorEnd;
    float4 light;                // what their colour is lit by
    float4 sizes;                // at the start, at the end, the part of their life they fade in, whether there is a picture
    float4 move;                 // gravity, and drag
    float4 more;                 // turbulence, seconds, time, pixels along a side
    float4 fresh;                // where the first that is new goes, and how many it holds
};

Texture2D<float4> places : register(t0);
Texture2D<float4> speeds : register(t1);
Texture2D picture : register(t5);
SamplerState pictureSampler : register(s0);

struct ScreenOut
{
    float2 at : TEXCOORD0;
    float4 position : SV_Position;
};

struct StepOut
{
    float4 place : SV_Target0;
    float4 speed : SV_Target1;
};

// A swirl that changes as it goes: smooth, and much the same everywhere.
float3 swirl(float3 p, float t)
{
    return float3(sin(p.y * 0.73 + t * 0.9) + cos(p.z * 1.31 - t * 0.5),
                  sin(p.z * 0.89 - t * 0.7) + cos(p.x * 1.13 + t * 0.6),
                  sin(p.x * 0.97 + t * 0.8) + cos(p.y * 1.27 - t * 0.4));
}

StepOut swarmStepPs(ScreenOut input)
{
    int3 at = int3(int2(input.position.xy), 0);
    float4 place = places.Load(at);
    float4 speed = speeds.Load(at);
    float seconds = more.y;
    if (place.w < speed.w)
    {
        speed.xyz = (speed.xyz + move.xyz * seconds + swirl(place.xyz, more.z) * (more.x * seconds)) * max(0.0, 1.0 - move.w * seconds);
        place.xyz += speed.xyz * seconds;
        place.w += seconds;
    }
    StepOut output;
    output.place = place;
    output.speed = speed;
    return output;
}

struct FreshIn
{
    float4 place : TEXCOORD0;
    float4 speed : TEXCOORD1;
    uint id : SV_VertexID;
};

struct FreshOut
{
    float4 place : TEXCOORD0;
    float4 speed : TEXCOORD1;
    float4 position : SV_Position;
};

// Each that is new, a point on its own pixel.
FreshOut swarmFreshVs(FreshIn input)
{
    uint side = uint(more.w);
    uint index = (uint(fresh.x) + input.id) % uint(fresh.y);
    float2 pixel = float2(index % side, index / side) + 0.5;
    FreshOut output;
    output.place = input.place;
    output.speed = input.speed;
    output.position = float4(pixel.x / more.w * 2.0 - 1.0, 1.0 - pixel.y / more.w * 2.0, 0.0, 1.0);
    return output;
}

StepOut swarmFreshPs(FreshOut input)
{
    StepOut output;
    output.place = input.place;
    output.speed = input.speed;
    return output;
}

struct DotOut
{
    float2 uv : TEXCOORD0;
    float4 color : COLOR0;
    float4 position : SV_Position;
};

// Six corners to each, two triangles, from nothing but which vertex it is.
DotOut swarmVs(uint id : SV_VertexID)
{
    const float2 corners[6] = { float2(-1, -1), float2(1, -1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(-1, 1) };
    uint side = uint(more.w);
    uint index = id / 6;
    float2 corner = corners[id % 6];
    int3 at = int3(index % side, index / side, 0);
    float4 place = places.Load(at);
    float4 speed = speeds.Load(at);
    DotOut output;
    output.uv = float2(corner.x * 0.5 + 0.5, 0.5 - corner.y * 0.5);
    if (place.w >= speed.w)
    {
        output.color = float4(0, 0, 0, 0);
        output.position = float4(0, 0, 2, 1);   // gone: beyond the far plane
        return output;
    }
    float t = place.w / speed.w;
    float size = lerp(sizes.x, sizes.y, t) * 0.5;
    float3 world = place.xyz + (cameraRight.xyz * corner.x + cameraUp.xyz * corner.y) * size;
    output.position = mul(viewProjection, float4(world, 1.0));
    float4 color = lerp(colorStart, colorEnd, t);
    color.a *= sizes.z > 0.0 && t < sizes.z ? t / sizes.z : 1.0;
    color.rgb *= light.rgb;
    output.color = color;
    return output;
}

float4 swarmPs(DotOut input) : SV_Target
{
    float4 color = input.color;
    if (sizes.w > 0.5)
    {
        color *= picture.Sample(pictureSampler, input.uv);
    }
    else
    {
        float2 d = input.uv * 2.0 - 1.0;
        float soft = saturate(1.0 - dot(d, d));
        color.a *= soft * soft;
    }
    return color;
}
