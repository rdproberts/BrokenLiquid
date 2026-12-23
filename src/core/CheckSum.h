#pragma once

#include <cstddef>
#include <cstdint>

namespace bl {

// The check sum ZIP archives keep of each of their entries (CRC-32 as in zlib).
std::uint32_t crc32(const void* data, std::size_t size);

} // namespace bl
