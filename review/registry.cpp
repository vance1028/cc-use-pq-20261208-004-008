#include "review/registry.hpp"

#include <chrono>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace handoff {
namespace {

std::vector<std::string> split(const std::string& row, char delimiter) {
    std::vector<std::string> fields;
    std::string field;
    for (const char ch : row) {
        if (ch == delimiter) {
            fields.push_back(field);
            field.clear();
        } else if (ch != '\r') {
            field.push_back(ch);
        }
    }
    fields.push_back(field);
    return fields;
}

}

std::int64_t review_log_time() {
    using Clock = std::chrono::system_clock;
    return std::chrono::duration_cast<std::chrono::microseconds>(
               Clock::now().time_since_epoch())
        .count();
}

ReviewRegistry ReviewRegistry::open(const std::filesystem::path& directory) {
    ReviewRegistry registry(directory / "registry.csv");
    std::error_code state;
    if (std::filesystem::create_directories(directory, state)) {
        registry.loaded_ = true;
        return registry;
    }
    if (state) {
        throw std::runtime_error("cannot open review registry directory: " + directory.string());
    }
    std::ifstream in(registry.path_, std::ios::binary);
    if (!in) {
        registry.loaded_ = true;
        return registry;
    }
    std::string row;
    if (!std::getline(in, row) ||
        row != "amendment,fingerprint,bundle,received_us,logged_us") {
        throw std::runtime_error("review registry header is unrecognised: " +
                                 registry.path_.string());
    }
    while (std::getline(in, row)) {
        if (!row.empty() && row.back() == '\r') {
            row.pop_back();
        }
        if (row.empty()) {
            continue;
        }
        const auto fields = split(row, ',');
        if (fields.size() != 5) {
            throw std::runtime_error("malformed review registry row");
        }
        RegistryEntry entry;
        try {
            entry.id = fields[0];
            entry.fingerprint = fields[1];
            entry.bundle = fields[2];
            entry.received_at = std::stoll(fields[3]);
            entry.logged_at = std::stoll(fields[4]);
        } catch (const std::exception& error) {
            throw std::runtime_error(std::string("malformed review registry row: ") +
                                     error.what());
        }
        if (!registry.entries_.emplace(entry.id, entry).second) {
            throw std::runtime_error("review registry lists an identifier twice: " + entry.id);
        }
    }
    if (in.bad()) {
        throw std::runtime_error("cannot read review registry: " + registry.path_.string());
    }
    registry.loaded_ = true;
    return registry;
}

std::optional<RegistryEntry> ReviewRegistry::find(const std::string& id) const {
    const auto it = entries_.find(id);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::optional<CachedSubmission> ReviewRegistry::check(const std::string& id,
                                                      const std::string& fingerprint) const {
    const auto it = entries_.find(id);
    if (it == entries_.end()) {
        return std::nullopt;
    }
    return CachedSubmission{it->second, it->second.fingerprint == fingerprint};
}

void ReviewRegistry::record(const RegistryEntry& entry) {
    if (!loaded_) {
        throw std::logic_error("review registry was not opened");
    }
    if (!entries_.emplace(entry.id, entry).second) {
        throw std::runtime_error("amendment identifier already registered: " + entry.id);
    }
}void ReviewRegistry::flush() {
    std::ofstream out(path_, std::ios::binary | std::ios::trunc);
    if (!out) {
        throw std::runtime_error("cannot write review registry: " + path_.string());
    }
    out << "amendment,fingerprint,bundle,received_us,logged_us\n";
    for (const auto& [id, entry] : entries_) {
        out << entry.id << ',' << entry.fingerprint << ',' << entry.bundle << ','
            << entry.received_at << ',' << entry.logged_at << '\n';
    }
    if (!out) {
        throw std::runtime_error("cannot write review registry: " + path_.string());
    }
}

}
