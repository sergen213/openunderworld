#version 460
// Sun shadow map (viewProj = light view-projection of one cascade), as GL kShadowVs.
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUv;
layout(push_constant) uniform Push { mat4 viewProj; mat4 model; int lighting; float alphaRef; } pc;
layout(location = 0) out vec2 vUv;
void main() {
    vUv = aUv;
    gl_Position = pc.viewProj * pc.model * vec4(aPos, 1.0);
    // lighting 2: a spot shadow map tile (original::LightMap) stores the linear depth z, as tru.exe's spot caster programs (VS slot 0x10: o0.z = |w|·z).
    if (pc.lighting == 2) gl_Position.z *= abs(gl_Position.w);
}
