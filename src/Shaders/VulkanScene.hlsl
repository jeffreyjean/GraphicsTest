struct Constants { float time; float aspect; float oceanSteps; float cloudSteps; };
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

float Hash(float3 p)
{
    p = frac(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return frac((p.x + p.y) * p.z);
}

float Noise(float3 p)
{
    float3 cell = floor(p), f = frac(p);
    f = f * f * (3 - 2 * f);
    return lerp(
        lerp(lerp(Hash(cell), Hash(cell + float3(1, 0, 0)), f.x),
             lerp(Hash(cell + float3(0, 1, 0)), Hash(cell + float3(1, 1, 0)), f.x), f.y),
        lerp(lerp(Hash(cell + float3(0, 0, 1)), Hash(cell + float3(1, 0, 1)), f.x),
             lerp(Hash(cell + float3(0, 1, 1)), Hash(cell + 1), f.x), f.y), f.z);
}

float Fbm(float3 p, uint octaves)
{
    float value = 0, amplitude = 0.5;
    [loop] for (uint octave = 0; octave < octaves; ++octave) {
        value += amplitude * Noise(p);
        p = p.yzx * 2.03 + float3(11.7, 5.3, 17.1);
        amplitude *= 0.5;
    }
    return value;
}

// Height, analytic x/z slopes, and crest concentration for a deep-water wave spectrum.
float4 Waves(float2 p)
{
    float4 result = 0;
    float frequency = 0.17, amplitude = 1.4;
    [loop] for (uint octave = 0; octave < 24; ++octave) {
        float angle = octave * 2.39996323;
        float2 wind = normalize(float2(cos(angle) * 0.65 + 0.8, sin(angle) * 0.4 - 0.7));
        float phase = dot(p, wind) * frequency - constants.time * sqrt(9.81 * frequency);
        float crest = exp(sin(phase) - 1);
        result.x += amplitude * (crest - 0.466);
        result.yz += wind * (amplitude * crest * cos(phase) * frequency);
        result.w += amplitude * pow(crest, 6);
        frequency *= 1.22;
        amplitude *= 0.79;
    }
    return result;
}

bool OceanHit(float3 eye, float3 ray, out float travel, out float4 waves)
{
    travel = 500;
    waves = 0;
    if (ray.y >= -0.01) return false;
    float near = max(0, (4 - eye.y) / ray.y);
    float far = min(500, (-3 - eye.y) / ray.y);
    if (far <= near) return false;
    float stride = (far - near) / constants.oceanSteps;
    float previous = near;
    [loop] for (uint sampleIndex = 1; sampleIndex <= (uint)constants.oceanSteps; ++sampleIndex) {
        float current = near + sampleIndex * stride;
        float3 p = eye + ray * current;
        if (p.y <= Waves(p.xz).x) {
            float low = previous, high = current;
            [unroll] for (uint refine = 0; refine < 8; ++refine) {
                float middle = (low + high) * 0.5;
                float3 q = eye + ray * middle;
                if (q.y > Waves(q.xz).x) low = middle;
                else high = middle;
            }
            travel = (low + high) * 0.5;
            waves = Waves((eye + ray * travel).xz);
            return true;
        }
        previous = current;
    }
    return false;
}

float3 SunDirection()
{
    return normalize(float3(-0.45, 0.65, -0.55));
}

float3 Sky(float3 ray)
{
    float horizon = pow(1 - abs(ray.y), 4);
    float3 color = lerp(float3(0.035, 0.075, 0.15), float3(0.23, 0.34, 0.42), horizon);
    float sun = saturate(dot(ray, SunDirection()));
    return color + float3(1, 0.55, 0.24) * (pow(sun, 512) * 3 + pow(sun, 16) * 0.15);
}

float CloudDensity(float3 world)
{
    float3 p = world - float3(0, 0, -12);
    float radius = length(p.xz);
    float eye = smoothstep(4, 7, radius);
    float edge = 1 - smoothstep(25, 36, radius);
    float top = 19 + 3 * exp(-pow((radius - 9) * 0.2, 2));
    float layer = smoothstep(6, 9, p.y) * (1 - smoothstep(top - 3, top, p.y));
    if (eye * edge * layer < 0.001) return 0;
    float angle = atan2(p.z, p.x);
    float arms = pow(0.5 + 0.5 * sin(angle * 4 - log(radius + 1) * 6 + constants.time * 0.35), 3);
    float twist = radius * 0.055 + constants.time * 0.055;
    float s = sin(twist), c = cos(twist);
    p.xz = float2(c * p.x - s * p.z, s * p.x + c * p.z);
    float detail = Fbm(p * 0.32 + float3(0, constants.time * 0.06, 0), 6);
    float billows = max(0, detail - 0.38 + arms * 0.22);
    return billows * (0.25 + 0.75 * arms) * eye * edge * layer * 2.4;
}

float CloudShadow(float3 p, uint samples, float stride)
{
    float opticalDepth = 0;
    [loop] for (uint sampleIndex = 0; sampleIndex < samples; ++sampleIndex)
        opticalDepth += CloudDensity(p + SunDirection() * ((sampleIndex + 0.5) * stride)) * stride;
    return exp(-opticalDepth * 0.9);
}

float2 CloudInterval(float3 eye, float3 ray, float limit)
{
    float3 inverse = 1 / (ray + 0.000001);
    float3 a = (float3(-36, 6, -48) - eye) * inverse;
    float3 b = (float3(36, 22, 24) - eye) * inverse;
    float3 low = min(a, b), high = max(a, b);
    return float2(max(0, max(low.x, max(low.y, low.z))),
                  min(limit, min(high.x, min(high.y, high.z))));
}

float Lightning()
{
    float phase = frac(constants.time / 8);
    return smoothstep(0.12, 0.14, phase) * (1 - smoothstep(0.16, 0.2, phase));
}

// Front-to-back Beer-Lambert integration, with secondary light rays for self-shadowing.
float4 Clouds(float3 eye, float3 ray, float limit, uint samples, uint shadowSamples, float jitter)
{
    float2 interval = CloudInterval(eye, ray, limit);
    float3 scatter = 0;
    float transmission = 1;
    if (interval.y <= interval.x) return float4(scatter, transmission);
    float stride = (interval.y - interval.x) / samples;
    float mu = dot(ray, SunDirection());
    float phase = 0.65 / pow(1.1225 - 0.7 * mu, 1.5);
    float flash = Lightning();
    [loop] for (uint sampleIndex = 0; sampleIndex < samples; ++sampleIndex) {
        float3 p = eye + ray * (interval.x + (sampleIndex + jitter) * stride);
        float density = CloudDensity(p);
        if (density > 0.001) {
            float visibility = CloudShadow(p, shadowSamples, 1.8);
            float3 illumination = float3(0.1, 0.17, 0.25) +
                                  float3(1.3, 1.1, 0.85) * visibility * phase;
            float3 delta = p - float3(-8, 13, -16);
            illumination += float3(0.35, 0.6, 1) * flash * exp(-dot(delta, delta) * 0.012) * 4;
            float absorption = 1 - exp(-density * stride * 0.9);
            scatter += transmission * absorption * illumination;
            transmission *= 1 - absorption;
            if (transmission < 0.01) break;
        }
    }
    return float4(scatter, transmission);
}

float4 PSMain(VSOut i) : SV_Target
{
    float2 uv = (i.uv * 2 - 1) * float2(constants.aspect, -1);
    float3 eye = float3(7 * sin(constants.time * 0.035), 60 + sin(constants.time * 0.13), 54);
    float3 forward = normalize(float3(0, 6, -12) - eye);
    float3 right = normalize(cross(forward, float3(0, 1, 0)));
    float3 up = cross(right, forward);
    float3 ray = normalize(forward * 1.45 + right * uv.x + up * uv.y);
    float jitter = 0.15 + Hash(float3(i.pos.xy, 0)) * 0.7;
    float travel;
    float4 waves;
    float3 color = Sky(ray);
    if (OceanHit(eye, ray, travel, waves)) {
        float3 p = eye + ray * travel;
        float3 n = normalize(float3(-waves.y, 1, -waves.z));
        float3 reflection = reflect(ray, n);
        float4 reflectedClouds = Clouds(p + n * 0.05, reflection, 300,
                                       (uint)constants.cloudSteps / 3, 4, jitter);
        float3 reflected = Sky(reflection) * reflectedClouds.a + reflectedClouds.rgb;
        float fresnel = 0.02 + 0.98 * pow(1 - saturate(dot(n, -ray)), 5);
        float shadow = CloudShadow(p + SunDirection() * 8, 12, 2);
        float3 water = float3(0.005, 0.085, 0.11) *
                       (0.3 + 0.7 * saturate(dot(n, SunDirection())) * shadow);
        water += float3(1.6, 1.1, 0.65) * pow(saturate(dot(reflection, SunDirection())), 220) * shadow;
        color = lerp(water, reflected, fresnel);
        float foam = saturate((waves.w - 1.6) * 2) *
                     (0.35 + 0.65 * Fbm(float3(p.xz * 1.3, constants.time * 0.25), 5));
        color = lerp(color, float3(0.65, 0.8, 0.85) * (0.4 + 0.6 * shadow), foam);
        color = lerp(color, Sky(ray), 1 - exp(-travel * 0.0025));
    }
    float4 clouds = Clouds(eye, ray, travel, (uint)constants.cloudSteps, 8, jitter);
    color = color * clouds.a + clouds.rgb;
    return float4(pow(saturate(color / (1 + color)), 1.0 / 2.2), 1);
}
