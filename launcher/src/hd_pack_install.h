#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>

namespace hd_pack {

std::string manifest_url();

using ByteProgress = std::function<bool(uint64_t, uint64_t)>;
using Fetch = std::function<bool(const std::string&, const std::string&,
                                 const ByteProgress&, std::string&)>;
using Progress = std::function<bool(const std::string&, double)>;

// Fetches the manifest and its sibling ZIPs. A complete edition is committed
// under pack_root and can then be selected by the launcher.
bool install(const std::string& manifest_url, const std::filesystem::path& pack_root,
             const Fetch& fetch, const Progress& progress, std::filesystem::path& edition,
             std::string& error);

} // namespace hd_pack
