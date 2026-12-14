// The VM map entry that holds an address, on FreeBSD (which mounts no /proc):
// sysctl KERN_PROC_VMMAP of this process. Test support only.
#pragma once

#if defined(__FreeBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/user.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <vector>

namespace xbuffer_test {

struct FreeBsdMapping {
    bool found = false;  // also false when the map could not be read
    bool readable = false;
    bool writable = false;
};

inline FreeBsdMapping freebsd_mapping(const void* pointer) {
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_VMMAP, static_cast<int>(::getpid())};
    std::size_t length = 0;
    if (::sysctl(mib, 4, nullptr, &length, nullptr, 0) != 0) return {};
    length = length * 4 / 3;  // room for entries added since
    std::vector<char> buffer(length);
    if (::sysctl(mib, 4, buffer.data(), &length, nullptr, 0) != 0) return {};
    const auto target = reinterpret_cast<std::uintptr_t>(pointer);
    for (std::size_t offset = 0; offset < length;) {
        const auto* entry = reinterpret_cast<const kinfo_vmentry*>(buffer.data() + offset);
        if (entry->kve_structsize <= 0) break;
        offset += static_cast<std::size_t>(entry->kve_structsize);
        if (target >= entry->kve_start && target < entry->kve_end)
            return {true, (entry->kve_protection & KVME_PROT_READ) != 0,
                    (entry->kve_protection & KVME_PROT_WRITE) != 0};
    }
    return {};
}

}  // namespace xbuffer_test
#endif
