#version 460
// Renderer::renderPreview (mirrors GlRenderer.cpp kPreviewFs): texture x vertex colour, half-Lambert from a light
// behind the camera; alpha-tested submeshes discard below n1.w.
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in vec4 vColor;
layout(set = 0, binding = 0) uniform sampler2D uTex;
layout(push_constant) uniform Push { mat4 mvp; vec4 n0, n1, n2, light; } pc;
layout(location = 0) out vec4 oColor;
void main() {
    vec4 c = texture(uTex, vUv) * vColor;
    if (c.a < pc.n1.w) discard;
    vec3 n = normalize(vNormal) * (gl_FrontFacing ? 1.0 : -1.0);
    float l = pc.n0.w > 0.5 ? 1.0 : 0.3 + 0.7 * max(dot(n, pc.light.xyz), 0.0);
    oColor = vec4(c.rgb * l, c.a);
}
