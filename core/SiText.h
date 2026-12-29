#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace msm {

// Text of DVB service information (EN 300 468, annex A) as UTF-8. Control codes for
// emphasis are removed, line breaks become spaces.
std::string decodeDvbText(const uint8_t *data, size_t size);

void appendUtf8(std::string &out, uint32_t codePoint);

} // namespace msm
