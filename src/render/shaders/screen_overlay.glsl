// Screen filter material quads (render::ScreenOverlay; 0x546340 FX_DrawFilterSecondEffect -> 0x53EF30 FX_DrawFilterQuad_guess), shared by GL and
// Vulkan. tru.exe draws a full-screen quad (vertices 0x8A3730: screen (0,0) has uv (0,1)) with the material's own programs over a copy of
// the frame; these are its three pixel programs as the install's filter materials use them (fx_cinematics libs 289 / 14 / 11):
//   0 Texture   (ps 289): oC0 = texture(uv) x (1, 1, 1, c98)
//   1 ScanLines (ps 14):  line = texture(uv x c100.xy).x [the time term divides by c101.w = 0: the line value itself], fringe = the copy's
//                         R / G / B read at s + c101.y / s + c101.x / s + c100.w; oC0 = lerp(copy(s), fringe, line x c101.z) + c100.z x line
//   2 Grade     (ps 11):  n = normal(uv), d = (n.x, n.y x n.w) x 2 - 1 scaled by texture(uv).a; s' = s + d x c101.z; c = the copy's R / G / B
//                         at s' + c101.xy / s' + c100.xy / s' + c100.zw; c += 2 c101.w (0.5 - |c - 0.5|) (2 v.rgb - 0.5);
//                         a = 2 texture.a v.a; oC0 = (lerp(c, 2 v.rgb, a c102.x), a)
// s = the pixel's screen uv, (0, 0) top left as D3D's vPos x ScreenExtents; MaterialOpacity c98 = 1 [I]. Blended SRCALPHA / INVSRCALPHA
// (material blend 4) with the D3D9 output clamp. The backend defines before including:
//   vec3 ouOverlayCopy(vec2 s)     the frame copy at top-left screen uv s
//   vec4 ouOverlayTexture(vec2 uv) the material's colour texture (D3D uv)
//   vec4 ouOverlayNormal(vec2 uv)  its normal map
vec4 ouScreenOverlay(int kind, vec2 s, vec4 v, vec4 c100, vec4 c101, vec4 c102) {
    vec2 uv = vec2(s.x, 1.0 - s.y);
    if (kind == 0) return clamp(ouOverlayTexture(uv), 0.0, 1.0);
    if (kind == 1) {
        float line = ouOverlayTexture(uv * c100.xy).x;
        vec3 fringe = vec3(ouOverlayCopy(s + c101.yy).r, ouOverlayCopy(s + c101.xx).g, ouOverlayCopy(s + c100.ww).b);
        return vec4(clamp(mix(ouOverlayCopy(s), fringe, line * c101.z) + c100.z * line, 0.0, 1.0), 1.0);
    }
    vec4 n = ouOverlayNormal(uv);
    vec4 t = ouOverlayTexture(uv);
    vec2 d = (vec2(n.x, n.y * n.w) * 2.0 - 1.0) * t.a;
    vec2 p = s + d * c101.z;
    vec3 c = vec3(ouOverlayCopy(p + c101.xy).r, ouOverlayCopy(p + c100.xy).g, ouOverlayCopy(p + c100.zw).b);
    c += 2.0 * c101.w * (0.5 - abs(c - 0.5)) * (2.0 * v.rgb - 0.5);
    float a = 2.0 * t.a * v.a;
    return clamp(vec4(mix(c, 2.0 * v.rgb, a * c102.x), a), 0.0, 1.0);
}
