#pragma once

namespace ssne::gx {
inline constexpr char kFxaaBody[] =
    "float luma(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }\n"
    "void main() {\n"
    "  vec2 u_rcp = 1.0 / vec2(textureSize(u_src, 0));\n"
    "  vec2 uv = gl_FragCoord.xy * u_rcp;\n"
    "  vec3 nw = texture(u_src, uv + vec2(-1.0, -1.0) * u_rcp).rgb, ne = texture(u_src, uv + vec2(1.0, -1.0) * u_rcp).rgb;\n"
    "  vec3 sw = texture(u_src, uv + vec2(-1.0, 1.0) * u_rcp).rgb, se = texture(u_src, uv + vec2(1.0, 1.0) * u_rcp).rgb;\n"
    "  vec3 m = texture(u_src, uv).rgb;\n"
    "  float lnw = luma(nw), lne = luma(ne), lsw = luma(sw), lse = luma(se), lm = luma(m);\n"
    "  float lmin = min(lm, min(min(lnw, lne), min(lsw, lse))), lmax = max(lm, max(max(lnw, lne), max(lsw, lse)));\n"
    "  if (lmax - lmin < max(0.0312, lmax * 0.125)) { o = vec4(m, 1.0); return; }  // no edge: keep the pixel\n"
    "  vec2 dir = vec2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));\n"
    "  float reduce = max((lnw + lne + lsw + lse) * (0.25 / 8.0), 1.0 / 128.0);\n"
    "  float rcpmin = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);\n"
    "  dir = clamp(dir * rcpmin, vec2(-8.0), vec2(8.0)) * u_rcp;\n"
    "  vec3 a = 0.5 * (texture(u_src, uv + dir * (1.0 / 3.0 - 0.5)).rgb + texture(u_src, uv + dir * (2.0 / 3.0 - 0.5)).rgb);\n"
    "  vec3 b = a * 0.5 + 0.25 * (texture(u_src, uv - dir * 0.5).rgb + texture(u_src, uv + dir * 0.5).rgb);\n"
    "  float lb = luma(b);\n"
    "  o = vec4((lb < lmin || lb > lmax) ? a : b, 1.0);\n"
    "}\n";
}
