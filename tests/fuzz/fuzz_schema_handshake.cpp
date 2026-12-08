// libFuzzer target for the schema handshake (xbuffer_handshake.hpp): any bytes
// as a hello and as an ack. A program works in version 3 of an add-only family
// (tests/schema_family/player_versions.hpp); the input is given to
//
//   accept_schema_hello<v3>: never throws; an invalid hello gets no ack, a
//      valid one gets an ack; no entry gets the retired verdict convert; an
//      entry is same only for the program's own root type and fingerprint
//      (the family's, which every version shares);
//   read_schema_ack<V> for every version and for a diverging branch (v2b),
//      on the input and on the ack the program wrote: never throws.
//
// The handshake is both ends' code, so the client build (C++20 field lists)
// runs it too. Built like fuzz_wire_schemas.cpp: as the fuzzer, with
// XBUFFER_FUZZ_SEED_MAIN as fuzz_schema_handshake_seeds, and with
// replay_main.cpp as fuzz_schema_handshake_replay (any compiler). It took over
// the handshake mode of the former fuzz_schema_evolution (removed on 2026-12-08
// with the stored-data evolution).
#include "v2_fuzz_core.hpp"
#include "../../xbuffer_handshake.hpp"
#include "../schema_family/player_versions.hpp"

#include <filesystem>

namespace {
using W = fam::v3::Player;

template <typename F>
void for_peers(F&& f) {
    f(static_cast<fam::v1::Player*>(nullptr));
    f(static_cast<fam::v2::Player*>(nullptr));
    f(static_cast<fam::v3::Player*>(nullptr));
    f(static_cast<fam::v2b::Player*>(nullptr));
}

void check_handshake(const std::string& bytes) {
    std::string ack;
    const xo::XSchemaHelloResult r = xo::accept_schema_hello<W>(bytes, ack, "fuzz-server");
    if (!r.valid) {
        if (!ack.empty()) fail("an invalid hello got an ack");
    } else {
        if (ack.empty()) fail("a valid hello without an ack");
        for (const auto& e : r.entries) {
            if (e.verdict == xo::XSchemaVerdict::convert) fail("the retired verdict convert was written");
            if (e.verdict == xo::XSchemaVerdict::same &&
                (e.root_type_id != xo::wire_root_type_id_v<W>() || e.schema_hash != xo::wire_schema_hash_v<W>()))
                fail("a peer of another root type or generation was accepted");
        }
        for_peers([&](auto* p) { (void)xo::read_schema_ack<std::remove_pointer_t<decltype(p)>>(ack); });
    }
    for_peers([&](auto* p) { (void)xo::read_schema_ack<std::remove_pointer_t<decltype(p)>>(bytes); });
}

int write_handshake_seeds(const std::string& dir) {
    std::filesystem::create_directories(dir);
    int written = 0;
    auto put = [&](const std::string& body) {
        const auto path = dir + "/seed-" + std::to_string(written) + ".bin";
        std::FILE* f = std::fopen(path.c_str(), "wb");
        if (!f || std::fwrite(body.data(), 1, body.size(), f) != body.size() || std::fclose(f) != 0)
            fail("cannot write " + path);
        ++written;
    };
    put(xo::make_schema_hello<fam::v1::Player>("seed-v1"));
    put(xo::make_schema_hello<fam::v2::Player>("seed-v2"));
    put(xo::make_schema_hello<fam::v2b::Player>("seed-v2b"));
    put(xo::make_schema_hello<W>("seed-server", xo::XSchemaRole::server));
    std::string ack;
    (void)xo::accept_schema_hello<W>(xo::make_schema_hello<fam::v1::Player>("seed-ack"), ack, "seed-server");
    put(ack);
    return written;
}

void run_one(const std::uint8_t* data, std::size_t size) {
    check_handshake(std::string(reinterpret_cast<const char*>(data), size));
}
} // namespace

extern "C" int XBufferFuzzWriteSeeds(const char* dir) {
    const int n = write_handshake_seeds(dir);
    // Every seed must pass the harness itself.
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        std::FILE* f = std::fopen(entry.path().string().c_str(), "rb");
        std::string bytes;
        for (int c; f && (c = std::fgetc(f)) != EOF;) bytes.push_back(char(c));
        if (f) std::fclose(f);
        run_one(reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size());
    }
    std::cout << "fuzz_schema_handshake: wrote " << n << " seeds to " << dir << "\n";
    return 0;
}

#ifdef XBUFFER_FUZZ_SEED_MAIN
int main(int argc, char** argv) {
    if (argc != 2) { std::cerr << "usage: fuzz_schema_handshake_seeds <dir>\n"; return 2; }
    return XBufferFuzzWriteSeeds(argv[1]);
}
#else
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    inject_crash_drill(data, size);
    run_one(data, size);
    return 0;
}
#endif
