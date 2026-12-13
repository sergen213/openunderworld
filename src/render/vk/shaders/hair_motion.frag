#version 460
// Strand hair FSR motion vectors (fsr_mask.frag's encoding: UV-space previous - current, y down) from this and the
// previous frame's render positions; attachment 1 (reactivity) is masked off. OpenUnderworld code.
#include "hair_strands.glsl"

layout(location = 4) in float vT;
layout(location = 5) in float vCoverage;
layout(location = 6) flat in uint vStrand;
layout(location = 7) in vec4 vCurrent;
layout(location = 8) in vec4 vPrevious;
layout(location = 0) out vec2 oMotion;
layout(location = 1) out float oReactive;

void main()
{
    if (hairCoverage(vCoverage, vT) <= hairDither(gl_FragCoord.xy, vStrand)) discard;
    oMotion = (vPrevious.xy / vPrevious.w - vCurrent.xy / vCurrent.w) * vec2(0.5, -0.5);
    oReactive = 0.0;
}
