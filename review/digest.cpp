#include "review/digest.hpp"

#include <array>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace handoff {
namespace {

constexpr std::array<std::uint32_t, 64> k = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
    0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
    0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
    0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
    0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};

std::uint32_t rotr(std::uint32_t value, unsigned shift) {
    return (value >> shift) | (value << (32 - shift));
}

}

void Sha256::reset() {
    static constexpr std::uint32_t initial[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
        0xa54ff53au, 0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    std::memcpy(state_, initial, sizeof(initial));
    length_ = 0;
    buffered_ = 0;
}

void Sha256::compress(const unsigned char block[64]) {
    std::uint32_t word[64];
    for (std::size_t i = 0; i < 16; ++i) {
        word[i] = (static_cast<std::uint32_t>(block[i * 4]) << 24) |
                  (static_cast<std::uint32_t>(block[i * 4 + 1]) << 16) |
                  (static_cast<std::uint32_t>(block[i * 4 + 2]) << 8) |
                  static_cast<std::uint32_t>(block[i * 4 + 3]);
    }
    for (std::size_t i = 16; i < 64; ++i) {
        const auto s0 = rotr(word[i - 15], 7) ^ rotr(word[i - 15], 18) ^ (word[i - 15] >> 3);
        const auto s1 = rotr(word[i - 2], 17) ^ rotr(word[i - 2], 19) ^ (word[i - 2] >> 10);
        word[i] = word[i - 16] + s0 + word[i - 7] + s1;
    }
    std::uint32_t work[8];
    std::memcpy(work, state_, sizeof(work));
    for (std::size_t i = 0; i < 64; ++i) {
        const auto big_s1 = rotr(work[4], 6) ^ rotr(work[4], 11) ^ rotr(work[4], 25);
        const auto choice = (work[4] & work[5]) ^ (~work[4] & work[6]);
        const auto temp1 = work[7] + big_s1 + choice + k[i] + word[i];
        const auto big_s0 = rotr(work[0], 2) ^ rotr(work[0], 13) ^ rotr(work[0], 22);
        const auto majority = (work[0] & work[1]) ^ (work[0] & work[2]) ^ (work[1] & work[2]);
        const auto temp2 = big_s0 + majority;
        work[7] = work[6];
        work[6] = work[5];
        work[5] = work[4];
        work[4] = work[3] + temp1;
        work[3] = work[2];
        work[2] = work[1];
        work[1] = work[0];
        work[0] = temp1 + temp2;
    }
    for (std::size_t i = 0; i < 8; ++i) {
        state_[i] += work[i];
    }
}

void Sha256::update(const unsigned char* data, std::size_t length) {
    length_ += length;
    while (length > 0) {
        const auto take = std::min(length, sizeof(buffer_) - buffered_);
        std::memcpy(buffer_ + buffered_, data, take);
        buffered_ += take;
        data += take;
        length -= take;
        if (buffered_ == sizeof(buffer_)) {
            compress(buffer_);
            buffered_ = 0;
        }
    }
}

void Sha256::update(std::string_view text) {
    update(reinterpret_cast<const unsigned char*>(text.data()), text.size());
}

std::string Sha256::hex_digest() {
    static constexpr unsigned char one = 0x80;
    static constexpr unsigned char zeros[64] = {};
    const auto bit_length = length_ * 8;
    update(&one, 1);
    // Pad with zeros until the block holds exactly 56 buffered bytes, at
    // which point the final 8-byte length completes the 64-byte block.
    std::size_t padding = buffered_ <= 56 ? 56 - buffered_ : 120 - buffered_;
    while (padding > 0) {
        const auto take = std::min(padding, sizeof(zeros));
        update(zeros, take);
        padding -= take;
    }
    unsigned char size_bytes[8];
    for (int i = 0; i < 8; ++i) {
        size_bytes[i] = static_cast<unsigned char>(bit_length >> (56 - 8 * i));
    }
    update(size_bytes, 8);
    static constexpr char digits[] = "0123456789abcdef";
    std::string result(64, '0');
    for (std::size_t word = 0; word < 8; ++word) {
        for (int nibble = 0; nibble < 8; ++nibble) {
            const auto shift = 28 - 4 * nibble;
            result[word * 8 + nibble] = digits[(state_[word] >> shift) & 0xf];
        }
    }
    return result;
}

std::string sha256_text(std::string_view text) {
    Sha256 hash;
    hash.update(text);
    return hash.hex_digest();
}

std::string sha256_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        throw std::runtime_error("cannot open digest input: " + path.string());
    }
    Sha256 hash;
    std::array<char, 4096> chunk{};
    while (in) {
        in.read(chunk.data(), chunk.size());
        hash.update(reinterpret_cast<const unsigned char*>(chunk.data()),
                    static_cast<std::size_t>(in.gcount()));
    }
    if (in.bad()) {
        throw std::runtime_error("cannot read digest input: " + path.string());
    }
    return hash.hex_digest();
}

}
