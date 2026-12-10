#include "recomplauncher.h"
#include "campaign_grenades.h"

#include "game_builder.h"
#include "config.h"
#include "updater.h"
#include "hd_pack_install.h"
#include "launcher_json.h"
#include "platform.h"
#include "gc/custom_levels.h"
#include "gc/disc.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string_view>
#include <thread>

namespace launcher {
namespace {
namespace fs = std::filesystem;

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

void progress(double fraction, const std::string& message) {
    std::printf("progress %.3f %s\n", fraction, message.c_str());
    std::fflush(stdout);
}

int failure(const std::string& message) {
    std::fprintf(stderr, "%s\n", message.c_str());
    return 1;
}

int wrong_input(const char* id, const std::string& message) {
    std::printf("wrong-input %s %s\n", id, message.c_str());
    return 1;
}

struct Layout {
    fs::path install, user, disc, receipt, pending_disc;
};

struct PrepareOptions {
    std::string game, ps2;
    bool download_toolchain = false;
    bool download_hd = false;
};

bool extracted(const Layout& paths) {
    for (const char* file : {"sys/boot.bin", "sys/main.dol", "sys/fst.bin", "files/Data.ssg", "files/FrontEnd.ssg"})
        if (!fs::is_regular_file(paths.disc / file)) return false;
    return true;
}

bool select_target(const Layout& paths, const BuildKit& base, BuildKit& selected, bool ps2, std::string& error) {
    // The portable Windows and Linux source releases can ship the standard kit.
    // The public Windows multiplayer package adds the PAL-specific sidecar.
    if (!fs::exists(paths.install / "build-kit/multiplayer/launcher-kit.json")) {
        selected = base;
        return true;
    }
    return select_build_target(base, utf8(paths.install), utf8(paths.disc), selected, error, ps2);
}

bool compiler_available(const BuildKit& kit, bool allow_download, std::string& error) {
    if (kit.compiler_present()) return true;
    if (kit.toolchain_url.empty()) {
        error = "Install the C++ compiler required by this release's build kit before setup.";
        return false;
    }
    if (allow_download) return true;
    error = "Enable the compiler download in Easy Setup to build the game.";
    return false;
}

bool write_marker(const fs::path& marker, const std::string& value) {
    auto pending = marker;
    pending += ".tmp";
    std::ofstream out(pending, std::ios::trunc);
    out << value << '\n';
    out.close();
    if (!out) return false;
    fs::rename(pending, marker);
    return true;
}

int finish_setup(const Layout& paths, bool ps2, bool download_hd, const char* message) {
    campaign_grenades::install(paths.disc, paths.install);
    if (!write_marker(paths.receipt, ps2 ? "ps2" : "gamecube")) return failure("Could not save setup completion.");
    if (download_hd) {
        fs::path edition;
        std::string error;
        if (!hd_pack::install(hd_pack::manifest_url(), paths.install / "TexturePacks/HD-Remaster",
                              platform::download, [](const std::string& step, double fraction) {
                                  progress(.80 + .19 * fraction, step);
                                  return true;
                              }, edition, error))
            return failure("The base game is ready. Could not install optional HD content: " + error);
        const auto marker = paths.user / "hd-edition";
        if (!write_marker(marker, utf8(edition.filename()))) return failure("Could not record the installed HD edition.");
    }
    progress(1, message);
    return 0;
}

#ifdef _WIN32
std::string ps2_iso_digest(const Layout& paths) {
    std::ifstream input(paths.install / "Extras/PS2/checksums.json", std::ios::binary);
    const std::string contents{std::istreambuf_iterator<char>(input), {}};
    JSONValue manifest;
    std::string error;
    if (!input.is_open() || !parse_json(contents, manifest, error)) return {};
    const auto* entry = manifest.find("ps2_iso_sha256");
    const auto* value = entry ? entry->string() : nullptr;
    return value ? *value : std::string{};
}
#endif

int prepare(const Layout& paths, const BuildKit& base, const PrepareOptions& options) {
    std::string error;
    const auto project = utf8(paths.install), disc_data = utf8(paths.disc);
    const bool ps2 = !options.ps2.empty();
    if (ps2) {
#ifdef _WIN32
        const auto expected = ps2_iso_digest(paths);
        if (expected.empty()) return failure("This release is missing the PS2 import inventory.");
        progress(0, "Verifying the optional PS2 disc");
        if (runtime_file_sha256(fs::u8path(options.ps2), error) != expected)
            return wrong_input("dlc1", "Choose the supported European PS2 ISO (SLES-52450).");
#else
        return wrong_input("dlc1", "PS2 add-ons require the Windows build. You can skip this optional input.");
#endif
    }

    std::unique_ptr<gc::Disc> disc;
    if (!options.game.empty()) {
        progress(.05, "Checking the GameCube disc");
        disc = gc::Disc::open(options.game, error);
        if (!disc) return wrong_input("game", error);
        if (disc->header().game_id != "G3BP9G" || disc->header().version != 0)
            return wrong_input("game", "Choose the European GameCube disc (G3BP9G, revision 0).");
        const auto dol = disc->read_dol();
        if (dol.empty()) return wrong_input("game", "The disc's game program cannot be read.");
#ifdef _WIN32
        if (fs::exists(paths.install / "build-kit/multiplayer/launcher-kit.json")) {
            RuntimeKit native;
            if (!load_runtime_kit(project, disc_data, native, error, false, ps2)) return failure(error);
            if (runtime_text_sha256(std::string(dol.begin(), dol.end())) != native.dol_sha256)
                return wrong_input("game", "The disc's game program differs from the supported European release.");
        }
#endif
    }

    // The launcher stops the entire process tree on cancel. An incomplete
    // extraction never becomes game_data, and the next setup can replace it.
    fs::remove_all(paths.pending_disc);
    BuildKit selected;
    if (extracted(paths)) {
        std::ifstream boot(paths.disc / "sys/boot.bin", std::ios::binary);
        char header[8]{};
        if (!boot.read(header, sizeof(header)) || std::string_view(header, 6) != "G3BP9G" || header[7] != 0)
            return failure("The installed data is from another disc. Use a clean folder for the European GameCube release.");
        if (!select_target(paths, base, selected, ps2, error)) return failure(error);
        if (ps2 && selected.target != BuildTarget::NativeMultiplayer)
            return failure("PS2 add-ons need the Windows European multiplayer build kit.");
        if (game_build_ready(selected, selected.play_exe(project), error)) {
            return finish_setup(paths, ps2, options.download_hd, options.download_hd ? "HD content ready" : "Already built");
        }
    } else {
        if (!disc) return wrong_input("game", "Choose your GameCube disc to extract the game files.");
        if (fs::exists(paths.disc))
            return failure("The existing game_data directory is incomplete. Use a clean installation folder.");
    }
    if (!extracted(paths)) {
        if (!compiler_available(base, options.download_toolchain, error)) return failure(error);
        fs::remove(paths.receipt);
        progress(.10, "Extracting the GameCube disc");
        if (!disc->extract(utf8(paths.pending_disc), error, [](uint64_t done, uint64_t total) {
                progress(.10 + .30 * (total ? double(done) / double(total) : 0), "Extracting the GameCube disc");
                return true;
            }))
            return failure(error);
        fs::rename(paths.pending_disc, paths.disc);
        if (!select_target(paths, base, selected, ps2, error)) return failure(error);
    }
    if (ps2 && selected.target != BuildTarget::NativeMultiplayer)
        return failure("PS2 add-ons need the Windows European multiplayer build kit.");
    if (!compiler_available(selected, options.download_toolchain, error)) return failure(error);
    fs::remove(paths.receipt);
    selected.runtime.ps2_iso_path = options.ps2;
    std::atomic<bool> cancel{false};
    GameBuilder builder;
    double previous = .40;
    const auto output = selected.output_exe(project);
    if (!builder.build(selected, disc_data, output, [&](const std::string& step, double fraction) {
            previous = std::max(previous, .40 + (options.download_hd ? .39 : .59) * fraction);
            progress(previous, step);
        }, cancel, error))
        return failure(error);
    if (!game_build_ready(selected, selected.play_exe(project), error)) return failure(error);
    return finish_setup(paths, ps2, options.download_hd, "Ready to play");
}

int play(const Layout& paths, const BuildKit& base) {
    std::ifstream receipt(paths.receipt);
    std::string installed, error;
    if (!(receipt >> installed) || (installed != "gamecube" && installed != "ps2") || !extracted(paths))
        return failure("Run Easy Setup in RecompLauncher before playing.");

    const auto project = utf8(paths.install), disc_data = utf8(paths.disc);
    BuildKit selected;
    if (!select_target(paths, base, selected, installed == "ps2", error))
        return failure(error);
    const auto exe = selected.play_exe(project);
    if (!game_build_ready(selected, exe, error)) return failure(error + ". Run Easy Setup again.");

    campaign_grenades::install(paths.disc, paths.install);
    std::vector<std::string> args{exe, "--data", disc_data, "--user-dir", utf8(paths.user)};
    std::ifstream hd_marker(paths.user / "hd-edition");
    std::string edition;
    if (hd_marker >> edition && edition.size() == 32 &&
        edition.find_first_not_of("0123456789abcdef") == std::string::npos &&
        fs::is_regular_file(paths.install / "TexturePacks/HD-Remaster" / edition / "SSNE-HD-PAL-manifest.json"))
        args.insert(args.end(), {"--hd-remaster", edition});
    if (platform::environment_utf8("RECOMPLAUNCHER_MODE") == "bigpicture") args.push_back("--fullscreen");
    if (selected.target == BuildTarget::NativeMultiplayer) {
        args.insert(args.end(), {"--custom-downloads", utf8(paths.user / "DownloadedCustomLevels")});
        const auto catalog = gc::custom::scan(paths.install / "CustomLevels");
        if (!catalog.levels.empty()) {
            const auto cache = gc::custom::prepared_cache_path(paths.user / "cache", paths.disc, catalog);
            const auto prepared = gc::custom::prepare_data(paths.disc, catalog, cache);
            args[2] = utf8(prepared.data_dir);
            args.insert(args.end(), {"--custom-levels", utf8(prepared.catalog_file)});
        }
    }

    LauncherConfig config;
    config.load(utf8(paths.install / "launcher.ini"));
    const bool check_menu_update = config.check_updates && !std::getenv("SSNE_NO_UPDATE_CHECK");
    if (check_menu_update) updater::append_menu_arguments(args, project, config.skip_version);

    const auto logs = paths.user / "logs";
    fs::create_directories(logs);
    const auto log = logs / "game-output.log";
    const auto previous = logs / "game-output.previous.log";
    if (fs::exists(log)) {
        fs::remove(previous);
        fs::rename(log, previous);
    }
    const auto cwd = selected.working_directory(project);
    auto* process = platform::spawn(args, cwd, utf8(log), error, platform::ProcessPriority::Normal);
    if (!process) return failure(error);
    if (check_menu_update) {
        // A release-feed outage must never hold up Play or the user's exit.
        // The worker has no references to this process's game or profile state.
        std::thread([project] {
            std::string error;
            updater::Release release;
            updater::check_cached(project, release, error);
        }).detach();
    }
    // Keep RecompLauncher's process alive until game saves have been written.
    int status = 0;
    while (!platform::poll(process, status)) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    platform::release(process);
    return status;
}
} // namespace

bool recomplauncher_managed() {
    return platform::environment_utf8("RECOMPLAUNCHER") == "1";
}

std::optional<int> recomplauncher_command(int argc, char** argv) {
    if (argc < 2) return {};
    const std::string_view command = argv[1];
    if (command != "--prepare" && command != "--play") return {};
    try {
        PrepareOptions options;
        for (int i = 2; i < argc; ++i) {
            const std::string_view arg = argv[i];
            if (command == "--prepare" && arg.starts_with("--game=")) options.game = arg.substr(7);
            else if (command == "--prepare" && arg.starts_with("--ps2-iso=")) options.ps2 = arg.substr(10);
            else if (command == "--prepare" && arg == "--download-toolchain") options.download_toolchain = true;
            else if (command == "--prepare" && arg == "--download-hd") options.download_hd = true;
            else return failure("Unknown launcher option: " + std::string(arg));
        }
        const auto install = fs::u8path(platform::exe_dir());
        const auto data = platform::environment_utf8("RECOMPLAUNCHER_DATA");
        const auto user = data.empty() ? install / "recompdata" : fs::absolute(fs::u8path(data));
        const Layout paths{install, user, install / "game_data", user / "prepare.done",
                           install / ".recomplauncher-extract"};
        fs::create_directories(user);
        const platform::ExclusiveFileLock lock(install / ".recomplauncher.lock");
        if (!lock) return failure("Setup or play is already running, or the installation folder is not writable.");
        BuildKit base;
        std::string error;
        if (!load_build_kit(utf8(install / "build-kit"), base, error)) return failure(error);
        return command == "--prepare" ? prepare(paths, base, options) : play(paths, base);
    } catch (const std::exception& error) {
        return failure(error.what());
    }
}
} // namespace launcher
