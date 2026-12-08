// The entries of delta sync and the publisher that are not templates (the
// templates do not compile on a big-endian host: test_portable_big_endian_refusal.cpp).
// On a big-endian host (XBUFFER_PORTABLE=1): key_delta_into and
// try_key_delta_into refuse with invalid_state and say so, touch(p, bytes)
// and stop_delta_tracking do nothing (no delta starts there), and
// XSyncPublisher::begin_tick refuses. On a little-endian host the same calls
// keep their usual behavior.
#include "../xbuffer_shared_publisher.hpp"

#include <cstdint>
#include <cstdio>
#include <string>

using namespace xbuffer;

struct RefusalRoot {
    std::uint64_t id{};
    XVector<std::uint32_t> values;
};
XBUFFER_RECORD_DERIVED(RefusalRoot, (), id, values)
XBUFFER_REGISTER_SCHEMA_NAME(RefusalRoot, "test.BigEndianRefusalRoot")

namespace {
int failures = 0;
void need(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}
bool says_little_endian_only(const XError& e) {
    return e.code == XErrc::invalid_state && e.message.find("little-endian only") != std::string::npos;
}
} // namespace

int main() {
    auto buffer = XBuffer<RefusalRoot>::create();
    buffer.plain_root().id = 7;
    const std::string before = buffer.save_verified();

    // touch(p, bytes) and stop_delta_tracking: nothing to track before a
    // delta on any host; on a big-endian host never.
    buffer.touch(&buffer.plain_root().id, sizeof(std::uint64_t));
    buffer.stop_delta_tracking();
    need(buffer.save_verified() == before, "touch and stop_delta_tracking changed the image");

    XDeltaBaseline baseline;
    std::string out = "keep";
    const XStatus status = baseline.try_key_delta_into(out);
    need(!status && status.code() == XErrc::invalid_state, "try_key_delta_into of an empty baseline");
    if (XBUFFER_DETAIL_BIG_ENDIAN)
        need(!status && says_little_endian_only(status.error()), "try_key_delta_into: big-endian refusal");
#if !XBUFFER_NO_EXCEPTIONS
    bool threw = false;
    try {
        baseline.key_delta_into(out);
    } catch (const XException& e) {
        threw = e.code() == XErrc::invalid_state;
        if (XBUFFER_DETAIL_BIG_ENDIAN)
            need(std::string(e.what()).find("little-endian only") != std::string::npos,
                 "key_delta_into: big-endian refusal");
    }
    need(threw, "key_delta_into of an empty baseline");

    xsync::XSyncPublisher publisher;
    bool refused = false;
    try {
        publisher.begin_tick(1);
    } catch (const XException& e) {
        refused = e.code() == XErrc::invalid_state &&
                  std::string(e.what()).find("little-endian only") != std::string::npos;
    }
    need(refused == bool(XBUFFER_DETAIL_BIG_ENDIAN), "begin_tick: refused exactly on a big-endian host");
#endif
    if (failures) {
        std::fprintf(stderr, "test_big_endian_refusals: %d failure(s)\n", failures);
        return 1;
    }
    std::puts(XBUFFER_DETAIL_BIG_ENDIAN ? "test_big_endian_refusals: big-endian host, refusals ok"
                                        : "test_big_endian_refusals: little-endian host, entries ok");
    return 0;
}
