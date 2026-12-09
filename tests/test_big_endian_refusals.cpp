// The entries of delta sync and the publisher that are not templates. Delta
// sync's behave the same on every host (a big-endian one included,
// XBUFFER_PORTABLE=1): they never depend on whether contrib/portable is
// included (the template entries refuse without it there:
// tests/big_endian/refusal_fail.cpp). key_delta_into and try_key_delta_into
// of an empty baseline report invalid_state, and touch(p, bytes) and
// stop_delta_tracking change no byte. XSyncPublisher::begin_tick refuses on a
// big-endian host and starts a tick on a little-endian one.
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
} // namespace

int main() {
    auto buffer = XBuffer<RefusalRoot>::create();
    buffer.plain_root().id = 7;
    const std::string before = buffer.save_verified();

    // touch(p, bytes) and stop_delta_tracking: nothing to track before a
    // delta, on any host.
    buffer.touch(&buffer.plain_root().id, sizeof(std::uint64_t));
    buffer.stop_delta_tracking();
    need(buffer.save_verified() == before, "touch and stop_delta_tracking changed the image");

    XDeltaBaseline baseline;
    std::string out = "keep";
    const XStatus status = baseline.try_key_delta_into(out);
    need(!status && status.code() == XErrc::invalid_state, "try_key_delta_into of an empty baseline");
#if !XBUFFER_NO_EXCEPTIONS
    bool threw = false;
    try {
        baseline.key_delta_into(out);
    } catch (const XException& e) {
        threw = e.code() == XErrc::invalid_state;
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
    std::puts(XBUFFER_DETAIL_BIG_ENDIAN ? "test_big_endian_refusals: big-endian host, entries and refusal ok"
                                        : "test_big_endian_refusals: little-endian host, entries ok");
    return 0;
}
