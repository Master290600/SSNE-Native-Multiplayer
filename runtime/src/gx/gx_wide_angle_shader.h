#pragma once

namespace ssne::gx {

inline constexpr char kWideAngleFS[]=R"GLSL(#version 330 core
uniform sampler2D u_color, u_depth;
uniform vec4 u_rect;   // destination origin (pixels), viewport size
uniform vec2 u_angle;  // tan(half horizontal field), Panini distance
out vec4 o;
void main() {
    vec2 ndc=2.0*(gl_FragCoord.xy-u_rect.xy)/u_rect.zw-1.0;
    float t=u_angle.x, d=u_angle.y;
    float edge=1.0+d*sqrt(1.0+t*t);
    float b=ndc.x/edge;
    float q=b*t;
    float x=b*(1.0+d*sqrt(1.0+q*q*(1.0-d*d)))/(1.0-q*q*d*d);
    float slope=x*t;
    float y=ndc.y*(1.0+d*sqrt(1.0+slope*slope))/edge;
    vec2 uv=0.5*(vec2(x,y)+1.0);
    o=texture(u_color,uv);
    gl_FragDepth=texture(u_depth,uv).r;
}
)GLSL";

} // namespace ssne::gx
