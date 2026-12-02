#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace port {
// Use the pose's draw timestamp to compensate short variations in the time
// a finished game image spends in the GPU queue. A late image goes straight
// to swap. The deadlines follow native renders, including unlimited FPS.
class VehiclePresentClock {
    std::array<uint32_t,24> costs_{};
    unsigned next_=0, count_=0;
    uint32_t last_draw_=0;
public:
    uint32_t wait_us(uint32_t draw,uint32_t ready) {
        const uint32_t draw_interval=draw-last_draw_, age=ready-draw;
        const bool fresh=last_draw_ && draw_interval>0 && draw_interval<35000;
        last_draw_=draw;
        if (!draw || !fresh || age>30000) { count_=next_=0; return 0; }
        costs_[next_]=age;
        next_=(next_+1)%costs_.size();
        count_=std::min(unsigned(costs_.size()),count_+1);
        if (count_<6 || draw_interval>16667) return 0;
        auto sorted=costs_;
        const auto quantile=sorted.begin()+((count_-1)*9/10);
        std::nth_element(sorted.begin(),quantile,sorted.begin()+count_);
        const uint32_t deadline=std::min(*quantile,16000u);
        return deadline>age?std::min(deadline-age,4500u):0;
    }
};
}
