#pragma once

inline constexpr unsigned kPatchVertices = 6 * 4;
inline constexpr unsigned kCubeInstances = 24 * 24 + 1;
inline constexpr unsigned kCityInstances = 32 * 64 + 1;
inline constexpr float kCubeTessellation = 40;
inline constexpr float kCityTessellation = 64;
inline constexpr float kSceneLights = 64;
inline constexpr float kCityLights = 192;

inline constexpr char kSceneShaderHlsl[] = R"(
cbuffer Constants : register(b0) { float time; float aspect; float tessellation; float lightCount; };

struct ControlPoint {
    float3 local : POSITION;
    float3 normal : NORMAL;
    uint instance : TEXCOORD0;
    uint face : TEXCOORD1;
};

struct PatchFactors {
    float edge[4] : SV_TessFactor;
    float inside[2] : SV_InsideTessFactor;
};

struct VSOut {
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 view : TEXCOORD2;
    float3 object : TEXCOORD3;
    float material : TEXCOORD4;
    float3 color : COLOR0;
};

float3 RotateY(float3 p, float angle)
{
    float s = sin(angle), c = cos(angle);
    return float3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
}

float3 RotateX(float3 p, float angle)
{
    float s = sin(angle), c = cos(angle);
    return float3(p.x, c * p.y - s * p.z, s * p.y + c * p.z);
}

VSOut Project(float3 world, float3 normal, float3 color, float radius, float height, float cameraSpeed,
              float targetHeight)
{
    float3 eye = float3(radius * sin(time * cameraSpeed), height, radius * cos(time * cameraSpeed));
    float3 forward = normalize(float3(0, targetHeight, 0) - eye);
    float3 right = normalize(cross(float3(0, 1, 0), forward));
    float3 up = cross(forward, right);
    float3 delta = world - eye;
    float3 view = float3(dot(delta, right), dot(delta, up), dot(delta, forward));
    VSOut o;
    o.pos = float4(view.x * 1.8 / aspect, view.y * 1.8, view.z * (100.0 / 99.9) - 0.1 * (100.0 / 99.9), view.z);
    o.world = world;
    o.normal = normal;
    o.view = eye - world;
    o.object = 0;
    o.material = 0;
    o.color = color;
    return o;
}

ControlPoint VSMain(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    static const float3 normals[6] = {
        float3(1,0,0), float3(-1,0,0), float3(0,1,0),
        float3(0,-1,0), float3(0,0,1), float3(0,0,-1)
    };
    float3 n = normals[vertex / 4];
    float3 u = abs(n.y) > 0.5 ? float3(1,0,0) : normalize(cross(float3(0,1,0), n));
    float3 v = cross(n, u);
    uint corner = vertex % 4;
    ControlPoint o;
    o.local = n + u * ((corner & 1) * 2.0 - 1) + v * ((corner >> 1) * 2.0 - 1);
    o.normal = n;
    o.instance = instance;
    o.face = vertex / 4;
    return o;
}

PatchFactors TessFactors(InputPatch<ControlPoint, 4> patch)
{
    PatchFactors f;
    f.edge[0] = f.edge[1] = f.edge[2] = f.edge[3] = tessellation;
    f.inside[0] = f.inside[1] = tessellation;
    return f;
}

[domain("quad")]
[partitioning("integer")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(4)]
[patchconstantfunc("TessFactors")]
[maxtessfactor(64.0)]
ControlPoint HSMain(InputPatch<ControlPoint, 4> patch, uint id : SV_OutputControlPointID)
{
    return patch[id];
}

// Height and analytic gradient for animated, multi-octave surface displacement.
float4 Detail(float3 p, uint octaves)
{
    float4 value = 0;
    float frequency = 1, amplitude = 0.5;
    [loop] for (uint octave = 0; octave < octaves; ++octave) {
        float3 phase = p * frequency + time * float3(0.17, -0.13, 0.11) + octave * 1.71;
        float3 s = sin(phase), c = cos(phase);
        value.x += amplitude * s.x * s.y * s.z;
        value.yzw += amplitude * frequency * float3(c.x*s.y*s.z, s.x*c.y*s.z, s.x*s.y*c.z);
        frequency *= 1.93;
        amplitude *= 0.5;
    }
    return value;
}

float3 SurfacePosition(const OutputPatch<ControlPoint, 4> patch, float2 uv)
{
    return lerp(lerp(patch[0].local, patch[1].local, uv.x),
                lerp(patch[2].local, patch[3].local, uv.x), uv.y);
}

[domain("quad")]
VSOut DSCubes(PatchFactors factors, float2 uv : SV_DomainLocation, const OutputPatch<ControlPoint, 4> patch)
{
    uint instance = patch[0].instance;
    float3 n = patch[0].normal;
    float3 p = SurfacePosition(patch, uv);
    float4 detail = Detail(p * 2 + instance * 0.37, 8);
    float mask = sin(uv.x * 3.14159265) * sin(uv.y * 3.14159265);
    p += n * (detail.x * mask * 0.12);
    n = normalize(n - (detail.yzw - n * dot(n, detail.yzw)) * mask * 0.24);
    float3 color;
    if (instance == 0) {
        p = p * float3(7.7, 0.15, 7.7) + float3(0, -0.15, 0);
        color = float3(0.16, 0.09, 0.045);
    } else {
        uint id = instance - 1;
        float h = 0.5 + 0.9 * (1 + sin(time * 1.4 + id * 0.37));
        float angle = time * 0.5 + id * 0.21;
        float3 scale = float3(0.22, h * 0.5, 0.22);
        p *= scale;
        p = RotateY(p, angle) + float3((int(id % 24) - 11.5) * 0.62, h * 0.5, (int(id / 24) - 11.5) * 0.62);
        n = RotateY(normalize(n / scale), angle);
        color = lerp(float3(0.9, 0.12, 0.015), float3(1, 0.7, 0.12), 0.5 + 0.5 * sin(id * 1.7));
    }
    return Project(p, n, color, 17, 12, 0.12, 0.4);
}

[domain("quad")]
VSOut DSCity(PatchFactors factors, float2 uv : SV_DomainLocation, const OutputPatch<ControlPoint, 4> patch)
{
    uint instance = patch[0].instance;
    float3 object = SurfacePosition(patch, uv);
    float3 n = patch[0].normal;
    float4 detail = Detail(object * 3 + instance * 0.19, 8);
    float mask = sin(uv.x * 3.14159265) * sin(uv.y * 3.14159265);
    float3 p = object + n * (detail.x * mask * 0.035);
    n = normalize(n - (detail.yzw - n * dot(n, detail.yzw)) * mask * 0.1);
    float material = 0;
    float3 color = float3(0.02, 0.7, 1);
    if (instance == 0) {
        float3 scale = float3(15, 0.2, 15);
        p = p * scale + float3(0, -0.2, 0);
        n = normalize(n / scale);
    } else if (instance <= 577) {
        uint id = instance > 1 ? instance - 2 : 0;
        float3 center = instance == 1 ? float3(0, 0, 0) :
            float3((int(id % 24) - 11.5) * 0.68, 0, (int(id / 24) - 11.5) * 0.68);
        float height = 0.9 + 3.1 * (0.5 + 0.5 * sin(id * 1.71 + cos(id * 0.31)));
        float width = 0.19 + 0.055 * (0.5 + 0.5 * sin(id * 2.3));
        float radial = length(center.xz);
        if (radial < 1.6 || abs(radial - 4.5) < 0.6 || abs(radial - 7.7) < 0.6)
            height = min(height, 0.65);
        if (instance == 1) { height = 8.5; width = 0.9; }
        float h = saturate(object.y * 0.5 + 0.5);
        float roundness = instance == 1 ? 0.35 : id % 3 == 0 ? 1 : 0.1;
        p.xz = lerp(p.xz, p.xz * sqrt(max(0.001, 1 - p.zx * p.zx * 0.5)), roundness);
        float3 roundedNormal = float3(p.x, n.y, p.z);
        n = normalize(lerp(n, roundedNormal, roundness * (1 - abs(patch[0].normal.y))));
        float terrace = (1 - floor(h * 4) * 0.055) * (1 - h * 0.25);
        p.xz *= terrace;
        float3 scale = float3(width, height * 0.5, width);
        p *= scale;
        n = normalize(n / scale);
        float twist = h * (instance == 1 ? 0.45 : sin(id * 1.3) * 0.3);
        p = RotateY(p, twist) + center + float3(0, height * 0.5, 0);
        n = RotateY(n, twist);
        color = id % 5 == 0 ? float3(1, 0.025, 0.45) : float3(0.025, 0.55, 1);
        material = instance == 1 ? 2 : 1;
    } else if (instance <= 581) {
        uint road = instance - 578;
        float major = ((patch[0].face + uv.x) / 6) * 6.2831853;
        float minor = uv.y * 6.2831853;
        float orbit = road == 0 ? 4.5 : road == 1 ? 7.7 : road == 2 ? 3 : 0.85;
        float altitude = road < 2 ? 1.6 : road == 2 ? 4.7 : 8.7;
        float breadth = road == 3 ? 0.045 : 0.16;
        p = float3((orbit + breadth * cos(minor)) * cos(major), 0.05 * sin(minor),
                   (orbit + breadth * cos(minor)) * sin(major));
        n = normalize(float3(cos(minor) * cos(major) / breadth, sin(minor) / 0.05,
                             cos(minor) * sin(major) / breadth));
        if (road == 3) {
            float tilt = 0.18 * sin(time * 0.4);
            p = RotateX(p, tilt);
            n = RotateX(n, tilt);
        }
        p.y += altitude;
        color = road % 2 ? float3(1, 0.025, 0.4) : float3(0.015, 0.7, 1);
        material = 3;
    } else {
        uint id = instance - 582;
        float3 center;
        float angle;
        if (id < 384) {
            uint road = id % 3;
            float orbit = road == 0 ? 4.5 : road == 1 ? 7.7 : 3;
            float altitude = road < 2 ? 1.72 : 4.82;
            angle = id * 2.39996323 + time * (0.16 + (id % 5) * 0.013);
            center = float3(orbit * cos(angle), altitude, orbit * sin(angle));
            angle = -angle;
        } else {
            float direction = id % 4 < 2 ? 1 : -1;
            float travel = frac(id * 0.61803399 + time * direction * (0.025 + (id % 5) * 0.002)) * 15 - 7.5;
            float lane = (int((id / 2) % 23) - 11) * 0.68;
            center = id % 2 ? float3(lane, 0.15, travel) : float3(travel, 0.15, lane);
            angle = (id % 2 ? 0 : 1.5707963) + (direction < 0 ? 3.14159265 : 0);
        }
        float3 scale = float3(0.025, 0.018, 0.065);
        p = RotateY(p * scale, angle) + center;
        n = RotateY(normalize(n / scale), angle);
        color = id % 4 ? float3(0.08, 0.65, 1) : float3(1, 0.2, 0.04);
        material = 4;
    }
    VSOut o = Project(p, n, color, 21, 12, 0.035, 1.8);
    o.object = object;
    o.material = material;
    return o;
}

float3 SurfaceLighting(VSOut i, float3 n, float roughness)
{
    float3 v = normalize(i.view);
    float nv = max(0.001, saturate(dot(n, v)));
    float a2 = pow(roughness, 4);
    float3 f0 = lerp(0.04, i.color, 0.35);
    float3 color = i.color * (0.08 + 0.3 * saturate(dot(n, normalize(float3(-0.5, 0.9, -0.4)))));
    [loop] for (uint index = 0; index < (uint)lightCount; ++index) {
        float angle = index * 2.39996323 + time * 0.2;
        float3 lightPos = float3(8 * cos(angle), 2 + 5 * sin(index * 1.7), 8 * sin(angle));
        float3 delta = lightPos - i.world;
        float distance2 = max(dot(delta, delta), 0.01);
        float3 l = delta * rsqrt(distance2);
        float3 h = normalize(l + v);
        float nl = saturate(dot(n, l)), nh = saturate(dot(n, h)), vh = saturate(dot(v, h));
        float denominator = nh * nh * (a2 - 1) + 1;
        float distribution = a2 / max(0.0001, 3.14159265 * denominator * denominator);
        float k = (roughness + 1) * (roughness + 1) / 8;
        float geometry = (nv / (nv * (1 - k) + k)) * (nl / (nl * (1 - k) + k));
        float3 fresnel = f0 + (1 - f0) * pow(1 - vh, 5);
        float3 specular = distribution * geometry * fresnel / max(0.001, 4 * nv * nl);
        float density = 0;
        [loop] for (uint sampleIndex = 0; sampleIndex < 6; ++sampleIndex) {
            float3 samplePos = i.world + l * (0.12 + sampleIndex * 0.23);
            density += saturate(Detail(samplePos * 2 + index * 0.13, 4).x + 0.2);
        }
        float visibility = exp(-density * 0.7);
        float3 radiance = (0.6 + 0.4 * cos(index + float3(0, 2, 4))) *
                          (2 / (1 + distance2 * 0.15)) * (64 / lightCount);
        color += ((1 - fresnel) * i.color / 3.14159265 + specular) * nl * radiance * visibility;
    }
    return color;
}

float4 PSMain(VSOut i) : SV_Target
{
    float4 material = Detail(i.world * 3, 6);
    float3 n = normalize(normalize(i.normal) + material.yzw * 0.04);
    float3 color = SurfaceLighting(i, n, 0.3 + 0.2 * saturate(material.x + 0.5));
    return float4(sqrt(saturate(color / (1 + color))), 1);
}

float4 PSCity(VSOut i) : SV_Target
{
    float3 p = i.object;
    float4 surfaceDetail = Detail(i.world * 5, 7);
    float3 accent = i.color;
    float3 emission = 0;
    float roughness = 0.28;
    if (i.material < 0.5) {
        float2 roads = abs(frac(i.world.xz / 0.68 + 0.5) - 0.5);
        float roadLine = 1 - smoothstep(0.006, 0.025, min(roads.x, roads.y));
        float pulse = 0.35 + 0.65 * pow(0.5 + 0.5 * sin(i.world.x * 2 + i.world.z * 3 - time * 2), 8);
        i.color = float3(0.012, 0.022, 0.035) * (0.8 + surfaceDetail.x * 0.4);
        emission = float3(0.015, 0.35, 0.65) * roadLine * pulse;
    } else if (i.material < 2.5) {
        float2 facade = float2(abs(p.x) > abs(p.z) ? p.z : p.x, p.y) * 0.5 + 0.5;
        float2 grid = facade * float2(6, i.material > 1.5 ? 48 : 24);
        float2 antialias = max(fwidth(grid), 0.002);
        float2 panes = 1 - smoothstep(float2(0.32, 0.22) - antialias,
                                      float2(0.32, 0.22) + antialias, abs(frac(grid) - 0.5));
        float seed = frac(sin(dot(floor(grid), float2(127.1, 311.7)) + floor(i.world.x + i.world.z)) * 43758.5453);
        float occupied = step(0.25, seed + 0.04 * sin(time * 0.7 + seed * 31));
        float edge = pow(saturate((min(abs(p.x), abs(p.z)) - 0.88) / 0.12), 2);
        float bands = 1 - smoothstep(0.025, 0.07, abs(frac((p.y * 0.5 + 0.5) * 4) - 0.5));
        i.color = float3(0.012, 0.024, 0.055) * (0.9 + surfaceDetail.x * 0.4);
        emission = lerp(accent, float3(1, 0.6, 0.18), step(0.94, seed)) *
                   panes.x * panes.y * occupied * 0.85;
        emission += accent * (edge * 1.8 + bands * 0.5);
        if (i.material > 1.5) {
            float logo = pow(saturate(1 - abs(length((facade - float2(0.5, 0.65)) * float2(2, 4)) - 0.3) * 35), 2);
            emission += float3(0.2, 0.9, 1) * logo * (2 + sin(time * 1.2));
        }
    } else if (i.material < 3.5) {
        i.color = float3(0.01, 0.035, 0.07);
        emission = accent * (1.1 + 0.3 * sin(i.world.x * 3 + i.world.z * 2 - time * 3));
    } else {
        i.color = float3(0.02, 0.04, 0.08);
        emission = accent * 2 + float3(0.7, 0.9, 1) * smoothstep(0.5, 0.9, p.z) * 3;
    }
    float3 n = normalize(normalize(i.normal) + surfaceDetail.yzw * 0.015);
    float3 color = SurfaceLighting(i, n, roughness) + emission;
    float haze = 1 - exp(-length(i.view) * 0.008);
    color = lerp(color, float3(0.012, 0.035, 0.09), haze);
    return float4(pow(saturate(color / (1 + color)), 1.0 / 2.2), 1);
}

struct SkyOut {
    float4 pos : SV_Position;
    float2 uv : TEXCOORD0;
};

SkyOut VSBackground(uint vertex : SV_VertexID)
{
    SkyOut o;
    o.uv = float2((vertex << 1) & 2, vertex & 2);
    o.pos = float4(o.uv * float2(2, -2) + float2(-1, 1), 1, 1);
    return o;
}

float4 PSBackground(SkyOut i) : SV_Target
{
    float2 uv = (i.uv * 2 - 1) * float2(aspect, 1);
    float cloud = Detail(float3(uv * 1.4, 1.7), 6).x;
    float dust = Detail(float3(uv * 3 + cloud, -2), 5).x;
    float density = pow(saturate(0.3 + cloud * 0.6 + dust * 0.3), 3);
    float horizon = exp(-abs(uv.y + 0.15) * 2);
    float3 color = float3(0.001, 0.003, 0.012) + float3(0.008, 0.02, 0.05) * horizon +
                   density * lerp(float3(0.02, 0.06, 0.18), float3(0.13, 0.015, 0.1), saturate(dust + 0.5));
    float2 grid = (uv + float2(time * 0.001, 0)) * 110;
    float2 cell = floor(grid), offset = frac(grid) - 0.5;
    float seed = frac(sin(dot(cell, float2(127.1, 311.7))) * 43758.5453);
    float star = step(0.995, seed) * exp(-dot(offset, offset) * 160) *
                 (0.7 + 0.3 * sin(time * 0.8 + seed * 80));
    color += lerp(float3(0.3, 0.65, 1), float3(1, 0.65, 0.3), frac(seed * 31)) * star * 1.8;
    return float4(pow(saturate(color), 1.0 / 2.2), 1);
}
)";
