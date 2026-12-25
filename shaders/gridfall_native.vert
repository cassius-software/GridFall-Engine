#version 450

layout(location = 0) in vec3 inPos;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec3 inColor;
layout(location = 3) in float inMatId;

layout(push_constant) uniform FramePC {
    mat4 viewProj;
    vec4 sunDirIntensity; // xyz = normalized sun dir (toward sun), w = intensity
    vec4 cameraPosTime;   // xyz = world eye pos, w = elapsed seconds
    vec4 venomFx;         // x = ev100_punch, y = muzzle_flash_01, z = desaturation, w = venom_blend
    vec4 renderFlags;     // x = output_is_unorm, y = fog_density, z = damage_flash_01, w = is_viewmodel
} pc;

layout(location = 0) out vec3 outWorldPos;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec3 outColor;
layout(location = 3) out float outMatId;

void main() {
    outWorldPos = inPos;
    outNormal   = inNormal;
    outColor    = inColor;
    outMatId    = inMatId;
    gl_Position = pc.viewProj * vec4(inPos, 1.0);
}
