#pragma once

#include "image_record.hpp"

#include <stop_token>

namespace imageinfo {

// The default Loader: reads header metadata from an open, verified regular file.
// Never throws. Unknown formats and corrupt headers -> NotImage; allocation
// failure, unexpected errors or a request cancelled before the read began ->
// CancelledOrTransient.
[[nodiscard]] LoadResult readImageRecord(int fd, std::stop_token stop) noexcept;

} // namespace imageinfo
