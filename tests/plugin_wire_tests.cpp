// End-to-end: spawn the real ImageInfo.tc4lplugin executable and speak the SDK 2
// wire to it over pipes, exactly as tc4linux does.

#include "image_properties_provider.hpp"
#include "test_support.hpp"

#include <tc4/pluginsdk/payloads.hpp>
#include <tc4/pluginsdk/wire.hpp>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cerrno>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>

#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ; // NOLINT(readability-redundant-declaration)

using namespace tc4::pluginsdk;
using Catch::Approx;
namespace fs = std::filesystem;

namespace {

fs::path bundleDir() { return fs::path(TC4_IMAGEINFO_BUNDLE_DIR); }

class PluginProcess {
  public:
    PluginProcess() {
        static_cast<void>(std::signal(SIGPIPE, SIG_IGN));
        if (::pipe2(toChild_, O_CLOEXEC) != 0 || ::pipe2(fromChild_, O_CLOEXEC) != 0) {
            throw std::runtime_error("pipe2 failed");
        }
        posix_spawn_file_actions_t actions{};
        ::posix_spawn_file_actions_init(&actions);
        ::posix_spawn_file_actions_adddup2(&actions, toChild_[0], STDIN_FILENO);
        ::posix_spawn_file_actions_adddup2(&actions, fromChild_[1], STDOUT_FILENO);
        const std::string exe = (bundleDir() / "Contents/Linux/ImageInfo").string();
        std::string arg0 = exe;
        char *argv[] = {arg0.data(), nullptr};
        const int rc = ::posix_spawn(&pid_, exe.c_str(), &actions, nullptr, argv, environ);
        ::posix_spawn_file_actions_destroy(&actions);
        if (rc != 0) {
            throw std::runtime_error("posix_spawn failed: " + exe);
        }
        closeFd(toChild_[0]);
        closeFd(fromChild_[1]);
    }
    ~PluginProcess() {
        closeFd(toChild_[1]);
        if (pid_ > 0) {
            static_cast<void>(waitExit(std::chrono::seconds(5)));
            if (pid_ > 0) {
                ::kill(pid_, SIGKILL);
                ::waitpid(pid_, nullptr, 0);
            }
        }
        closeFd(fromChild_[0]);
    }
    PluginProcess(const PluginProcess &) = delete;
    PluginProcess &operator=(const PluginProcess &) = delete;
    PluginProcess(PluginProcess &&) = delete;
    PluginProcess &operator=(PluginProcess &&) = delete;

    void send(int id, const std::string &method, const QByteArray &payload = {}) {
        const QByteArray frame = checkedFrame(encode(Request{.id = id, .method = method, .payload = payload}));
        std::size_t done = 0;
        while (done < static_cast<std::size_t>(frame.size())) {
            const ssize_t n = ::write(toChild_[1], frame.constData() + done,
                                      static_cast<std::size_t>(frame.size()) - done);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                throw std::runtime_error("write failed");
            }
            done += static_cast<std::size_t>(n);
        }
    }

    // nullopt on timeout or EOF; throws if stdout carries something that is not a frame.
    std::optional<Response> read(std::chrono::milliseconds timeout = std::chrono::seconds(10)) {
        QByteArray header;
        if (!readExact(header, kFrameHeaderBytes, timeout)) {
            return std::nullopt;
        }
        QByteArray body;
        if (!readExact(body, frameLength(header), timeout)) {
            return std::nullopt;
        }
        auto response = decodeResponse(body);
        if (!response) {
            throw std::runtime_error("stdout carried a non-frame");
        }
        return response;
    }

    void hello() {
        send(1, method::hello,
             encodePayload(HostHello{.hostVersion = "1.0.0",
                                     .minimumSDKVersion = kMinimumSdkVersion,
                                     .sdkVersion = kSdkVersion,
                                     .services = hostsvc::singleReplyKeepAlive | hostsvc::requestCancellation}));
        const auto r = read();
        REQUIRE(r.has_value());
        REQUIRE_FALSE(r->error.has_value());
        REQUIRE(r->payload.has_value());
        const auto h = decodePayload<Hello>(*r->payload);
        REQUIRE(h.has_value());
        CHECK(h->id == "com.tc4linux.sample.imageinfo");
    }

    void closeInput() { closeFd(toChild_[1]); }

    // Exit code, or nullopt if the child did not exit in time.
    std::optional<int> waitExit(std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < deadline) {
            int status = 0;
            const pid_t r = ::waitpid(pid_, &status, WNOHANG);
            if (r == pid_) {
                pid_ = -1;
                return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
            }
            ::usleep(10'000);
        }
        return std::nullopt;
    }

  private:
    static void closeFd(int &fd) {
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }

    bool readExact(QByteArray &buf, std::size_t count, std::chrono::milliseconds timeout) {
        buf.resize(static_cast<qsizetype>(count));
        std::size_t got = 0;
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (got < count) {
            const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0) {
                return false;
            }
            pollfd pfd{.fd = fromChild_[0], .events = POLLIN, .revents = 0};
            const int ready = ::poll(&pfd, 1, static_cast<int>(left.count()));
            if (ready < 0 && errno == EINTR) {
                continue;
            }
            if (ready <= 0) {
                return false;
            }
            const ssize_t n = ::read(fromChild_[0], buf.data() + got, count - got);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n <= 0) {
                return false;
            }
            got += static_cast<std::size_t>(n);
        }
        return true;
    }

    pid_t pid_ = -1;
    int toChild_[2] = {-1, -1};
    int fromChild_[2] = {-1, -1};
};

QByteArray fieldRequest(const std::string &field, const fs::path &path) {
    return encodePayload(FieldRequest{.field = field, .path = path.string()});
}

std::optional<FieldValue> valueOver(PluginProcess &plugin, int id, const std::string &field,
                                    const std::string &fixture) {
    plugin.send(id, method::contentValue, fieldRequest(field, imageinfo::test::fixture(fixture)));
    const auto r = plugin.read();
    REQUIRE(r.has_value());
    REQUIRE(r->id == id);
    REQUIRE_FALSE(r->error.has_value()); // never a wire error
    REQUIRE(r->isFinal);
    if (!r->payload) {
        return std::nullopt; // final empty reply = blank cell
    }
    const auto dto = decodePayload<FieldValueDTO>(*r->payload);
    REQUIRE(dto.has_value());
    return dto->value;
}

} // namespace

TEST_CASE("bundle shape: two regular files, exe mode 0755, no symlinks", "[wire][bundle]") {
    const auto root = bundleDir();
    REQUIRE(fs::is_directory(fs::symlink_status(root)));
    std::set<std::string> files;
    for (const auto &entry : fs::recursive_directory_iterator(root)) {
        const auto status = fs::symlink_status(entry.path());
        CHECK_FALSE(fs::is_symlink(status));
        CHECK((fs::is_regular_file(status) || fs::is_directory(status)));
        if (fs::is_regular_file(status)) {
            files.insert(fs::relative(entry.path(), root).string());
        }
    }
    CHECK(files == std::set<std::string>{"Contents/Linux/ImageInfo", "Contents/Resources/manifest.json"});
    struct stat st {};
    REQUIRE(::stat((root / "Contents/Linux/ImageInfo").c_str(), &st) == 0);
    CHECK((st.st_mode & 07777) == 0755);
}

TEST_CASE("wire: hello, content.fields, content.value over pipes", "[wire]") {
    PluginProcess plugin;
    plugin.hello();

    plugin.send(2, method::contentFields);
    const auto fieldsReply = plugin.read();
    REQUIRE(fieldsReply.has_value());
    REQUIRE(fieldsReply->payload.has_value());
    const auto fields = decodePayload<Fields>(*fieldsReply->payload);
    REQUIRE(fields.has_value());
    const auto &expected = imageinfo::ImagePropertiesProvider::descriptors();
    REQUIRE(fields->fields.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CHECK(fields->fields[i].id == expected[i].id.value);
        CHECK(fields->fields[i].displayName == expected[i].displayName);
        CHECK(fields->fields[i].kind == expected[i].kind);
        CHECK(fields->fields[i].id.starts_with("imageinfo."));
    }

    const auto mp = valueOver(plugin, 3, "imageinfo.megapixels", "scan-4032x3024.png");
    REQUIRE(mp.has_value());
    REQUIRE(std::holds_alternative<Decimal>(*mp));
    CHECK(std::get<Decimal>(*mp).value == Approx(12.192768));
    CHECK(std::get<Decimal>(*mp).display == "12.2 MP");

    const auto exposure = valueOver(plugin, 4, "imageinfo.exposureTime", "photo-orient6.jpg");
    REQUIRE(exposure.has_value());
    CHECK(std::get<Decimal>(*exposure).display == "1/250 s");

    const auto date = valueOver(plugin, 5, "imageinfo.dateTaken", "photo-orient6.jpg");
    REQUIRE(date.has_value());
    REQUIRE(std::holds_alternative<Date>(*date));
    CHECK(std::get<Date>(*date).unixSeconds == Approx(1715949005.25));

    const auto orientation = valueOver(plugin, 6, "imageinfo.orientation", "photo-orient6.jpg");
    REQUIRE(orientation.has_value());
    CHECK(std::get<Text>(*orientation).value == "Portrait");

    const auto profile = valueOver(plugin, 7, "imageinfo.colorProfile", "scan-4032x3024.png");
    REQUIRE(profile.has_value());
    CHECK(std::get<Text>(*profile).value == "sRGB built-in");

    const auto iso = valueOver(plugin, 8, "imageinfo.iso", "photo-orient6.jpg");
    REQUIRE(iso.has_value());
    CHECK(std::get<Number>(*iso).value == 400);

    // Blank cells: final empty replies, never errors.
    CHECK_FALSE(valueOver(plugin, 9, "imageinfo.dpi", "not-an-image.txt").has_value());
    CHECK_FALSE(valueOver(plugin, 10, "imageinfo.dpi", "truncated.jpg").has_value());
    CHECK_FALSE(valueOver(plugin, 11, "imageinfo.dpi", "garbage.jpg").has_value());
    CHECK_FALSE(valueOver(plugin, 12, "imageinfo.bogus", "photo-orient6.jpg").has_value());
    CHECK_FALSE(valueOver(plugin, 13, "imageinfo.dpi", "does-not-exist.jpg").has_value());

    plugin.closeInput();
    CHECK(plugin.waitExit(std::chrono::seconds(5)) == 0);
}

TEST_CASE("wire: 50 pipelined concurrent requests are all answered", "[wire][concurrency]") {
    PluginProcess plugin;
    plugin.hello();
    const std::vector<std::string> files{"photo-orient6.jpg", "scan-4032x3024.png", "xmp-custom-ns.jpg",
                                         "photo-jfif-dpcm.jpg"};
    std::set<int> pending;
    int id = 100;
    for (const auto &file : files) {
        for (const auto &d : imageinfo::ImagePropertiesProvider::descriptors()) {
            plugin.send(id, method::contentValue, fieldRequest(d.id.value, imageinfo::test::fixture(file)));
            pending.insert(id++);
        }
    }
    for (const char *extra : {"not-an-image.txt", "garbage.jpg"}) {
        plugin.send(id, method::contentValue, fieldRequest("imageinfo.dpi", imageinfo::test::fixture(extra)));
        pending.insert(id++);
    }
    REQUIRE(pending.size() == 50);
    while (!pending.empty()) {
        const auto r = plugin.read();
        REQUIRE(r.has_value());
        CHECK_FALSE(r->error.has_value());
        CHECK(pending.erase(r->id) == 1);
    }
    plugin.closeInput();
    CHECK(plugin.waitExit(std::chrono::seconds(5)) == 0);
}

TEST_CASE("wire: cancel never hangs a request", "[wire]") {
    PluginProcess plugin;
    plugin.hello();
    plugin.send(20, method::contentValue,
                fieldRequest("imageinfo.lens", imageinfo::test::fixture("photo-orient6.jpg")));
    plugin.send(21, method::cancel, encodePayload(Cancel{.id = 20}));
    const auto r = plugin.read();
    REQUIRE(r.has_value());
    CHECK(r->id == 20);
    if (r->error) {
        CHECK(r->error->kind == ErrorKind::Cancelled);
    }
    plugin.closeInput();
    CHECK(plugin.waitExit(std::chrono::seconds(5)) == 0);
}
