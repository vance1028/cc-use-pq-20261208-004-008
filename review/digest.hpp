#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace handoff {

// FIPS 180-4 SHA-256 used to fingerprint amendment submissions so that a
// repeated report can be looked up while a reused identifier with new content
// is rejected.
class Sha256 {
public:
    Sha256() { reset(); }
    void reset();
    void update(const unsigned char* data, std::size_t length);
    void update(std::string_view text);
    std::string hex_digest();

private:
    void compress(const unsigned char block[64]);
    std::uint32_t state_[8]{};
    std::uint64_t length_{};
    unsigned char buffer_[64]{};
    std::size_t buffered_{};
};

std::string sha256_text(std::string_view text);
std::string sha256_file(const std::filesystem::path& path);

}
