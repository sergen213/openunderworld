#version 460
// Strand hair debug views (hair_debug.vert): the line colour. OpenUnderworld code.
layout(location = 0) in vec4 vColor;
layout(location = 0) out vec4 oColor;
void main() { oColor = vColor; }
