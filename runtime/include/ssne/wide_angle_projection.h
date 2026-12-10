#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace ssne {
// Panini projected into the existing horizontal edge rays. Coordinates are
// viewport-relative NDC: (0,0) is the same forward ray used by the crosshair.
struct WideAngleProjection {
    float tan_half_horizontal=0;
    float distance=0;

    static WideAngleProjection make(float tan_half_horizontal,float strength) {
        if(!(tan_half_horizontal>0.f && tan_half_horizontal<20.f && strength>0.f))
            return {};
        const float edge=std::hypot(1.f,tan_half_horizontal);
        const float max_distance=edge>1.4f?std::min(.35f,.4f/(edge-1.4f)):.35f;
        return {tan_half_horizontal,max_distance*std::min(1.f,strength)};
    }

    std::array<float,2> forward(float x,float y) const {
        if(distance==0.f)return {x,y};
        const float scale=(1.f+distance*std::hypot(1.f,tan_half_horizontal))/
                          (1.f+distance*std::hypot(1.f,tan_half_horizontal*x));
        return {x*scale,y*scale};
    }

    std::array<float,2> inverse(float x,float y) const {
        if(distance==0.f)return {x,y};
        const float edge=1.f+distance*std::hypot(1.f,tan_half_horizontal);
        const float b=x/edge;
        const float t=b*tan_half_horizontal;
        const float source_x=b*(1.f+distance*std::sqrt(1.f+t*t*(1.f-distance*distance)))/
                             (1.f-t*t*distance*distance);
        return {source_x,y*(1.f+distance*std::hypot(1.f,source_x*tan_half_horizontal))/edge};
    }
};
}
