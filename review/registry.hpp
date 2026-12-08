#pragma once
#include "review/amendment.hpp"

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace handoff {

struct RegistryEntry {
    std::string id;
    std::string fingerprint;
    std::string bundle;
    Time received_at{};
    std::int64_t logged_at{};
};

struct CachedSubmission {
    RegistryEntry entry;
    // True when the submitted bytes hash to the same content that was filed
    // before; false means the identifier was reused with different content.
    bool identical{};
};

// Wall-clock microseconds stamped when a new submission is filed.
std::int64_t review_log_time();

// Persistent index of amendment identifiers. It is an offline, single-writer
// bookkeeping file, so the registry deliberately keeps no file lock.
class ReviewRegistry {
public:
    // Loads registry.csv inside the directory, creating an empty index when
    // the directory or file does not exist yet.
    static ReviewRegistry open(const std::filesystem::path& directory);

    std::optional<RegistryEntry> find(const std::string& id) const;
    // Returns the earlier entry for an exact repeat, or reports a reused
    // identifier whose content changed. Unknown identifiers get nullopt.
    std::optional<CachedSubmission> check(const std::string& id,
                                          const std::string& fingerprint) const;
    void record(const RegistryEntry& entry);
    void flush();
    const std::filesystem::path& file_path() const noexcept { return path_; }

private:
    explicit ReviewRegistry(std::filesystem::path path) : path_(std::move(path)) {}
    std::filesystem::path path_;
    std::map<std::string, RegistryEntry> entries_;
    bool loaded_{};
};

}
