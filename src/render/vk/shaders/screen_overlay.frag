#version 460
// Screen filter material quads (render::ScreenOverlay; VkRenderer::recordScreenOverlays): post.vert's fullscreen triangle with a y-down
// viewport, so vUv (0, 0) = the top-left pixel, as D3D's screen uv.
layout(location = 0) in vec2 vUv;
layout(push_constant) uniform Push { vec4 colour; vec4 c100; vec4 c101; vec4 c102; int kind; float fade; } pc;
layout(set = 0, binding = 0) uniform sampler2D uCopy;    // the post target before this quad
layout(set = 1, binding = 0) uniform sampler2D uTexture; // the material's colour texture
layout(set = 2, binding = 0) uniform sampler2D uNormal;  // its normal map
layout(location = 0) out vec4 oColor;
vec3 ouOverlayCopy(vec2 s) { return textureLod(uCopy, s, 0.0).rgb; }
vec4 ouOverlayTexture(vec2 uv) { return texture(uTexture, uv); }
vec4 ouOverlayNormal(vec2 uv) { return texture(uNormal, uv); }
vec2 ouOverlayTexel() { return 1.0 / vec2(textureSize(uCopy, 0)); }
#include "shaders/screen_overlay.glsl"
void main() {
    vec4 c = ouScreenOverlay(pc.kind, vUv, pc.colour, pc.c100, pc.c101, pc.c102);
    oColor = vec4(c.rgb, c.a * (1.0 - pc.fade)); // the post pass faded the frame below (FrameOptions::screenFade)
}
