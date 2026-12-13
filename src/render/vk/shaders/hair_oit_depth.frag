#version 460
// Strand hair blended transparency, first fringe pass (docs/hair/OIT.md; VkHair.cpp drawBlended): the nearest fringe
// fragment's distance (clip w, units) per pixel, by MIN blending into a single-sample target without depth test (the
// nearest of all fringe fragments at a pixel is a visible one whenever one is visible: hidden ones lie behind the
// occluder, visible ones in front of it). The accumulation pass weighs each fragment by how far behind it lies; the
// composite writes it as depth. OpenUnderworld code.
#include "hair_strands.glsl"

layout(location = 3) in float vAcross;
layout(location = 4) in float vT;
layout(location = 5) in float vCoverage;
layout(location = 9) in float vHalfPx;
layout(location = 0) out float oNearest;

void main()
{
    float alpha = hairBlendAlpha(vCoverage, vT, vAcross, vHalfPx);
    if (alpha >= kHairCoreAlpha || alpha < 1.0 / 255.0) discard; // the core / nothing (hair_strands.frag mode 6)
    oNearest = 1.0 / gl_FragCoord.w;
}
