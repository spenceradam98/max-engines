// MaxDesk core — minimal ZIP writer (STORED) and reader (STORED + DEFLATE), no ZIP64/encryption.
// Used for .maxkit bundles and MAX Tracker bank packages.
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace maxdesk {

uint32_t crc32(const uint8_t* data, size_t n, uint32_t crc = 0);
/// Raw DEFLATE decoder (enough to read packages written by MAX Tracker / desktop zip tools).
std::vector<uint8_t> inflateRaw(const uint8_t* data, size_t n, size_t expectedSize = 0);

class ZipWriter {
public:
    void add(const std::string& name, const std::vector<uint8_t>& bytes);
    void add(const std::string& name, const std::string& text);
    void addDirectory(const std::string& name);  // "audio/" style entry (mirrors the tracker's packages)
    std::vector<uint8_t> finish();  // returns the complete archive
    bool has(const std::string& name) const { return names_.count(name) != 0; }

private:
    struct Entry { std::string name; uint32_t crc, size, offset; };
    std::vector<uint8_t> out_;
    std::vector<Entry> entries_;
    std::map<std::string, int> names_;
};

class ZipReader {
public:
    explicit ZipReader(std::vector<uint8_t> archive);
    std::vector<std::string> names() const;
    bool has(const std::string& name) const { return index_.count(name) != 0; }
    std::vector<uint8_t> read(const std::string& name) const;  // CRC-verified

private:
    struct Entry { uint32_t crc = 0, size = 0, csize = 0, localOffset = 0; uint16_t method = 0; };
    std::vector<uint8_t> data_;
    std::map<std::string, Entry> index_;
};

}  // namespace maxdesk
