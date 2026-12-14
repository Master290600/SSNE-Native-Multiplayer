#include "../runtime/src/gx/gx_gpu_frame.h"
#include "../runtime/src/gx/vulkan_gx_replay.h"
#include "../runtime/src/gx/vulkan_gx_shaders.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string_view>

using namespace ssne::gx;

namespace {
void require(bool condition, const char* explanation) {
    if (!condition) throw std::runtime_error(explanation);
}
GpuCmd rectangle(GpuCmd::Type type, int x, int y, int w, int h) {
    GpuCmd c{};
    c.type = type;
    c.x = x; c.y = y; c.w = w; c.h = h;
    return c;
}
void export_shaders(const GpuFrame& frame, const std::filesystem::path& directory) {
    std::set<std::pair<std::string, std::string>> sources;
    std::filesystem::create_directories(directory);
    for (const auto& command : frame.cmds) {
        if (command.type != GpuCmd::DRAW) continue;
        require(command.ntex <= 8 && command.state < frame.states.size(), "Invalid recorded GX shader configuration");
        const auto& state = frame.states[command.state];
        require(state.cfg.stages >= 0 && state.cfg.stages <= 16 && state.cfg.nind <= 4 && state.vcfg.ntg <= 8,
                "Invalid recorded GX shader state");
        auto shaders = vulkan::draw_shaders(state, command.ntex, command.zsnap);
        const auto [it, added] = sources.emplace(std::move(shaders.vertex), std::move(shaders.fragment));
        if (!added) continue;
        const auto name = directory / ("gx-" + std::to_string(sources.size()));
        std::ofstream vertex(name.string() + ".vert"), fragment(name.string() + ".frag");
        require(bool(vertex << it->first) && bool(fragment << it->second), "Cannot export the recorded GX shaders");
    }
    const auto copy = vulkan::copy_reinterpret_shaders();
    std::ofstream vertex(directory / "copy-format.vert"), fragment(directory / "copy-format.frag");
    require(bool(vertex << copy.vertex) && bool(fragment << copy.fragment), "Cannot export the GX copy shaders");
    std::ofstream wide_angle(directory / "wide-angle.frag");
    require(bool(wide_angle << vulkan::wide_angle_fragment_shader()), "Cannot export the wide-angle shader");
    std::ofstream fxaa(directory / "fxaa.frag");
    require(bool(fxaa << vulkan::fxaa_fragment_shader()), "Cannot export the FXAA shader");
    printf("Exported %zu unique Vulkan vertex and TEV shader pairs and the copy shaders\n", sources.size());
}

void test(vulkan::Replay& replay) {
    auto first = rectangle(GpuCmd::CLEAR, 0, 0, EFB_W, EFB_H);
    first.cu = first.au = first.zu = true;
    first.color = 0x60332211;
    first.z = 0xFFFFFF;
    auto clear = rectangle(GpuCmd::CLEAR, 20, 32, 3, 5);
    clear.cu = clear.au = true;
    clear.color = 0xA0998877;
    auto copy = rectangle(GpuCmd::COPY_TEX, 19, 30, 5, 9);
    copy.copy_fmt_known = true;
    copy.copy_fmt = 6;
    copy.copy_id = 17;
    copy.out_w = copy.w;
    copy.out_h = copy.h;
    const auto xfb = rectangle(GpuCmd::COPY_XFB, 19, 30, 5, 9);
    GpuFrame frame;
    frame.cmds = {first, clear, copy, first, xfb};
    replay.execute(frame);

    int w = 0, h = 0;
    const auto texture = replay.read_copy(copy.copy_id, w, h);
    require(w == 5 && h == 9, "Texture copy has incorrect dimensions");
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const auto expected = x >= 1 && x < 4 && y >= 2 && y < 7 ? clear.color : first.color;
            require(texture[y * w + x] == expected, "Texture copy did not preserve the EFB state at copy time");
        }
    const auto display = replay.read_display(w, h);
    require(w == 5 && h == 9 && display.size() == texture.size(), "Display copy has incorrect dimensions");
    require(std::all_of(display.begin(), display.end(), [first](uint32_t pixel) {
        return pixel == (first.color | 0xFF000000u);
    }), "The display copy did not run after the second clear");
    puts("GX clear, cropped RGBA8 texture copy, and display copy ordering passed");
}
}

int main(int argc, char** argv) {
    try {
        bool validation = false;
        std::string_view aa = "off";
        const char* frame_path = nullptr;
        const char* shader_directory = nullptr;
        const char* spirv = nullptr;
        const char* output = nullptr;
        for (int i = 1; i < argc; ++i) {
            if (std::string_view(argv[i]) == "--validation") validation = true;
            else if (std::string_view(argv[i]) == "--aa" && i + 1 < argc) aa = argv[++i];
            else if (std::string_view(argv[i]) == "--shaders" && i + 1 < argc) shader_directory = argv[++i];
            else if (std::string_view(argv[i]) == "--spirv" && i + 1 < argc) spirv = argv[++i];
            else if (std::string_view(argv[i]) == "--output" && i + 1 < argc) output = argv[++i];
            else if (!frame_path) frame_path = argv[i];
            else throw std::runtime_error("usage: vulkan_gx_replay [--validation] [--aa off|fxaa|msaa2|msaa4|msaa8|ssaa] [--shaders directory | --spirv directory --output display.ppm] [captured GX frame]");
        }
        vulkan::Replay replay(validation);
        printf("Native Vulkan GPU: %s\n", replay.gpu_name().c_str());
        unsigned samples = 1;
        if (aa == "msaa2") samples = 2;
        else if (aa == "msaa4") samples = 4;
        else if (aa == "msaa8") samples = 8;
        else if (aa != "off" && aa != "fxaa" && aa != "ssaa")
            throw std::runtime_error("Unknown anti-aliasing setting");
        if (!frame_path && (aa == "fxaa" || aa == "ssaa"))
            throw std::runtime_error("FXAA and supersampling require a captured GX frame");
        replay.set_antialiasing(samples, aa == "fxaa");
        if (aa == "ssaa") replay.set_scale(2, 0, true);
        if (!frame_path) {
            test(replay);
            return 0;
        }
        std::string error;
        const auto frame = gpu_load_captured_frame(frame_path, error);
        if (!frame) throw std::runtime_error(error);
        std::array<size_t, 5> types{};
        for (const auto& command : frame->cmds) ++types.at(command.type);
        printf("Captured GX commands: %zu draws, %zu clears, %zu texture copies, %zu display copies, %zu wide-angle commands\n",
               types[0], types[1], types[2], types[3], types[4]);
        if (shader_directory) export_shaders(*frame, shader_directory);
        else {
            replay.execute(*frame, spirv ? std::filesystem::path(spirv) : std::filesystem::path{});
            if (output) {
                int w = 0, h = 0;
                const auto px = replay.read_display(w, h);
                require(!px.empty(), "The recorded GX frame has no display copy");
                std::ofstream file(output, std::ios::binary);
                file << "P6\n" << w << " " << h << "\n255\n";
                for (uint32_t p : px) {
                    const char rgb[] {char(p),char(p>>8),char(p>>16)};
                    file.write(rgb,sizeof(rgb));
                }
                require(bool(file), "Cannot write Vulkan replay image");
            }
        }
        return 0;
    } catch (const std::exception& error) {
        fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

