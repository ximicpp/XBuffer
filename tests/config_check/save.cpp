// Unit 1: builds a buffer and saves it.
#ifdef XBUFFER_TEST_OTHER_VERSION
// As if built against another prerelease of the same version. Only for this test: a program cannot set the version.
#  include "../../xbuffer_version.hpp"
#  undef XBUFFER_DETAIL_VERSION_PRERELEASE_CODE
#  define XBUFFER_DETAIL_VERSION_PRERELEASE_CODE 9000001
#  undef XBUFFER_VERSION_STRING
#  define XBUFFER_VERSION_STRING "0.0.0-other.version"
#endif
#include "shared.hpp"

using namespace xbuffer;

std::string config_check_save() {
    auto buffer = XBuffer<ConfigCheckRecord>::create(4096, XUntypedBuffer::maximum_capacity(1 << 20));
    auto record = buffer.root();
    record.id() = 7;
    for (std::int32_t i = 0; i < 100; ++i) record.values().push_back(i);
    return buffer.ok() ? buffer.save_verified() : std::string();
}
