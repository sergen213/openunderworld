#version 460
// DebugView::ShadowAtlas (render/shaders/debug_view.glsl) with post.vert, the scene layout's sun shadow set (set 1).
#define OU_SHADOW_SET 1
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 oColor;
#include "sun.glsl"
#include "shaders/debug_view.glsl"

void main() { oColor = vec4(ouDebugShadowAtlas(vec2(vUv.x, 1.0 - vUv.y)), 1.0); } // row 0 at the bottom, as GL shows it
