#version 460
// HairRt: strand hair deep opacity map, layer pass (vkhair::HairDeep, docs/hair/DEEP_SHADOWS.md): each strand fragment
// adds its coverage (strand layers; ribbons widened to a texel keep their real width as coverage, shadow-LOD ribbons
// stand for `stride` strands) to the depth slab behind the first strand it falls in: rgba = 4 slabs, additive.
// sun.glsl ouHairDeepT reads it. OpenUnderworld code.
#include "hair_strands.glsl"

layout(location = 4) in float vT;
layout(location = 5) in float vCoverage;
layout(set = 1, binding = 0) uniform sampler2D uFront;
layout(std140, set = 1, binding = 1) uniform HairDeepBlock { mat4 lightViewProj; vec4 params; vec4 layers; } deep;
layout(location = 0) out vec4 oLayers;

void main()
{
    float d = (gl_FragCoord.z - texelFetch(uFront, ivec2(gl_FragCoord.xy), 0).r) * deep.params.w;
    int slab = d < deep.layers.x ? 0 : d < deep.layers.y ? 1 : d < deep.layers.z ? 2 : 3;
    vec4 one = vec4(0.0);
    one[slab] = hairCoverage(vCoverage, vT);
    oLayers = one;
}
