#pragma once
#include <filesystem>
#include <stdexcept>
#include <string>
#include <utility>

namespace handoff {
namespace fs = std::filesystem;

// Write-once publication: all files land in a ".incomplete" directory and the
// bundle only becomes visible under its final name after an atomic rename.
class Staging {
public:
    explicit Staging(fs::path final_path) : destination_(std::move(final_path)), path_(destination_) {
        if (destination_.filename().empty() || destination_.filename() == "." ||
            destination_.filename() == "..") {
            throw std::runtime_error("output must name a new directory");
        }
        if (fs::symlink_status(destination_).type() != fs::file_type::not_found) {
            throw std::runtime_error("output already exists: " + destination_.string());
        }
        path_ += ".incomplete";
        if (!fs::create_directory(path_)) {
            throw std::runtime_error("another publication is pending: " + path_.string());
        }
    }

    Staging(const Staging&) = delete;
    Staging& operator=(const Staging&) = delete;
    ~Staging() {
        if (!published_) {
            std::error_code ignored;
            fs::remove_all(path_, ignored);
        }
    }

    const fs::path& path() const { return path_; }

    void commit() {
        if (fs::symlink_status(destination_).type() != fs::file_type::not_found) {
            throw std::runtime_error("output already exists: " + destination_.string());
        }
        fs::rename(path_, destination_);
        published_ = true;
    }
private:
    fs::path destination_, path_;
    bool published_{};
};

}
