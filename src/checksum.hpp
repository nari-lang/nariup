#pragma once

#include <array>
#include <cstdint>
#include <string>

class Sha256 {
  public:
    Sha256();
    void update(const void *data, size_t len);
    std::array<uint8_t, 32> finish();
    std::string finishHex();

  private:
    void transform(const uint8_t block[64]);
    uint32_t state_[8];
    uint64_t bitlen_ = 0;
    uint8_t buffer_[64];
    size_t bufferLen_ = 0;
};

bool sha256File(const std::string &path, std::string &hexOut, std::string &error);
bool isHex64(const std::string &s);
// Look up `asset` in SHASUMS256.txt content.
bool parseShasums256(const std::string &content, const std::string &asset, std::string &hexOut, std::string &error);
// Read a "<hex>  <name>" .sha256 file.
bool parseSha256File(const std::string &content, std::string &hexOut, std::string &error);
