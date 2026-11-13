#pragma once

inline constexpr unsigned kCubeVertices = 36;
inline constexpr unsigned kCubeInstances = 145;
inline constexpr unsigned kSphereVertices = 32 * 24 * 6;
inline constexpr unsigned kSphereInstances = 49;

inline constexpr char kSceneShaderHlsl[] = R"(
cbuffer Constants : register(b0) { float time; float aspect; float2 unused; };

struct VSOut {
    float4 pos : SV_Position;
    float3 world : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float3 view : TEXCOORD2;
    float3 color : COLOR0;
};

float3 RotateY(float3 p, float angle)
{
    float s = sin(angle), c = cos(angle);
    return float3(c * p.x + s * p.z, p.y, -s * p.x + c * p.z);
}

VSOut Project(float3 world, float3 normal, float3 color, float radius, float height)
{
    float3 eye = float3(radius * sin(time * 0.12), height, radius * cos(time * 0.12));
    float3 forward = normalize(float3(0, 0.4, 0) - eye);
    float3 right = normalize(cross(float3(0, 1, 0), forward));
    float3 up = cross(forward, right);
    float3 delta = world - eye;
    float3 view = float3(dot(delta, right), dot(delta, up), dot(delta, forward));
    VSOut o;
    o.pos = float4(view.x * 1.8 / aspect, view.y * 1.8, view.z * (100.0 / 99.9) - 0.1 * (100.0 / 99.9), view.z);
    o.world = world;
    o.normal = normal;
    o.view = eye - world;
    o.color = color;
    return o;
}

VSOut VSCubes(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    static const float3 normals[6] = {
        float3(1,0,0), float3(-1,0,0), float3(0,1,0),
        float3(0,-1,0), float3(0,0,1), float3(0,0,-1)
    };
    static const uint corners[6] = {0, 1, 2, 2, 1, 3};
    float3 n = normals[vertex / 6];
    float3 u = abs(n.y) > 0.5 ? float3(1,0,0) : normalize(cross(float3(0,1,0), n));
    float3 v = cross(n, u);
    uint corner = corners[vertex % 6];
    float3 p = n + u * ((corner & 1) * 2.0 - 1) + v * ((corner >> 1) * 2.0 - 1);
    float3 color;
    if (instance == 0) {
        p = p * float3(7.7, 0.15, 7.7) + float3(0, -0.15, 0);
        color = float3(0.16, 0.09, 0.045);
    } else {
        uint id = instance - 1;
        float h = 0.8 + 0.65 * (1 + sin(time * 1.4 + id * 0.37));
        float angle = time * 0.5 + id * 0.21;
        p *= float3(0.38, h * 0.5, 0.38);
        p = RotateY(p, angle) + float3((int(id % 12) - 5.5) * 1.2, h * 0.5, (int(id / 12) - 5.5) * 1.2);
        n = RotateY(n, angle);
        color = lerp(float3(0.9, 0.12, 0.015), float3(1, 0.7, 0.12), 0.5 + 0.5 * sin(id * 1.7));
    }
    return Project(p, n, color, 17, 12);
}

VSOut VSSpheres(uint vertex : SV_VertexID, uint instance : SV_InstanceID)
{
    static const uint corners[6] = {0, 1, 2, 2, 1, 3};
    uint cell = vertex / 6;
    uint corner = corners[vertex % 6];
    float longitude = ((cell % 32) + (corner & 1)) * (6.2831853 / 32);
    float latitude = ((cell / 32) + (corner >> 1)) * (3.14159265 / 24);
    float3 n = float3(sin(latitude) * cos(longitude), cos(latitude), sin(latitude) * sin(longitude));
    float3 center = 0;
    float radius = 1.65;
    if (instance > 0) {
        uint id = instance - 1, ring = id / 16;
        float angle = (id % 16) * (6.2831853 / 16) + time * (ring == 1 ? -0.4 : 0.3 + ring * 0.1);
        float orbit = 3.1 + ring * 1.6;
        center = float3(orbit * cos(angle), sin(angle + ring) * (0.7 + ring * 0.45), orbit * sin(angle));
        radius = 0.32 + 0.1 * (1 + sin(id * 2.1));
    }
    float3 p = center + n * radius;
    float bands = 0.5 + 0.5 * sin(latitude * 8 + longitude * 3 + time);
    float3 color = lerp(float3(0.015, 0.09, 0.65), float3(0.05, 0.85, 1), bands);
    return Project(p, n, color, 12, 7);
}

float4 PSMain(VSOut i) : SV_Target
{
    float3 n = normalize(i.normal);
    float3 light = normalize(float3(-0.5, 0.9, -0.4));
    float diffuse = saturate(dot(n, light));
    float specular = pow(saturate(dot(n, normalize(light + normalize(i.view)))), 48);
    float3 toLight = float3(5 * sin(time), 5, 5 * cos(time)) - i.world;
    float fill = saturate(dot(n, normalize(toLight))) * 4 / (1 + dot(toLight, toLight) * 0.05);
    float3 color = i.color * (0.18 + diffuse * 0.8 + fill * 0.15) + specular * 0.65;
    return float4(sqrt(saturate(color)), 1);
}
)";
