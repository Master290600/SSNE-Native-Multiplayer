#include "hd_pack_install.h"

#include "gc/hd_model_patches.h"
#include "gc/native_path.h"
#include "gc/sha256.h"
#include "gc/zip.h"
#include "launcher_json.h"
#include "platform.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>
#include <regex>
#include <stdexcept>
#include <unordered_set>
#include <vector>

namespace hd_pack {
namespace {
namespace fs = std::filesystem;

constexpr auto kManifest = "SSNE-HD-PAL-manifest.json";
constexpr uint64_t kMib = 1024 * 1024;
constexpr uint64_t kManifestLimit = 64 * 1024;
constexpr uint64_t kPartLimit = 1024 * kMib;
const std::regex kPartName(R"(SSNE-HD-PAL-[0-9]{4}\.zip)");
const std::regex kChecksum("[0-9a-f]{64}");
const std::regex kVersion("[A-Za-z0-9][A-Za-z0-9._-]{0,47}");
const std::regex kTexture(R"(gx1_[1-9][0-9]{0,3}x[1-9][0-9]{0,3}_[a-f0-9]{16}\.tga)");
const std::regex kLevel(R"(levels/[A-Za-z0-9_-]{1,80}\.txt)");
const std::regex kWindowsDevice(R"(levels/(con|prn|aux|nul|com[0-9]|lpt[0-9])\.txt)");

struct Part {
    std::string name;
    std::string checksum;
    uint64_t packed;
    uint64_t unpacked;
    uint64_t files;
};

struct Manifest {
    uint64_t textures;
    uint64_t levels;
    std::vector<Part> parts;
};

void require(bool valid, const std::string& error) {
    if (!valid) throw std::runtime_error(error);
}

std::string utf8(const fs::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

std::string read_manifest(const fs::path& path) {
    const auto size = fs::file_size(path);
    require(size > 0 && size <= kManifestLimit, "Invalid HD manifest size.");
    std::string text(static_cast<size_t>(size), '\0');
    std::ifstream input(path, std::ios::binary);
    require(bool(input.read(text.data(), text.size())), "Cannot read the HD manifest.");
    return text;
}

std::string string_field(const launcher::JSONValue& item, const char* key) {
    const auto* field = item.find(key);
    require(field && field->string(), std::string("Invalid HD manifest field: ") + key);
    return *field->string();
}

uint64_t number_field(const launcher::JSONValue& item, const char* key, uint64_t ceiling) {
    const auto* field = item.find(key);
    int64_t value = 0;
    require(field && field->integer(value) && value > 0 && uint64_t(value) <= ceiling,
            std::string("Invalid HD manifest field: ") + key);
    return uint64_t(value);
}

Manifest parse_manifest(const std::string& text) {
    launcher::JSONValue json;
    std::string error;
    if (!launcher::parse_json(text, json, error))
        throw std::runtime_error("Invalid HD manifest: " + error);
    number_field(json, "schema", 1);
    require(string_field(json, "disc") == "G3BP9G", "HD edition is for a different game revision.");
    require(std::regex_match(string_field(json, "version"), kVersion), "Invalid HD edition version.");
    Manifest manifest{number_field(json, "textures", 65536), number_field(json, "levels", 4096), {}};
    const auto* parts = json.find("parts");
    require(parts && parts->array() && !parts->array()->empty() && parts->array()->size() <= 128,
            "Invalid HD manifest part list.");
    std::unordered_set<std::string> names;
    for (const auto& item : *parts->array()) {
        Part part{string_field(item, "name"), string_field(item, "sha256"),
                  number_field(item, "packedBytes", kPartLimit + kMib),
                  number_field(item, "unpackedBytes", kPartLimit), number_field(item, "files", 65536)};
        require(std::regex_match(part.name, kPartName) && names.insert(part.name).second &&
                std::regex_match(part.checksum, kChecksum), "Invalid HD part name or checksum.");
        manifest.parts.push_back(std::move(part));
    }
    return manifest;
}

struct Staging {
    Staging(const fs::path& root) {
        const auto seed = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int attempt = 0; attempt < 64; ++attempt) {
            const auto candidate = root / (".incoming-" + std::to_string(seed) + "-" + std::to_string(attempt));
            if (fs::create_directory(candidate)) {
                path = candidate;
                return;
            }
        }
        throw std::runtime_error("Cannot create an HD staging directory.");
    }
    ~Staging() {
        std::error_code ec;
        const auto verified = fs::canonical(path, ec);
        if (!ec && gc::native_path(verified) == path) fs::remove_all(path, ec);
    }
    fs::path path;
};

struct Inventory {
    std::unordered_set<std::string> names;
    std::unordered_set<std::string> textures;
    std::vector<std::string> tables;
    std::vector<const gc::hd_models::Patch*> model_patches;
    uint64_t levels = 0;
};

void check_archive(const fs::path& path, const Part& part, Inventory& inventory) {
    std::vector<gc::zip::Entry> entries;
    std::string error;
    if (!gc::zip::list(utf8(path), entries, error)) throw std::runtime_error(error);
    require(entries.size() == part.files, "Unexpected number of files in " + part.name);
    uint64_t bytes = 0;
    for (const auto& entry : entries) {
        const bool texture = std::regex_match(entry.name, kTexture);
        std::string normalized = entry.name;
        std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                       [](unsigned char ch) { return char(std::tolower(ch)); });
        const bool level = std::regex_match(entry.name, kLevel) &&
                           !std::regex_match(normalized, kWindowsDevice);
        const bool table = entry.name == "fusion-materials.txt" || entry.name == "rocket-ammo.txt";
        const auto* model = gc::hd_models::find(entry.name, entry.size);
        const auto file_limit = texture ? 64 * kMib + 274 : model ? model->patch_size : kMib;
        require((texture || level || table || model) &&
                inventory.names.insert(normalized).second
                && entry.size > 0 && entry.size <= file_limit && entry.size <= part.unpacked - bytes
                && entry.compressed <= std::min(part.packed, file_limit + 65536),
                "Unexpected file in " + part.name);
        bytes += entry.size;
        if (texture) inventory.textures.insert(entry.name);
        else if (model) inventory.model_patches.push_back(model);
        else inventory.tables.push_back(entry.name);
        if (level) ++inventory.levels;
    }
    require(bytes == part.unpacked, "Unexpected unpacked size for " + part.name);
}

void check_tables(const fs::path& directory, const Inventory& inventory) {
    for (const auto* model : inventory.model_patches) {
        require(gc::sha256_file(utf8(gc::native_path(directory / model->member))) == model->patch_sha,
                std::string("Unexpected HD model patch: ") + model->member);
    }
    for (const auto& table : inventory.tables) {
        std::ifstream input(gc::native_path(directory / table));
        std::unordered_set<std::string> unique;
        const bool level = table.starts_with("levels/");
        const unsigned columns = level ? 1 : table == "fusion-materials.txt" ? 2 : 3;
        unsigned count = 0;
        for (std::string name; input >> name; ++count) {
            require(inventory.textures.contains(name) && (!level || unique.insert(name).second),
                    "Invalid texture reference in " + table);
        }
        require(input.eof() && count > 0 && count % columns == 0, "Invalid HD table " + table);
    }
}

bool same_edition(const fs::path& directory, const std::string& manifest) {
    std::error_code ec;
    const auto marker = directory / kManifest;
    if (fs::is_symlink(directory, ec) || !fs::is_regular_file(marker, ec) ||
        fs::file_size(marker, ec) != manifest.size()) return false;
    return read_manifest(marker) == manifest;
}
} // namespace

std::string manifest_url() {
    const auto override_url = platform::environment_utf8("SSNE_HD_PACK_MANIFEST_URL");
    if (!override_url.empty()) return override_url;
    return "https://github.com/" SSNE_UPDATE_REPOSITORY "/releases/download/" SSNE_HD_PACK_TAG "/SSNE-HD-PAL-manifest.json";
}

bool install(const std::string& manifest_url, const fs::path& pack_root, const Fetch& fetch,
             const Progress& progress, fs::path& edition, std::string& error) {
    try {
        require(manifest_url.ends_with(std::string("/") + kManifest), "Invalid HD download URL.");
        const auto url_root = manifest_url.substr(0, manifest_url.size() - std::string(kManifest).size());
        const auto native_pack_root = gc::native_path(pack_root);
        fs::create_directories(native_pack_root);
        const auto root = fs::canonical(native_pack_root);
        const Staging staging(gc::native_path(root));
        const auto incoming = staging.path / "edition";
        fs::create_directory(incoming);
        const auto manifest_path = staging.path / kManifest;

        auto report = [&](const std::string& step, double fraction) {
            return !progress || progress(step, fraction);
        };
        auto fetch_file = [&](const std::string& url, const fs::path& destination, const ByteProgress& callback) {
            std::string detail;
            if (!fetch(url, utf8(destination), callback, detail))
                throw std::runtime_error(detail.empty() ? "HD download failed." : detail);
        };
        fetch_file(manifest_url, manifest_path, [&](uint64_t received, uint64_t total) {
            return received <= kManifestLimit && total <= kManifestLimit && report("Reading HD pack manifest", 0);
        });
        const auto raw = read_manifest(manifest_path);
        const auto manifest = parse_manifest(raw);
        gc::Sha256 digest;
        digest.update(raw.data(), raw.size());
        const auto logical_destination = root / gc::Sha256::hex(digest.finish()).substr(0, 32);
        const auto destination = gc::native_path(logical_destination);
        if (same_edition(destination, raw)) {
            edition = logical_destination;
            error.clear();
            return true;
        }

        uint64_t work = 0;
        for (const auto& part : manifest.parts) work += part.packed + part.unpacked;
        uint64_t completed = 0;
        Inventory inventory;
        for (const auto& part : manifest.parts) {
            const auto zip = staging.path / part.name;
            fetch_file(url_root + part.name, zip, [&](uint64_t received, uint64_t total) {
                return received <= part.packed && (total == 0 || total == part.packed) &&
                       report("Downloading " + part.name, double(completed + received) / double(work));
            });
            require(fs::file_size(zip) == part.packed && gc::sha256_file(utf8(zip)) == part.checksum,
                    "HD download checksum or size differs for " + part.name);
            completed += part.packed;
            check_archive(zip, part, inventory);
            std::string detail;
            if (!gc::zip::extract(utf8(zip), utf8(incoming), [](const std::string& name) {
                        // Extended Windows paths require native separators, including within a ZIP entry.
                        return utf8(fs::u8path(name).make_preferred());
                    },
                    [&](uint64_t bytes, uint64_t) {
                        return report("Installing " + part.name, double(completed + bytes) / double(work));
                    }, detail))
                throw std::runtime_error(detail.empty() ? "HD extraction failed." : detail);
            completed += part.unpacked;
            fs::remove(zip);
        }
        require(inventory.textures.size() == manifest.textures && inventory.levels == manifest.levels,
                "The installed HD file inventory differs from the manifest.");
        check_tables(incoming, inventory);
        fs::copy_file(manifest_path, incoming / kManifest);
        require(report("HD pack ready", 1), "HD installation cancelled.");
        std::error_code commit_error;
        fs::rename(incoming, destination, commit_error);
        if (commit_error && !same_edition(destination, raw))
            throw std::runtime_error("Cannot finalize the HD installation: " + commit_error.message());
        edition = logical_destination;
        error.clear();
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}
} // namespace hd_pack
