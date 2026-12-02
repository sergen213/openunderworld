#version 460
// Renderer::renderPreview: one small scene, generic shading (mirrors GlRenderer.cpp kPreviewVs).
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUv;
layout(location = 3) in vec4 aColor;
// n0..n2: mat3(model) columns; n0.w = unlit, n1.w = alpha test; light.xyz: towards the light.
layout(push_constant) uniform Push { mat4 mvp; vec4 n0, n1, n2, light; } pc;
layout(location = 0) out vec3 vNormal;
layout(location = 1) out vec2 vUv;
layout(location = 2) out vec4 vColor;
void main() {
    vNormal = mat3(pc.n0.xyz, pc.n1.xyz, pc.n2.xyz) * aNormal;
    vUv = aUv;
    vColor = aColor;
    gl_Position = pc.mvp * vec4(aPos, 1.0);
}
