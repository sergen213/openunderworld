#version 460
// FrameOptions::debugView surfaces (render/shaders/debug_view.glsl) with scene.vert and the scene layout: set 0 = the
// submesh texture, set 1 = the sun shadow set (AO, shadow map, eye). Compiled twice: as is (debug.frag.inc) and with
// -DOU_RT (debug_rt.frag.inc) for frames with RT, whose AO term is the RT AO map (sun.glsl ouAo).
#ifdef OU_RT
#extension GL_EXT_ray_query : require
#extension GL_EXT_buffer_reference : require
#extension GL_EXT_nonuniform_qualifier : require
#extension GL_EXT_shader_explicit_arithmetic_types_int64 : require
#define OU_RT_SET 2
#endif
#define OU_SHADOW_SET 1
layout(location = 0) in vec3 vNormal;
layout(location = 1) in vec2 vUv;
layout(location = 2) in vec4 vColor;
layout(location = 4) in vec3 vWorld;
// = ScenePush: lighting = the DebugView, rt = SubMesh::materialId, opacity = FrameOptions::debugDepthRange.
layout(push_constant) uniform Push { mat4 viewProj; mat4 model; int view; float alphaRef; uint id; float depthRange; } pc;
layout(set = 0, binding = 0) uniform sampler2D uTex;
layout(location = 0) out vec4 oColor;
#include "sun.glsl"
#include "shaders/debug_view.glsl"

void main() {
    vec4 c = texture(uTex, vUv) * vColor;
    if (c.a < pc.alphaRef) discard;
    oColor = vec4(ouDebugSurface(pc.view, c, vNormal, vWorld, pc.id, pc.depthRange, gl_FrontFacing), 1.0);
}
