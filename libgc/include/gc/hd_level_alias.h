#pragma once
#include <mutex>
#include <string>
#include <unordered_map>

namespace gc::custom {
// A map transfer can finish while the renderer is still drawing the lobby.
// Publish only validated catalogue identities. Never derive paths from aliases.
class HdLevelAliases {
    std::mutex mutex_;
    std::unordered_map<std::string,std::string> bases_;
    static std::string normalize(std::string name) {
        for (auto& c:name) if (c>='A' && c<='Z') c+=32;
        return name;
    }
public:
    template<class Catalog> void reset(const Catalog& catalog) {
        std::lock_guard lock(mutex_);
        bases_.clear();
        for (const auto& entry:catalog.levels)
            bases_[normalize(entry.alias)]=normalize(entry.base_level);
    }
    void add(const std::string& alias, const std::string& base) {
        std::lock_guard lock(mutex_);
        bases_[normalize(alias)]=normalize(base);
    }
    std::string resolve(const std::string& name) {
        std::lock_guard lock(mutex_);
        const auto it=bases_.find(normalize(name));
        return it==bases_.end()?name:it->second;
    }
};
inline HdLevelAliases hd_level_aliases;
} // namespace gc::custom
