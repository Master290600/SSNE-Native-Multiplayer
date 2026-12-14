#pragma once
#include "gx_gpu_frame.h"
#include <cstdint>

namespace ssne::gx {
// Geometry only. No guest pointers, transformed vertices, matrices, textures
// or state snapshots survive a draw. The key is the full (primitive, count)
// sequence, including strip/fan boundaries. Index bytes are read afresh.
struct MeshPlan {
    static constexpr unsigned max_parts=96, max_vertices=512;
    struct Part {
        uint16_t first, count, index;
        uint8_t prim;
        bool snap;
    };
    Part part[max_parts];
    uint32_t indices[max_vertices*3];
    unsigned parts=0, vertices=0, elements=0;
};
void prepare_mesh_indices(MeshPlan& mesh);
bool gpu_draw_mesh(MeshPlan& mesh,int vat,const uint8_t* data);
void gpu_record_mesh(const MeshPlan& mesh,const GpuVcfg& vc,const GpuXf& xf,uint64_t version);
}
