// Bloom: only what is bright, smaller and smaller, and then larger again and added up.

cbuffer EffectValues : register(b3)
{
    float4 values[8];            // what to do, threshold, strength; the size of a step
    float4 effectArea;
    float4 effectInfo;
    float4 effectScene;
    float4 effectUp;
    float4 effectSun;
};

Texture2D image : register(t0);
SamplerState imageSampler : register(s0);

float4 blurPs(float2 at : TEXCOORD0) : SV_Target
{
    float2 uv = float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
    float2 along = values[1].xy;
    if (values[0].x < 1.5)
    {
        float3 color = image.SampleLevel(imageSampler, uv, 0).rgb * 4.0 + image.SampleLevel(imageSampler, uv + along, 0).rgb + image.SampleLevel(imageSampler, uv - along, 0).rgb +
            image.SampleLevel(imageSampler, uv + float2(along.x, -along.y), 0).rgb + image.SampleLevel(imageSampler, uv + float2(-along.x, along.y), 0).rgb;
        color /= 8.0;
        if (values[0].x < 0.5)
        {
            float bright = max(color.r, max(color.g, color.b));
            color *= smoothstep(values[0].y, values[0].y + 0.3, bright);
        }
        return float4(color, 1.0);
    }
    float3 sum = image.SampleLevel(imageSampler, uv + float2(-along.x * 2.0, 0.0), 0).rgb + image.SampleLevel(imageSampler, uv + float2(along.x * 2.0, 0.0), 0).rgb +
        image.SampleLevel(imageSampler, uv + float2(0.0, along.y * 2.0), 0).rgb + image.SampleLevel(imageSampler, uv + float2(0.0, -along.y * 2.0), 0).rgb;
    sum += (image.SampleLevel(imageSampler, uv + along, 0).rgb + image.SampleLevel(imageSampler, uv - along, 0).rgb +
        image.SampleLevel(imageSampler, uv + float2(along.x, -along.y), 0).rgb + image.SampleLevel(imageSampler, uv + float2(-along.x, along.y), 0).rgb) * 2.0;
    return float4(sum / 12.0 * values[0].z, 1.0);
}

// A picture as it is: one sample a pixel, for copying where CopyResource can't, as into a target of many samples.
float4 copyPs(float2 at : TEXCOORD0) : SV_Target
{
    return image.SampleLevel(imageSampler, float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5), 0);
}

// Grading: each colour looked up in a table of what it becomes, and mixed with what it was.
Texture3D gradeTable : register(t1);

float4 gradePs(float2 at : TEXCOORD0) : SV_Target
{
    float2 uv = float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
    float3 color = saturate(image.SampleLevel(imageSampler, uv, 0).rgb);
    float n = values[0].y;
    float3 graded = gradeTable.SampleLevel(imageSampler, color * ((n - 1.0) / n) + 0.5 / n, 0).rgb;
    return float4(lerp(color, graded, values[0].x), 1.0);
}

// Light brighter than white brought back for the screen: made brighter or darker, then as it was below a knee, and
// above it rolling off towards the most the screen shows (white, or brighter on an HDR screen), never quite reaching
// it. Plain, only cut off at white.
float4 tonemapPs(float2 at : TEXCOORD0) : SV_Target
{
    float4 source = image.SampleLevel(imageSampler, float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5), 0);
    float3 color = source.rgb * values[0].x;
    const float knee = 0.6;
    float most = max(values[0].y, 1.0);
    float3 over = max(color - knee, 0.0);
    color = values[0].z > 0.5 ? min(color, 1.0) : min(color, knee) + (most - knee) * (1.0 - exp(-over / (most - knee)));
    // Skin marked to scatter stays marked.
    return float4(color, abs(source.a - 0.5) < 0.04 ? 0.5 : 1.0);
}

// The screen as an HDR display wants it: values[0] x is white in nits, y the most, z 0 for HDR10 (in BT.2020's
// colours, by the curve of ST 2084) or 1 for light in sRGB's colours as it is, 1 white (macOS's extended range).
float4 presentPs(float2 at : TEXCOORD0) : SV_Target
{
    float3 color = clamp(image.SampleLevel(imageSampler, float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5), 0).rgb, 0.0, values[0].y);
    float3 light = color <= 0.04045 ? color / 12.92 : pow(abs((color + 0.055) / 1.055), 2.4);
    if (values[0].z > 0.5)
    {
        return float4(light, 1.0);
    }
    float3 wide = float3(dot(float3(0.6274040, 0.3292820, 0.0433136), light), dot(float3(0.0690970, 0.9195400, 0.0113612), light),
                         dot(float3(0.0163916, 0.0880132, 0.8955950), light));
    float3 y = pow(saturate(wide * (values[0].x / 10000.0)), 0.1593017578125);
    return float4(pow((0.8359375 + 18.8515625 * y) / (1.0 + 18.6875 * y), 78.84375), 1.0);
}

// --- Effects of a view in space, from how far away each pixel is. ---
// effectScene: the projection's x and y scales, and what turns depth into away; effectUp: which way is up, as the
// camera sees it, and how far it sees. Within the view's own area, `local` is 0 to 1 across it.

Texture2D depthImage : register(t2);
Texture2D extraImage : register(t3);
SamplerState pointSampler : register(s1);

float2 localOf(float2 at)
{
    return float2(at.x * 0.5 + 0.5, 0.5 - at.y * 0.5);
}

float2 fullOf(float2 local)
{
    return effectArea.xy + local * effectArea.zw;
}

// Where nothing was drawn, as far as it sees: some GPUs give back a hair under 1 there.
float distanceAt(float2 local)
{
    float d = depthImage.SampleLevel(pointSampler, fullOf(local), 0).r;
    return d > 0.99995 ? effectUp.w : min(effectScene.w / (d + effectScene.z), effectUp.w);
}

// Right, up and away from the camera.
float3 placeAt(float2 local, float away)
{
    return float3((local.x * 2.0 - 1.0) / effectScene.x, (1.0 - local.y * 2.0) / effectScene.y, 1.0) * away;
}

float2 localOfPlace(float3 p)
{
    return float2(0.5 + 0.5 * p.x * effectScene.x / p.z, 0.5 - 0.5 * p.y * effectScene.y / p.z);
}

// The surface's way out, from its neighbours, the nearer on each side so that edges don't blur it.
float3 normalAt(float2 local, float3 p)
{
    float2 pixel = 1.0 / effectInfo.xy;
    float3 r = placeAt(local + float2(pixel.x, 0.0), distanceAt(local + float2(pixel.x, 0.0))) - p;
    float3 l = p - placeAt(local - float2(pixel.x, 0.0), distanceAt(local - float2(pixel.x, 0.0)));
    float3 d = placeAt(local + float2(0.0, pixel.y), distanceAt(local + float2(0.0, pixel.y))) - p;
    float3 u = p - placeAt(local - float2(0.0, pixel.y), distanceAt(local - float2(0.0, pixel.y)));
    float3 across = abs(r.z) < abs(l.z) ? r : l;
    float3 down = abs(d.z) < abs(u.z) ? d : u;
    float3 n = normalize(cross(across, down));
    return dot(n, p) > 0.0 ? -n : n;
}

// The same pattern every four pixels, so that a 4 by 4 smoothing takes it away.
float patternAt(float2 pixel)
{
    float2 p = fmod(floor(pixel), 4.0);
    return frac((p.x + p.y * 4.0) * 0.618034 + 0.31);
}

// Ambient occlusion, into a picture of its own: 1 is open, 0 closed in. values[0]: strength, radius.
float4 occlusionPs(float2 at : TEXCOORD0) : SV_Target
{
    float2 local = localOf(at);
    float away = distanceAt(local);
    if (away > effectUp.w * 0.98)
    {
        return float4(1.0, 1.0, 1.0, 1.0);
    }
    float3 p = placeAt(local, away);
    float3 n = normalAt(local, p);
    float turn = patternAt(at * 0.5 * effectInfo.xy + effectInfo.xy) * 6.283185;
    float3 side = normalize(abs(n.y) < 0.9 ? cross(n, float3(0, 1, 0)) : cross(n, float3(1, 0, 0)));
    float3 other = cross(n, side);
    float radius = values[0].y;
    float closed = 0.0;
    [unroll] for (int i = 0; i < 12; i++)
    {
        float t = (float(i) + 0.5) / 12.0;
        float angle = float(i) * 2.399963 + turn;
        float r = sqrt(t) * 0.9;
        float3 dir = side * (cos(angle) * r) + other * (sin(angle) * r) + n * sqrt(1.0 - r * r);
        float3 s = p + dir * radius * lerp(0.15, 1.0, t * t);
        if (s.z <= 0.05)
        {
            continue;
        }
        float2 there = localOfPlace(s);
        float scene = distanceAt(there);
        float near = smoothstep(0.0, 1.0, radius / max(abs(away - scene), 0.001));
        closed += (scene < s.z - 0.02 ? 1.0 : 0.0) * near;
    }
    float open = 1.0 - closed / 12.0 * values[0].x;
    return float4(open, open, open, 1.0);
}

// The colour times that, smoothed over the pattern among pixels about as far away.
float4 occludePs(float2 at : TEXCOORD0) : SV_Target
{
    float2 local = localOf(at);
    float3 color = image.SampleLevel(imageSampler, fullOf(local), 0).rgb;
    float away = distanceAt(local);
    float2 pixel = 1.0 / effectInfo.xy;
    float sum = 0.0, weight = 0.0;
    [unroll] for (int y = -2; y < 2; y++)
    {
        [unroll] for (int x = -2; x < 2; x++)
        {
            float2 there = local + (float2(float(x), float(y)) + 0.5) * pixel;
            float w = 1.0 / (1.0 + abs(distanceAt(there) - away) * 8.0);
            sum += extraImage.SampleLevel(pointSampler, fullOf(there), 0).r * w;
            weight += w;
        }
    }
    return float4(color * (sum / weight), 1.0);
}

// Wet ground: a number from 0 to 1 that changes smoothly over the world, for where puddles lie.
float wetHash(float2 p)
{
    return frac(sin(dot(p, float2(127.1, 311.7))) * 43758.5453);
}

float wetNoise(float2 p)
{
    float2 i = floor(p);
    float2 f = frac(p);
    f = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(wetHash(i), wetHash(i + float2(1.0, 0.0)), f.x), lerp(wetHash(i + float2(0.0, 1.0)), wetHash(i + float2(1.0, 1.0)), f.x), f.y);
}

// Rings spreading from where drops fall, one in each square at a time: which way they tip the water, across x and z.
float2 ripplesAt(float2 g, float seconds)
{
    float2 tip = float2(0.0, 0.0);
    [unroll] for (int k = 0; k < 2; k++)
    {
        float fk = float(k);
        float2 q = g * 3.0 + float2(fk * 0.5, fk * 0.37);
        float2 cell = floor(q);
        float seed = wetHash(cell + fk * 17.0);
        float2 middle = cell + 0.25 + float2(seed, wetHash(cell + 7.3)) * 0.5;
        float phase = frac(seconds * 0.9 + seed);
        float2 d = q - middle;
        float r = length(d);
        float ring = r - phase * 0.45;
        float wave = sin(ring * 50.0) * saturate(1.0 - abs(ring) * 14.0) * (1.0 - phase);
        tip += r > 0.001 ? d / r * wave : float2(0.0, 0.0);
    }
    return tip;
}

// Reflections in what faces up: the reflected ray walked through how far things are until it goes behind something.
// values[0]: strength, the sky where nothing is found (0 to 1), puddles (0 for all of what faces up alike), rain;
// values[1]: the sky's top, and metres across a puddle; values[2]: its horizon, and seconds; values[3]: where the eye is
// in the world; values[4], [5], [6]: its right, up and ahead.
float4 reflectPs(float2 at : TEXCOORD0) : SV_Target
{
    float2 local = localOf(at);
    float3 color = image.SampleLevel(imageSampler, fullOf(local), 0).rgb;
    float away = distanceAt(local);
    if (away > effectUp.w * 0.98)
    {
        return float4(color, 1.0);
    }
    float3 p = placeAt(local, away);
    float3 n = normalAt(local, p);
    float faces = smoothstep(0.75, 0.95, dot(n, effectUp.xyz));
    if (faces <= 0.0)
    {
        return float4(color, 1.0);
    }
    // Puddles where the ground is lower, darker and as still as a mirror; damp between them, and darker.
    float strength = values[0].x;
    float wet = 1.0;
    float mirror = 0.0;
    if (values[0].z > 0.0)
    {
        float3 world = values[3].xyz + values[4].xyz * p.x + values[5].xyz * p.y + values[6].xyz * p.z;
        float2 g = world.xz / max(values[1].w, 0.01);
        float lay = wetNoise(g) * 0.65 + wetNoise(g * 2.3 + 5.1) * 0.35;
        float edge = 1.0 - values[0].z;
        float puddle = smoothstep(edge - 0.04, edge + 0.04, lay);
        wet = lerp(0.35, 1.0, puddle);
        mirror = puddle;
        color *= 1.0 - faces * (0.15 + 0.15 * puddle);
        if (values[0].w > 0.0)
        {
            // Fading further off, where the rings would be finer than a pixel.
            float2 tip = ripplesAt(world.xz, values[2].w) * values[0].w * 0.4 * puddle * saturate(1.4 - away / 6.0);
            float3 tipWorld = float3(tip.x, 0.0, tip.y);
            n = normalize(n + float3(dot(values[4].xyz, tipWorld), dot(values[5].xyz, tipWorld), dot(values[6].xyz, tipWorld)));
        }
    }
    float3 view = normalize(p);
    float3 ray = reflect(view, n);
    float t = 0.15 + patternAt(at * 0.5 * effectInfo.xy + effectInfo.xy) * 0.1;
    float3 last = p;
    float3 s = p;
    float found = 0.0;
    float steps = 0.0;
    float2 hit = local;
    [loop] for (int i = 0; i < 28; i++)
    {
        s = p + ray * t;
        float2 there = localOfPlace(s);
        if (s.z <= 0.05 || there.x < 0.0 || there.y < 0.0 || there.x > 1.0 || there.y > 1.0)
        {
            break;
        }
        float scene = distanceAt(there);
        if (s.z > scene && s.z - scene < 0.3 + t * 0.15)
        {
            found = 1.0;
            break;
        }
        last = s;
        t *= 1.18;
        steps += 1.0;
    }
    if (found > 0.0)
    {
        // Closer, between the last step and the one that went behind; after the walk, which some GPUs need.
        float3 a = last, b = s;
        [unroll] for (int k = 0; k < 5; k++)
        {
            float3 m = (a + b) * 0.5;
            if (m.z > distanceAt(localOfPlace(m)))
            {
                b = m;
            }
            else
            {
                a = m;
            }
        }
        hit = localOfPlace(b);
        float2 edge = min(hit, 1.0 - hit);
        found = saturate(min(edge.x, edge.y) * 8.0) * (1.0 - steps / 28.0);
    }
    float fresnel = lerp(0.3 + 0.55 * mirror, 1.0, pow(1.0 - saturate(dot(-view, n)), 3.0));
    float3 seen = image.SampleLevel(imageSampler, fullOf(hit), 0).rgb;
    // Where nothing was found, the sky, as the ray goes up toward its top.
    float3 sky = lerp(values[2].rgb, values[1].rgb, saturate(dot(ray, effectUp.xyz)));
    seen = lerp(seen, lerp(sky, seen, found), values[0].y);
    found = lerp(found, 1.0, values[0].y);
    return float4(lerp(color, seen, saturate(strength * wet * faces * found * fresnel)), 1.0);
}

// Light under skin: where meshes marked skin in their alpha (one half, while Space::skinScatter is on), a blur along
// values[0].zw, red reaching furthest and blue least as light does under skin, as many metres on the skin each side as
// values[0].y, and not across an edge nor off the skin; how bright each pixel is stays mostly its own, so the skin's
// detail stays and its colour spreads. values[0].x: how much; values[1].x: 1 on the last pass, which
// gives skin back its alpha.
float skinOf(float alpha)
{
    return saturate(1.0 - abs(alpha - 0.5) * 25.0);
}

float4 scatterPs(float2 at : TEXCOORD0) : SV_Target
{
    float2 local = localOf(at);
    float4 own = image.SampleLevel(imageSampler, fullOf(local), 0);
    float skin = skinOf(own.a);
    if (skin <= 0.0)
    {
        return own;
    }
    float away = distanceAt(local);
    float2 step = values[0].zw * (0.5 * effectScene.xy / away) * (values[0].y / 6.0);
    float3 spread = float3(0.5, 0.22, 0.12) * 6.0;
    float3 sum = own.rgb;
    float3 weight = float3(1.0, 1.0, 1.0);
    [unroll] for (int i = -6; i <= 6; i++)
    {
        if (i == 0)
        {
            continue;
        }
        float2 there = saturate(local + step * float(i));
        float4 c = image.SampleLevel(imageSampler, fullOf(there), 0);
        float follow = skinOf(c.a) * saturate(1.0 - abs(distanceAt(there) - away) / (values[0].y * 2.0));
        float3 seen = lerp(own.rgb, c.rgb, follow);
        float3 w = exp(-0.5 * float(i * i) / (spread * spread));
        sum += seen * w;
        weight += w;
    }
    float3 color = lerp(own.rgb, sum / weight, float3(0.9, 0.7, 0.5) * (skin * values[0].x));
    // The skin's own detail, freckles and pores, kept in how bright it is; its colour is what bleeds, red into shadow.
    float3 grey = float3(0.3, 0.59, 0.11);
    color *= lerp(1.0, dot(own.rgb, grey) / max(dot(color, grey), 0.0001), 0.75 * skin);
    return float4(color, values[1].x > 0.5 ? lerp(own.a, 1.0, skin) : own.a);
}

// Depth of field: nearer or further than the focus, a disc of the colours around, as big as each is out of focus; the
// brightest weigh the most, so lights spread into round bokeh. values[0]: focus away, depth in focus, how far
// beyond it is the most blurred, the most blur in pixels.
float blurOf(float away)
{
    return saturate((abs(away - values[0].x) - values[0].y) / max(values[0].z, 0.001)) * values[0].w;
}

float4 focusPs(float2 at : TEXCOORD0) : SV_Target
{
    float2 local = localOf(at);
    float own = blurOf(distanceAt(local));
    float2 pixel = 1.0 / effectInfo.xy;
    float3 sum = image.SampleLevel(imageSampler, fullOf(local), 0).rgb;
    float3 color = sum;
    float weight = 1.0;
    if (values[0].w <= 0.0)
    {
        return float4(color, 1.0);
    }
    float reach = values[0].w;
    [loop] for (int i = 0; i < 40; i++)
    {
        float t = (float(i) + 0.5) / 40.0;
        float angle = float(i) * 2.399963;
        float2 offset = float2(cos(angle), sin(angle)) * sqrt(t) * reach;
        float2 there = local + offset * pixel;
        float far = length(offset);
        float theirs = blurOf(distanceAt(there));
        // What is blurred enough reaches here; what is behind something sharp doesn't.
        float reaches = saturate(min(theirs, own + 2.0) - far + 1.0);
        if (reaches <= 0.0)
        {
            continue;
        }
        float3 c = image.SampleLevel(imageSampler, fullOf(there), 0).rgb;
        float bright = dot(c, float3(0.3, 0.59, 0.11));
        float w = reaches * (1.0 + values[1].x * bright * bright * bright * bright * 8.0);
        sum += c * w;
        weight += w;
    }
    return float4(sum / weight, 1.0);
}

// Auto exposure. How bright the view is on average, into one pixel, moving there by values[0].x of the way.
float4 meterPs(float2 at : TEXCOORD0) : SV_Target
{
    float sum = 0.0;
    [loop] for (int y = 0; y < 8; y++)
    {
        [loop] for (int x = 0; x < 8; x++)
        {
            float2 local = (float2(float(x), float(y)) + 0.5) / 8.0;
            float3 c = image.SampleLevel(imageSampler, fullOf(local), 0).rgb;
            sum += log(dot(c, float3(0.3, 0.59, 0.11)) + 0.02);
        }
    }
    float average = exp(sum / 64.0);
    return float4(average, average, average, values[0].x);
}

// Brighter or darker toward values[0].y, by no more than values[0].z either way.
float4 exposePs(float2 at : TEXCOORD0) : SV_Target
{
    float2 local = localOf(at);
    float3 color = image.SampleLevel(imageSampler, fullOf(local), 0).rgb;
    float average = extraImage.SampleLevel(pointSampler, float2(0.5, 0.5), 0).r;
    float gain = clamp(values[0].y / max(average, 0.01), 1.0 / values[0].z, values[0].z);
    // Brighter without burning out: the darkest lifted the most, white staying white and what is nearly white keeping
    // its colour.
    float3 lifted = gain > 1.0 ? color * gain / (1.0 + (gain - 1.0) * color) : color * gain;
    return float4(saturate(lifted), 1.0);
}
