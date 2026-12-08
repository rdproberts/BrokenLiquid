#pragma once

// One entry of a ZIP archive, for Explorer's thumbnails (ThumbnailProvider.cpp). The handler runs
// in Explorer's processes, so it has nothing but Windows and the C++ library: no Qt, no zlib.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>
#include <vector>

namespace bl::shell {

// Reads `size` bytes at `offset` of the archive into `into`; false when they are not there.
using ReadAt = std::function<bool(std::uint64_t offset, void* into, std::size_t size)>;

// The entry called `name` of the archive of `archiveSize` bytes, unpacked; nothing when it is not
// there, is larger than `limit` bytes unpacked, or is damaged. Stored and deflated entries only.
std::optional<std::vector<std::uint8_t>> readZipEntry(std::uint64_t archiveSize, const ReadAt& read, std::string_view name,
                                                      std::size_t limit);

// Unpacks raw deflate data (RFC 1951) into `out`; false when it is damaged or comes to more than
// `limit` bytes.
bool inflate(const std::uint8_t* data, std::size_t size, std::vector<std::uint8_t>& out, std::size_t limit);

std::uint32_t crc32(const std::uint8_t* data, std::size_t size);

} // namespace bl::shell
