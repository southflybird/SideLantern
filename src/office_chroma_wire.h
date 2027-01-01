/**
 * @file src/office_chroma_wire.h
 * @brief Bounded Windows HEVC suffix SEI for incremental desktop chroma updates.
 */
#pragma once

#include <algorithm>
#include <array>
#include <compressapi.h>
#include <cstdint>
#include <cstring>
#include <vector>
#include <windows.h>

namespace office::chroma {
  using bytes = std::vector<std::uint8_t>;  ///< Annex B access unit or compact scratch buffer.
  constexpr unsigned max_tiles = 64;  ///< Largest decompressed batch.
  constexpr unsigned max_dirty = 128;  ///< Larger changes discard the complete overlay.
  constexpr unsigned max_bytes = 8192;  ///< Hard cap including emulation prevention.
  constexpr std::array<std::uint8_t, 16> uuid {0x9d, 0x92, 0x57, 0x71, 0x37, 0x94, 0x4d, 0x32, 0xbf, 0x66, 0x87, 0xd8, 0x32, 0x13, 0x33, 0x01};  ///< Versioned user_data_unregistered identifier.
  constexpr std::array<std::uint8_t, 6> prefix {0, 0, 1, 80, 1, 5};  ///< Suffix SEI NAL and payload type.

  /** @brief One complete 16x16 tile, left to right. Windows endpoints use little endian. */
  struct tile {
    unsigned id;  ///< Row-major tile number in visible coordinates.
    unsigned uv[256];  ///< U and V in bits 0..9 and 10..19, bit 31 indicates validity.
  };

  static_assert(sizeof(tile) == 1028);

  /** @brief Updates are applied only alongside their decoded picture. */
  struct update {
    bool clear = false;  ///< Discard the entire overlay.
    std::vector<unsigned> dirty;  ///< Remove these old tiles before drawing.
    std::vector<tile> patches;  ///< Replace these tiles with new source chroma.
  };

  /** @brief Generate a standards-compliant suffix, escaping embedded Annex B start codes. */
  inline bytes encode(const update &change) {
    if (change.dirty.size() > max_dirty || change.patches.size() > max_tiles) {
      return {};
    }
    bytes body(uuid.begin(), uuid.end());
    body.push_back(change.clear);
    body.push_back(static_cast<uint8_t>(change.dirty.size()));
    body.push_back(static_cast<uint8_t>(change.patches.size()));
    for (auto id : change.dirty) {
      for (int shift = 0; shift < 32; shift += 8) {
        body.push_back(static_cast<uint8_t>(id >> shift));
      }
    }
    if (!change.patches.empty()) {
      COMPRESSOR_HANDLE handle {};
      if (!CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &handle)) {
        return {};
      }
      const auto offset = body.size();
      body.resize(max_bytes);
      SIZE_T used = 0;
      const bool ok = Compress(handle, const_cast<tile *>(change.patches.data()), change.patches.size() * sizeof(tile), body.data() + offset, body.size() - offset, &used);
      CloseCompressor(handle);
      if (!ok) {
        return {};
      }
      body.resize(offset + used);
    }
    bytes result(prefix.begin(), prefix.end());
    result.insert(result.end(), body.size() / 255, 255);
    result.push_back(static_cast<uint8_t>(body.size() % 255));
    unsigned zeros = 0;
    for (auto byte : body) {
      if (zeros == 2 && byte <= 3) {
        result.push_back(3);
        zeros = 0;
      }
      result.push_back(byte);
      zeros = byte ? 0 : zeros + 1;
    }
    result.push_back(0x80);
    return result.size() <= max_bytes ? result : bytes {};
  }

  /** @brief Check every count before allocating or calling the Windows decompressor. */
  inline bool unpack(bytes &body, update &out) {
    if (body.size() < 19 || body[16] > 1 || body[17] > max_dirty || body[18] > max_tiles) {
      return false;
    }
    size_t pos = 19 + 4u * body[17];
    if (pos > body.size()) {
      return false;
    }
    out.clear = body[16] != 0;
    out.dirty.resize(body[17]);
    if (!out.dirty.empty()) {
      std::memcpy(out.dirty.data(), body.data() + 19, pos - 19);
    }
    if (!body[18]) {
      return body.size() == pos;
    }
    DECOMPRESSOR_HANDLE handle {};
    if (pos == body.size() || !CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &handle)) {
      return false;
    }
    out.patches.resize(body[18]);
    const size_t expected = out.patches.size() * sizeof(tile);
    SIZE_T actual = 0;
    const bool ok = Decompress(handle, body.data() + pos, body.size() - pos, out.patches.data(), expected, &actual);
    CloseDecompressor(handle);
    return ok && actual == expected;
  }

  /** @brief Strip only our final SEI, allowing Moonlight FEC zero padding. Ignore foreign metadata. */
  inline update extract(const uint8_t *data, size_t &length) {
    size_t end = length;
    while (end && !data[end - 1]) {
      --end;
    }
    if (!end || data[end - 1] != 0x80) {
      return {};
    }
    const auto start = std::find_end(data + (end > max_bytes ? end - max_bytes : 0), data + end, prefix.begin(), prefix.end());
    if (start == data + end) {
      return {};
    }
    auto p = start + prefix.size();
    size_t size = 0;
    while (p < data + end && *p == 255) {
      size += *p++;
    }
    if (static_cast<size_t>(data + end - p) < 2 + uuid.size() || !std::equal(uuid.begin(), uuid.end(), p + 1)) {
      return {};
    }
    length = static_cast<size_t>(start - data);
    size += *p++;
    bytes body;
    unsigned zeros = 0;
    for (; p < data + end - 1; ++p) {
      if (zeros == 2 && *p == 3) {
        zeros = 0;
        continue;
      }
      body.push_back(*p);
      zeros = *p ? 0 : zeros + 1;
    }
    update out;
    if (body.size() != size || !unpack(body, out)) {
      return {true, {}, {}};
    }
    return out;
  }
}  // namespace office::chroma
