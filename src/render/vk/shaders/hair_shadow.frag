#version 460
// Strand hair shadow casters (sun cascades, PSSM splits and spot tiles): depth only, the strands' dithered coverage as the
// alpha test. OpenUnderworld code.
#include "hair_strands.glsl"

layout(location = 4) in float vT;
layout(location = 5) in float vCoverage;
layout(location = 6) flat in uint vStrand;

void main()
{
    if (hairCoverage(vCoverage, vT) <= hairDither(gl_FragCoord.xy, vStrand)) discard;
}
