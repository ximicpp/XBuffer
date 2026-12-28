// zpp_bits with its default options (32-bit sizes) over the model of std containers. It serializes aggregates member by
// member through structured bindings, so the model needs no declarations.
#pragma once
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>
#include <zpp_bits.h>
#include "runner.hpp"
#include "slg/model_std.hpp"

namespace slg {

class ZppBitsFormat {
    static void check(std::errc e, const char* what) {
        if (e != std::errc{}) throw std::runtime_error(std::string("zpp_bits ") + what + ": " + std::make_error_code(e).message());
    }
    // The archive writes over the bytes of the message before and only ever grows the vector.
    template <class... Parts> std::span<const uint8_t> write(int slot, const Parts&... parts) {
        zpp::bits::out out(out_[slot]);
        check(out(parts...), "encode");
        return {reinterpret_cast<const uint8_t*>(out_[slot].data()), out.position()};
    }

public:
    static constexpr const char* name = "zpp_bits";
    template <class T> std::span<const uint8_t> encode(int slot, const T& v) { return write(slot, v); }
    // The same bytes as those of a BattleMsg.
    std::span<const uint8_t> encode_battle_request(int slot, int64_t id, int64_t seed, const stdm::Army& a, const stdm::Army& d) {
        static const stdm::Report empty{};
        return write(slot, id, seed, int32_t{0}, a, d, empty);
    }
    // Every read is checked against the end of the message.
    template <class T> void decode(std::span<const uint8_t> in, T& v) {
        zpp::bits::in ar(std::span<const std::byte>(reinterpret_cast<const std::byte*>(in.data()), in.size()));
        check(ar(v), "decode");
        if (ar.position() != in.size()) throw std::runtime_error("zpp_bits decode: trailing bytes");
    }

private:
    std::vector<std::byte> out_[kSlots];
};

} // namespace slg
