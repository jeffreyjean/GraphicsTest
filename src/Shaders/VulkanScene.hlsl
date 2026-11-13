struct Constants { float time; float aspect; float2 unused; };
[[vk::push_constant]] ConstantBuffer<Constants> constants;

struct VSOut {
    float4 pos : SV_Position;
    [[vk::location(0)]] float2 uv : TEXCOORD0;
};

VSOut VSMain(uint id : SV_VertexID)
{
    VSOut o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(o.uv * 2 - 1, 0, 1);
    return o;
}

float3 Rotate(float3 p)
{
    float a = constants.time * 0.6;
    float s = sin(a), c = cos(a);
    p.xz = float2(c * p.x - s * p.z, s * p.x + c * p.z);
    a = 0.7 + sin(constants.time * 0.4) * 0.7;
    s = sin(a); c = cos(a);
    p.yz = float2(c * p.y - s * p.z, s * p.y + c * p.z);
    return p;
}

float Distance(float3 world)
{
    float3 p = Rotate(world);
    float torus = length(float2(length(p.xy) - 1.1, p.z)) - 0.3;
    float sphere = length(world) - 0.42;
    return min(torus, sphere);
}

float4 PSMain(VSOut i) : SV_Target
{
    float2 uv = (i.uv * 2 - 1) * float2(constants.aspect, -1);
    float3 eye = float3(0, 0, 4);
    float3 ray = normalize(float3(uv, -2));
    float travel = 0;
    float distance = 1;
    float3 p = eye;
    [loop] for (int step = 0; step < 96; ++step) {
        p = eye + ray * travel;
        distance = Distance(p);
        if (distance < 0.001 || travel > 8) break;
        travel += distance;
    }
    float3 color = float3(0.025, 0.008, 0.05) + float3(0.04, 0.015, 0.07) * (1 - saturate(length(uv) * 0.5));
    if (distance < 0.001) {
        float e = 0.002;
        float3 n = normalize(float3(
            Distance(p + float3(e,0,0)) - Distance(p - float3(e,0,0)),
            Distance(p + float3(0,e,0)) - Distance(p - float3(0,e,0)),
            Distance(p + float3(0,0,e)) - Distance(p - float3(0,0,e))));
        float3 light = normalize(float3(-0.6, 0.8, 1));
        float bands = 0.5 + 0.5 * sin(atan2(Rotate(p).y, Rotate(p).x) * 8 + constants.time * 2);
        float3 material = lerp(float3(0.05, 0.9, 0.35), float3(0.7, 0.035, 0.9), bands);
        float specular = pow(saturate(dot(n, normalize(light - ray))), 48);
        color = material * (0.2 + 0.8 * saturate(dot(n, light))) + specular * 0.7;
    }
    return float4(sqrt(saturate(color)), 1);
}
