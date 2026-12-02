#version 460
// Post pass of a FrameOptions::debugView: the debug image as drawn (no tone map, FXAA, atmosphere, filters).
layout(location = 0) in vec2 vUv;
layout(set = 0, binding = 0) uniform sampler2D uScene;
layout(location = 0) out vec4 oColor;
void main() { oColor = vec4(textureLod(uScene, vUv, 0.0).rgb, 1.0); }
