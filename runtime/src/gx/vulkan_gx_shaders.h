#pragma once

#include <string>
#include <string_view>

#include "gx_shader_source.h"
#include "gx_fxaa_shader.h"
#include "gx_copy_shader.h"
#include "gx_wide_angle_shader.h"

namespace ssne::gx::vulkan {

struct ShaderSource {
    std::string vertex;
    std::string fragment;
};

// GX mode 0 and mode 1 produce the same varyings. Give them explicit locations
// so independently compiled stages always agree. Vulkan clip depth is [0, w].
inline std::string shader_for_vulkan(std::string_view input, bool vertex) {
    std::string result = "#version 450\n";
    std::string uniforms;
    std::string_view next = input.substr(input.find('\n') + 1);
    while (!next.empty()) {
        const auto end = next.find('\n');
        const auto line = next.substr(0, end);
        next = end == std::string_view::npos ? std::string_view{} : next.substr(end + 1);
        if (line.starts_with("uniform sampler2D ")) {
            result += "layout(set=0, binding=0) ";
            result += line;
        } else if (line.starts_with("uniform ")) {
            uniforms += "    ";
            uniforms += line.substr(8);
            uniforms += '\n';
            continue;
        } else if (line == "out vec4 v_col0, v_col1;" || line == "in vec4 v_col0, v_col1;") {
            const std::string_view qualifier = vertex ? "out" : "in";
            result += "layout(location=0) "; result += qualifier; result += " vec4 v_col0;\n";
            result += "layout(location=1) "; result += qualifier; result += " vec4 v_col1;";
        } else if (line.starts_with("out vec3 v_tex") || line.starts_with("in vec3 v_tex")) {
            const auto location = 2 + (line[line.find("v_tex") + 5] - '0');
            result += "layout(location=" + std::to_string(location) + ") ";
            result += line;
        } else {
            if (line == "void main() {" && !uniforms.empty()) {
                result += vertex ? "layout(std140, set=0, binding=8) uniform VertexState {\n"
                                 : "layout(std140, set=0, binding=9) uniform FragmentState {\n";
                result += uniforms;
                result += "};\n";
            }
            result += line;
            if (vertex && line.find("gl_Position =") != std::string_view::npos)
                result += "\n  gl_Position.z = (gl_Position.z + gl_Position.w) * 0.5;";
        }
        result += '\n';
    }
    return result;
}

inline ShaderSource draw_shaders(const GpuState& state, unsigned texture_coordinates, bool snap_depth) {
    return {shader_for_vulkan(state.vcfg.mode ? gen_vs_tl(state.vcfg) : gen_vs(int(texture_coordinates)), true),
            shader_for_vulkan(gen_fs(state.cfg, int(texture_coordinates), snap_depth), false)};
}

inline ShaderSource copy_reinterpret_shaders() {
    return {
        "#version 450\n"
        "void main() { vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);"
        " gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0); }\n",
        "#version 450\n"
        "layout(set=0, binding=0) uniform sampler2D source;\n"
        "layout(push_constant) uniform CopyFormat { ivec4 mode; };\n"
        "layout(location=0) out vec4 color;\n"
        SSNE_REINT_FUNC
        "void main() { if (mode.x == -1) color = unpackUnorm4x8(uint(mode.y));\n"
        " else color = reint(texelFetch(source, ivec2(gl_FragCoord.xy), 0), mode); }\n"
    };
}

inline std::string fxaa_fragment_shader() {
    return std::string("#version 450\nlayout(set=0,binding=0) uniform sampler2D u_src;\nlayout(location=0) out vec4 o;\n") + kFxaaBody;
}

inline std::string wide_angle_fragment_shader() {
    std::string shader = kWideAngleFS;
    const auto declarations = shader.find("void main()");
    shader.replace(0, declarations,
        "#version 450\n"
        "layout(set=0, binding=0) uniform sampler2D u_color;\n"
        "layout(set=0, binding=1) uniform sampler2D u_depth;\n"
        "layout(push_constant) uniform WideAngle { vec4 u_rect; vec2 u_angle; };\n"
        "layout(location=0) out vec4 o;\n");
    return shader;
}

} // namespace ssne::gx::vulkan

