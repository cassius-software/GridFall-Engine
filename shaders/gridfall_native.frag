#version 450

layout(location = 0) in vec3 inWorldPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;
layout(location = 3) in float inMatId;

layout(push_constant) uniform FramePC {
    mat4 viewProj;
    vec4 sunDirIntensity; // xyz = toward sun, w = intensity
    vec4 cameraPosTime;   // xyz = world eye pos, w = elapsed seconds
    vec4 venomFx;         // x = ev100_punch, y = muzzle_flash_01, z = desaturation, w = venom_blend
    vec4 renderFlags;     // x = output_is_unorm, y = fog_density, z = damage_flash_01, w = is_viewmodel
} pc;

layout(location = 0) out vec4 outFragColor;

vec3 srgbToLinear(vec3 c) {
    c = max(c, vec3(0.0));
    return mix(c / 12.92, pow((c + 0.055) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

vec3 linearToSrgb(vec3 c) {
    c = clamp(c, 0.0, 1.0);
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}

vec3 encodeOutput(vec3 c) {
    return (pc.renderFlags.x > 0.5) ? linearToSrgb(c) : clamp(c, 0.0, 1.0);
}

vec3 acesFilmic(vec3 x) {
    x = max(x, vec3(0.0));
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float valueNoise(vec2 p) {
    vec2 i = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    float a = hash21(i);
    float b = hash21(i + vec2(1.0, 0.0));
    float c = hash21(i + vec2(0.0, 1.0));
    float d = hash21(i + vec2(1.0, 1.0));
    return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}

float archGrid(vec3 p, vec3 n) {
    vec3 an = abs(n);
    vec2 uv = (an.y > 0.7) ? p.xz : ((an.x > 0.7) ? p.zy : p.xy);
    vec2 g = abs(fract(uv * 0.5 - 0.5) - 0.5) / max(fwidth(uv * 0.5), vec2(0.002));
    float line = 1.0 - clamp(min(g.x, g.y), 0.0, 1.0);
    return line;
}

void main() {
    float nlen = length(inNormal);
    vec3 N = (nlen > 1e-5) ? (inNormal / nlen) : vec3(0.0, 1.0, 0.0);
    float grid = archGrid(inWorldPos, N);

    // mat_id 6.0: unlit 2D HUD / crosshair (drawn in NDC after depth clear)
    if (inMatId > 5.5) {
        outFragColor = vec4(encodeOutput(srgbToLinear(inColor)), 1.0);
        return;
    }

    vec3 base = srgbToLinear(inColor);
    bool isVm = (pc.renderFlags.w > 0.5);
    int mat = int(floor(inMatId + 0.5));

    // mat_id 5.0: emissive (neon signs, optic lenses, visors, muzzle flashes, tracers, intel)
    if (mat == 5) {
        vec3 em = base * (isVm ? 2.4 : 2.8);
        if (!isVm) {
            float dist = length(pc.cameraPosTime.xyz - inWorldPos);
            float fog = clamp(1.0 - exp(-dist * pc.renderFlags.y * 0.45), 0.0, 0.45);
            vec3 fogCol = mix(vec3(0.22, 0.28, 0.36), vec3(0.04, 0.12, 0.09), pc.venomFx.w * 0.65);
            em = mix(em, fogCol, fog);
        }
        outFragColor = vec4(encodeOutput(acesFilmic(em)), 1.0);
        return;
    }

    vec3 toCam = pc.cameraPosTime.xyz - inWorldPos;
    float dist = length(toCam);
    vec3 V = toCam / max(dist, 1e-4);
    vec3 L = normalize(pc.sunDirIntensity.xyz);
    vec3 H = normalize(L + V);

    // Material properties (linear roughness & specular strength)
    // 0 = glass, 1 = drywall, 2 = concrete, 3 = steel/weapon, 4 = bedrock/asphalt ground
    float roughness = 0.72;
    float specAmt   = 0.08;
    float gridAmt   = isVm ? 0.0 : 0.10;
    float microVar  = 1.0;

    if (!isVm) {
        vec3 an = abs(N);
        vec2 uv = (an.y > 0.7) ? inWorldPos.xz : ((an.x > 0.7) ? inWorldPos.zy : inWorldPos.xy);
        float n0 = valueNoise(uv * 0.65);
        float n1 = valueNoise(uv * 2.8 + 13.7);
        microVar = 0.88 + 0.16 * n0 + 0.08 * n1;
        if (mat == 4) {
            // Damp urban asphalt / ground (no longer colliding with emissive!)
            float puddle = smoothstep(0.56, 0.72, n0);
            roughness = mix(0.68, 0.14, puddle);
            specAmt   = mix(0.10, 0.55, puddle);
            base     *= mix(1.0, 0.62, puddle);
            gridAmt   = 0.08;
        } else if (mat == 0) {
            roughness = 0.16;
            specAmt   = 0.50;
            gridAmt   = 0.04;
        } else if (mat == 1) {
            roughness = 0.84;
            specAmt   = 0.05;
            gridAmt   = 0.05;
        } else if (mat == 3) {
            roughness = 0.32;
            specAmt   = 0.42;
            gridAmt   = 0.06;
        }
    } else {
        if (mat == 3) { roughness = 0.28; specAmt = 0.55; }
        else          { roughness = 0.62; specAmt = 0.14; }
    }

    base *= microVar * (1.0 - grid * gridAmt);

    // Directional key sun + subtle cool-warm hemisphere ambient + opposite rim
    float ndl = max(dot(N, L), 0.0);
    float ndv = max(dot(N, V), 0.0);
    float hemi = 0.5 * N.y + 0.5;
    vec3 skyAmb    = vec3(0.30, 0.38, 0.50);
    vec3 groundAmb = vec3(0.10, 0.10, 0.11);
    vec3 ambient   = mix(groundAmb, skyAmb, hemi) * (isVm ? 0.95 : 0.78);

    // Analytic ground-contact darkening on vertical surfaces (plants walls & agents)
    if (!isVm && abs(N.y) < 0.75) {
        float ao = mix(0.58, 1.0, smoothstep(-0.05, 0.85, inWorldPos.y));
        ambient *= ao;
    }

    // Back-rim fill so vertical faces in shadow retain crisp separation
    vec3 L2 = normalize(vec3(-L.x, 0.35, -L.z));
    float ndl2 = max(dot(N, L2), 0.0);
    vec3 fillCol = vec3(0.16, 0.22, 0.30) * ndl2 * 0.55;

    float specPow = mix(128.0, 12.0, roughness * roughness);
    float spec = pow(max(dot(N, H), 0.0), specPow) * specAmt * (0.25 + 0.75 * ndl);
    float fresnel = pow(1.0 - ndv, 4.0) * (1.0 - roughness) * 0.22;

    vec3 sunCol = vec3(1.15, 1.08, 0.98) * pc.sunDirIntensity.w;
    vec3 lit = base * (ambient + fillCol + sunCol * ndl) + sunCol * spec + skyAmb * fresnel;

    // Dynamic muzzle-flash point illumination from camera/weapon
    float mf = pc.venomFx.y;
    if (mf > 0.001) {
        float mAtt = isVm ? 1.15 : (1.0 / (1.0 + dist * dist * 0.32));
        lit += (base * 0.9 + vec3(0.12)) * vec3(2.2, 1.35, 0.55) * mf * mAtt;
    }

    vec3 hdr = lit;
    if (!isVm) {
        float fog = clamp(1.0 - exp(-dist * pc.renderFlags.y), 0.0, 0.65);
        vec3 fogCol = mix(vec3(0.22, 0.28, 0.36), vec3(0.04, 0.14, 0.10), pc.venomFx.w * 0.65);
        hdr = mix(hdr, fogCol, fog);
    }

    // EV100 exposure punch + Scorpion Venom emerald tint + dry comedown desaturation
    hdr *= exp2(pc.venomFx.x * 0.45);
    hdr = mix(hdr, hdr * vec3(0.72, 1.24, 0.86), pc.venomFx.w * 0.42);
    float luma = dot(hdr, vec3(0.2126, 0.7152, 0.0722));
    hdr = mix(hdr, vec3(luma), clamp(pc.venomFx.z, 0.0, 0.85));

    // Brief crimson flash on taking damage / death
    if (pc.renderFlags.z > 0.001) {
        hdr = mix(hdr, hdr * vec3(1.35, 0.45, 0.40) + vec3(0.28, 0.02, 0.02), clamp(pc.renderFlags.z, 0.0, 0.75));
    }

    outFragColor = vec4(encodeOutput(acesFilmic(hdr)), 1.0);
}
