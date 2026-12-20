#pragma once

namespace imageinfo {

// Initialises process-global exiv2 state exactly once (thread-safe): the XMP
// toolkit with a mutex-backed lock callback, a muted exiv2 log, and BMFF on
// exiv2 0.27. Torn down (XmpParser::terminate) at process exit. Safe to call
// from any thread, any number of times. Does not expose exiv2 headers.
void ensureExiv2Runtime() noexcept;

} // namespace imageinfo
