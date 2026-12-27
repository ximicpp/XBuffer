// Prototype V: one image for many receivers that do not have the same state. Every GRANULE bytes of the image carry the
// number of the version that last changed them. What a receiver with version v lacks is whatever has a higher number, so
// nothing is kept per receiver but v, a frame that got lost is made good by the next one, and a whole message is the frame
// from version 0. It works on bytes and knows no types: the image in memory is the message, so a part of it is one, too.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace explore {

template <std::size_t GRANULE>
class Stamps {
    static constexpr std::size_t BLOCK = 256;
    static constexpr std::size_t PER_BLOCK = BLOCK / GRANULE;

public:
    // Finds what has changed since the last call, once for all receivers. Returns the version of the image.
    std::uint32_t commit(std::string_view image) {
        const std::size_t blocks = (image.size() + BLOCK - 1) / BLOCK;
        if (blocks * BLOCK > mShadow.size()) {
            mShadow.resize(blocks * BLOCK);
            mStamps.resize(blocks * PER_BLOCK);
        }
        const std::uint32_t next = mVersion + 1;
        bool changed = image.size() != mUsed;
        const std::size_t full = image.size() / BLOCK;
        for (std::size_t b = 0; b != full; ++b) {
            changed |= compare(image.data() + b * BLOCK, b, next);
        }
        if (full != blocks) {
            char last[BLOCK]{};
            std::memcpy(last, image.data() + full * BLOCK, image.size() - full * BLOCK);
            changed |= compare(last, full, next);
        }
        mUsed = image.size();
        return mVersion += changed;
    }

    // What a receiver with the version `since` needs: 12 bytes, then {granules to skip, granules that follow, bytes} ...
    void write(std::string& out, std::uint32_t since) const {
        const std::uint32_t head[3]{since, mVersion, static_cast<std::uint32_t>(mUsed)};
        out.resize(sizeof(head) + mShadow.size() + mStamps.size() / 2 + 64);
        char* to = out.data();
        std::memcpy(to, head, sizeof(head));
        to += sizeof(head);
        const std::size_t end = (mUsed + GRANULE - 1) / GRANULE;
        std::size_t sent = 0;   // granules before this one are done
        for (std::size_t at = 0; at < end;) {
            if (at % PER_BLOCK == 0 && !any_newer(at, since)) {
                at += PER_BLOCK;
                continue;
            }
            if (mStamps[at] <= since) {
                ++at;
                continue;
            }
            std::size_t stop = at + 1;
            while (stop < end && mStamps[stop] > since) {
                ++stop;
            }
            to = number(number(to, at - sent), stop - at);
            const std::size_t bytes = std::min(stop * GRANULE, mShadow.size()) - at * GRANULE;
            std::memcpy(to, mShadow.data() + at * GRANULE, bytes);
            to += bytes;
            sent = at = stop;
        }
        out.resize(static_cast<std::size_t>(to - out.data()));
    }

    std::uint32_t version() const { return mVersion; }
    std::size_t memory() const { return mShadow.size() + mStamps.size() * sizeof(std::uint32_t); }

    // The receiver's side. False: the frame does not continue what is here, or is damaged; then nothing has changed.
    static bool apply(std::string& image, std::uint32_t& version, std::string_view frame) {
        std::uint32_t head[3];
        if (frame.size() < sizeof(head)) {
            return false;
        }
        std::memcpy(head, frame.data(), sizeof(head));
        if (head[0] > version || head[2] > (1u << 28)) {   // a frame from an older version is fine: it only repeats
            return false;
        }
        const std::size_t granules = (head[2] + GRANULE - 1) / GRANULE;
        for (const bool really : {false, true}) {
            const char* from = frame.data() + sizeof(head);
            const char* const end = frame.data() + frame.size();
            if (really) {
                image.resize(granules * GRANULE);
            }
            std::size_t at = 0;
            while (from != end) {
                std::size_t skip, count;
                if (!read(from, end, skip) || !read(from, end, count) || skip > granules - at ||
                    count > granules - at - skip || count * GRANULE > static_cast<std::size_t>(end - from)) {
                    return false;
                }
                at += skip;
                if (really) {
                    std::memcpy(image.data() + at * GRANULE, from, count * GRANULE);
                }
                at += count;
                from += count * GRANULE;
            }
        }
        image.resize(head[2]);
        version = std::max(version, head[1]);
        return true;
    }

private:
    bool compare(const char* block, std::size_t b, std::uint32_t next) {
        char* const shadow = mShadow.data() + b * BLOCK;
        std::uint64_t now[BLOCK / 8], before[BLOCK / 8], different = 0;
        std::memcpy(now, block, BLOCK);
        std::memcpy(before, shadow, BLOCK);
        for (std::size_t i = 0; i != BLOCK / 8; ++i) {
            different |= now[i] ^ before[i];
        }
        if (different == 0) [[likely]] {
            return false;
        }
        for (std::size_t g = 0; g != PER_BLOCK; ++g) {
            if (std::memcmp(block + g * GRANULE, shadow + g * GRANULE, GRANULE) != 0) {
                mStamps[b * PER_BLOCK + g] = next;
            }
        }
        std::memcpy(shadow, block, BLOCK);
        return true;
    }
    bool any_newer(std::size_t at, std::uint32_t since) const {
        std::uint32_t newer = 0;
        for (std::size_t i = 0; i != PER_BLOCK; ++i) {
            newer |= mStamps[at + i] > since;
        }
        return newer != 0;
    }
    static char* number(char* to, std::size_t n) {
        for (; n > 127; n >>= 7) {
            *to++ = static_cast<char>(n | 128);
        }
        *to++ = static_cast<char>(n);
        return to;
    }
    static bool read(const char*& from, const char* end, std::size_t& n) {
        n = 0;
        for (unsigned shift = 0; from != end && shift < 28; shift += 7) {
            const unsigned char byte = static_cast<unsigned char>(*from++);
            n |= std::size_t{byte & 127u} << shift;
            if (byte < 128) {
                return true;
            }
        }
        return false;
    }

    std::vector<char> mShadow;             // the image as of the last commit()
    std::vector<std::uint32_t> mStamps;
    std::size_t mUsed = 0;
    std::uint32_t mVersion = 0;
};

}  // namespace explore
