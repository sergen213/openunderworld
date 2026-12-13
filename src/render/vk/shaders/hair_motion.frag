#version 460
// Strand hair FSR motion vectors (fsr_mask.frag's encoding: UV-space previous - current, y down) from this and the
// previous frame's render positions; attachment 1 (reactivity) is masked off. OpenUnderworld code.
#include "hair_strands.glsl"

layout(location = 3) in float vAcross; // HairOit hook
layout(location = 4) in float vT;
layout(location = 5) in float vCoverage;
layout(location = 6) flat in uint vStrand;
layout(location = 7) in vec4 vCurrent;
layout(location = 8) in vec4 vPrevious;
layout(location = 9) in float vHalfPx; // HairOit hook
layout(location = 0) out vec2 oMotion;
layout(location = 1) out float oReactive;

void main()
{
    // HairOit hook: blended, every fragment a quarter covered or more carries the strand's motion (no dither)
    if (pc.eye.w == kHairModeMotionBlended ? hairBlendAlpha(vCoverage, vT, vAcross, vHalfPx) < 0.25
                                           : hairCoverage(vCoverage, vT) <= hairDither(gl_FragCoord.xy, vStrand)) discard;
    oMotion = (vPrevious.xy / vPrevious.w - vCurrent.xy / vCurrent.w) * vec2(0.5, -0.5);
    oReactive = 0.0;
}
