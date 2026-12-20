#include "exiv2_compat.hpp"
#include "exiv2_runtime.hpp"

#include <cmath>
#include <cstdlib>
#include <mutex>

namespace imageinfo {
namespace exiv2compat {

namespace {

bool isIntegerType(Exiv2::TypeId type) {
    switch (type) {
    case Exiv2::unsignedByte:
    case Exiv2::unsignedShort:
    case Exiv2::unsignedLong:
    case Exiv2::signedByte:
    case Exiv2::signedShort:
    case Exiv2::signedLong:
        return true;
    default:
        return false;
    }
}

std::int64_t toInt64(const Exiv2::Value &value, std::size_t n) {
#if EXIV2_TEST_VERSION(0, 28, 0)
    return value.toInt64(n);
#else
    return static_cast<std::int64_t>(value.toLong(static_cast<long>(n)));
#endif
}

template <typename Rational>
std::optional<double> rationalComponent(const Exiv2::Value &value, std::size_t n) {
    const auto *typed = dynamic_cast<const Exiv2::ValueType<Rational> *>(&value);
    if (typed == nullptr || n >= typed->value_.size()) {
        return std::nullopt;
    }
    const auto &[numerator, denominator] = typed->value_[n];
    if (denominator == 0) {
        return std::nullopt;
    }
    const double result = static_cast<double>(numerator) / static_cast<double>(denominator);
    return std::isfinite(result) ? std::optional(result) : std::nullopt;
}

} // namespace

std::optional<double> numberAt(const Exiv2::Exifdatum &datum, std::size_t n) {
    if (static_cast<std::size_t>(datum.count()) <= n) {
        return std::nullopt;
    }
    const Exiv2::Value &value = datum.value();
    switch (value.typeId()) {
    case Exiv2::unsignedRational:
        return rationalComponent<Exiv2::URational>(value, n);
    case Exiv2::signedRational:
        return rationalComponent<Exiv2::Rational>(value, n);
    default:
        break;
    }
    if (isIntegerType(value.typeId())) {
        return static_cast<double>(toInt64(value, n));
    }
    return std::nullopt;
}

std::optional<std::int64_t> intAt(const Exiv2::Exifdatum &datum, std::size_t n) {
    if (static_cast<std::size_t>(datum.count()) <= n) {
        return std::nullopt;
    }
    const Exiv2::Value &value = datum.value();
    if (!isIntegerType(value.typeId())) {
        return std::nullopt;
    }
    return toInt64(value, n);
}

} // namespace exiv2compat

namespace {

// Matches Exiv2::XmpParser::XmpLockFct (0.27 typedef / 0.28 using).
void xmpLock(void *data, bool lock) {
    auto *mutex = static_cast<std::mutex *>(data);
    if (mutex == nullptr) {
        return;
    }
    if (lock) {
        mutex->lock();
    } else {
        mutex->unlock();
    }
}

class Exiv2Runtime {
  public:
    Exiv2Runtime() {
        const char *debug = std::getenv("IMAGEINFO_DEBUG");
        const bool verbose = debug != nullptr && debug[0] == '1';
        // exiv2's default log handler writes to stderr; stdout stays wire-only.
        Exiv2::LogMsg::setLevel(verbose ? Exiv2::LogMsg::warn : Exiv2::LogMsg::mute);
        Exiv2::XmpParser::initialize(&xmpLock, &xmpMutex_);
#if !EXIV2_TEST_VERSION(0, 28, 0) && defined(EXV_ENABLE_BMFF)
        Exiv2::enableBMFF(true); // 0.27 only: deprecated (and on by default) in 0.28
#endif
    }
    ~Exiv2Runtime() { Exiv2::XmpParser::terminate(); }
    Exiv2Runtime(const Exiv2Runtime &) = delete;
    Exiv2Runtime &operator=(const Exiv2Runtime &) = delete;
    Exiv2Runtime(Exiv2Runtime &&) = delete;
    Exiv2Runtime &operator=(Exiv2Runtime &&) = delete;

  private:
    std::mutex xmpMutex_; // outlives initialize(); destroyed after terminate()
};

} // namespace

void ensureExiv2Runtime() noexcept {
    static Exiv2Runtime runtime; // magic static: thread-safe exactly-once init
    static_cast<void>(runtime);
}

} // namespace imageinfo
