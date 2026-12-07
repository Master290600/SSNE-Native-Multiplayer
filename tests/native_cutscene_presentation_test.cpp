#include "coop/native_cutscene_presentation.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <vector>

namespace {
using port::coop::NativeCutsceneKey;
using Camera = port::coop::NativeCutscenePresentation;
constexpr NativeCutsceneKey first{2, 4, 1953};

void require(bool valid, const char* message) {
    if (!valid) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

Camera::Camera pose(float x, float yaw=0, float fov=67) {
    return {std::cos(yaw), 0, std::sin(yaw), x, 0, 1, 0, 2,
            -std::sin(yaw), 0, std::cos(yaw), 3, fov, 0};
}

void verify_basis(const Camera::Camera& matrix) {
    for (unsigned a = 0; a < 3; ++a) {
        for (unsigned b = 0; b < 3; ++b) {
            double product = 0;
            for (unsigned j = 0; j < 3; ++j) product += matrix[a*4+j] * matrix[b*4+j];
            require(std::abs(product - (a == b ? 1 : 0)) < .00001, "Interpolation skewed the native view");
        }
    }
}

void high_latency_and_bursts() {
    struct Capture { double time, received; Camera::Camera camera; };
    std::vector<Capture> trace;
    constexpr double normal_latency=.19;
    double previous_receive=0;
    for (int i=0;i<180;++i) {
        const auto host=i/60.;
        // Constant 380 ms RTT plus two bursts of ordered delayed snapshots.
        const auto burst = (i >= 32 && i < 38) || (i >= 101 && i < 108) ? .092 : 0.;
        const auto received=std::max(previous_receive+.0003,host+normal_latency+burst);
        trace.push_back({host,received,pose(float(3*host),float(.50*host))});
        previous_receive=received;
    }
    Camera player;
    unsigned next=0, smooth_steps=0;
    float previous_camera=0,previous_raw=0, smoother_maximum=0, raw_maximum=0;
    for (int frame=0;frame<4*120;++frame) {
        const auto now=frame/120.;
        while (next<trace.size() && trace[next].received<=now) {
            const auto& capture=trace[next++];
            player.push(first,capture.time,capture.received,capture.camera);
        }
        const auto view=player.sample(first,now);
        if (!next) {
            require(!view,"Camera appeared before the first host sample");
            continue;
        }
        require(bool(view),"Camera vanished between usable samples");
        const auto raw=trace[next-1].camera[3];
        const auto x=view->camera[3];
        require(x>=previous_camera && x<=raw,"Camera rewound or extrapolated during an ordered burst");
        if (view->interpolated) {
            require(x<raw,"An interpolated pose must precede the newest sample");
            verify_basis(view->camera);
            ++smooth_steps;
        }
        smoother_maximum=std::max(smoother_maximum,x-previous_camera);
        raw_maximum=std::max(raw_maximum,raw-previous_raw);
        previous_camera=x;
        previous_raw=raw;
    }
    require(smooth_steps>150,"The 120 Hz client did not fill enough gaps between 60 Hz samples");
    require(smoother_maximum<raw_maximum*.65f,"The network burst still caused an unbuffered camera step");
    require(player.sample(first,20.)->camera == trace.back().camera, "A stale stream drifted off the final host pose");
    std::cout << "380 ms RTT + ordered bursts: " << smooth_steps << " interpolated renders, max position step "
              << raw_maximum << " -> " << smoother_maximum << '\n';
}

void cut_and_identity_boundaries() {
    Camera player;
    player.push(first,1.,2.,pose(0));
    const auto hard_cut=pose(112,1.8f,42);
    player.push(first,1.02,2.02,hard_cut);
    for (int frame=0;frame<24;++frame) {
        const auto view=player.sample(first,2.+frame/120.);
        require(view && !view->interpolated && (view->camera==pose(0) || view->camera==hard_cut),
                "A hard camera cut interpolated through the world");
    }
    require(player.sample(first,2.8)->camera==hard_cut,"The hard cut never reached the authorized pose");
    player.push(first,1.02,2.9,pose(31));
    player.push(first,1.01,2.9,pose(34));
    require(player.sample(first,3.)->camera==hard_cut,"A repeated or stale motion sample replaced the current camera");

    constexpr NativeCutsceneKey another_vote{2,5,1953},another_reference{2,5,72},another_level{3,5,72};
    for (auto key : {another_vote,another_reference,another_level}) {
        require(!player.sample(key,3.),"A different presentation borrowed the prior camera");
        const auto exact=pose(float(key.reference),.5f);
        player.push(key,1.,3.,exact);
        require(player.sample(key,3.)->camera==exact,"A different presentation did not bind its first pose exactly");
    }
    player.reset();
    require(!player.sample(another_level,4.),"A skipped/ended presentation kept a camera alive");
}

void invalid_and_gapped_samples() {
    Camera player;
    auto invalid=pose(7);
    invalid[3]=std::numeric_limits<float>::quiet_NaN();
    player.push(first,1.,3.,invalid);
    require(!player.sample(first,3.),"An invalid camera initialized the playout clock");
    player.push(first,1.,3.,pose(0));
    player.push(first,1.7,3.8,pose(1));
    for (int frame=0;frame<30;++frame) {
        const auto view=player.sample(first,3.7+frame/120.);
        require(view && !view->interpolated && (view->camera==pose(0) || view->camera==pose(1)),
                "A prolonged missing section invented camera movement");
    }
    require(player.sample(first,4.7)->camera==pose(1),"Client did not recover from a long receive gap");
}
} // namespace

int main() {
    high_latency_and_bursts();
    cut_and_identity_boundaries();
    invalid_and_gapped_samples();
}
