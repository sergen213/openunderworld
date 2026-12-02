// FrameOptions::debugView (render/Renderer.hpp DebugView; docs/RENDERING.md "Debug views"), shared by the OpenGL backend
// (GlRenderer kDebugFs*) and Vulkan (vk/shaders/debug.frag, debug_shadow.frag). After render/sun.glsl. `view` = the
// DebugView value.

// A stable colour per material id (0 = none: grey).
vec3 ouDebugMaterialColour(uint id) {
    if (id == 0u) return vec3(0.35);
    uint h = id * 2654435761u;
    h ^= h >> 15;
    h *= 2246822519u;
    h ^= h >> 13;
    return vec3(float(h & 255u), float((h >> 8) & 255u), float((h >> 16) & 255u)) / 255.0 * 0.75 + 0.25;
}

// One surface fragment: albedo = texture x vertex colour (alpha-tested by the caller), the interpolated normal, world
// position, material id, the Depth view's range, gl_FrontFacing (two-sided normals as the scene shading).
vec3 ouDebugSurface(int view, vec4 albedo, vec3 normal, vec3 world, uint id, float depthRange, bool front) {
    float len = length(normal);
    vec3 n = len > 1e-6 ? (front ? 1.0 : -1.0) * normal / len : vec3(0.0);
    if (view == 1) return albedo.rgb;                                       // Albedo
    if (view == 2) return ouDebugMaterialColour(id) * 0.5 + 0.5;            // Wireframe: bright lines on black
    if (view == 8) return ouDebugMaterialColour(id);                        // MaterialIds
    if (view == 3) return n * 0.5 + 0.5;                                    // WorldNormals
    if (view == 4) return vec3(clamp(distance(world, ouShadow.eye.xyz) / depthRange, 0.0, 1.0)); // Depth
    if (view == 5) return vec3(ouAo());                                     // AmbientOcclusion
    if (view == 6) {                                                        // LightingOnly: the scene shading's light
        float ndl = max(dot(n, ouShadow.sun.xyz), 0.0);
        return vec3(len > 1e-6 ? 0.45 * ouAo() + 0.55 * ndl * ouSunVisibility(world, n, ndl > 0.0, false) : 1.0);
    }
    if (view == 9) return vec3(1.0 / 8.0, 1.0 / 16.0, 1.0 / 32.0);         // Overdraw: added per fragment
    return albedo.rgb;
}

// ShadowAtlas: the sun shadow map (3 cascades side by side) at uv, its stored depth quantised to 32 steps through the
// comparison sampler (near = dark); black while the frame has no map.
vec3 ouDebugShadowAtlas(vec2 uv) {
    if (ouShadow.sun.w == 0.0) return vec3(0.0);
    float s = 0.0;
    for (int i = 0; i < 32; ++i) s += texture(ouShadowMap, vec3(uv, (float(i) + 0.5) / 32.0));
    return vec3(s / 32.0);
}
