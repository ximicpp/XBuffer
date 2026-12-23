// The C interface of the C# version reads what earlier releases wrote: the
// whole messages and deltas of the frozen corpora (tests/compat), each as
// XBuffer<T> reads it, and edits and sends them on.
//
// usage: test_native_corpus FILE...
//        test_native_corpus --csharp ../Messages/Corpus.g.cs [--write]
//                 the C# code of its types, compared or written
#define main compat_corpus_main
#include "../../../tests/compat/compat_corpus.cpp"
#undef main
#include "receive.hpp"
#include "../committed.hpp"
#include "../../../xbuffer_csharp.hpp"

using namespace edits;

static int messages = 0;

template <class T>
static void read_wire(const Entry& e, const char* content) {
    std::mt19937 rng(7);
    for (int way = 0; way < 4; ++way) {
        ++step;
        ++messages;
        Both<T> to(large);
        CHECK(receive(to, e.bytes, way % 2 != 0, way >= 2) == 0);
        CHECK(digest(to.cpp.plain_root()) == e.at(content));
        for (int i = 0; i < 50; ++i) {
            change(to, to.cpp.root(), rng);
            CHECK(to.same());
        }
        std::string scratch;
        const auto mine = to.cpp.try_borrow_wire(scratch);
        std::uint32_t bytes = 0;
        const void* const theirs = xc_wire(to.c, &bytes);
        CHECK(mine && theirs && std::string_view(*mine) == std::string_view(static_cast<const char*>(theirs), bytes));
    }
}

template <class T>
static void read_deltas(const std::vector<const Entry*>& chain, const char* content) {
    for (const bool full : {false, true}) {
        Both<T> to(large);
        XDeltaCursor cursor;
        for (const Entry* e : chain) {
            ++step;
            ++messages;
            CHECK(apply(to, e->bytes, e->bytes, cursor, full) == 0);
            CHECK(digest(to.cpp.plain_root()) == e->at(content));
        }
    }
}

static int generate_types(const char* path) {
    return xbuffer::csharp::generate<cc::World, fam2::Player>(path, {.name_space = "Corpus"});
}

int main(int argc, char** argv) {
    if (argc > 2 && std::strcmp(argv[1], "--csharp") == 0)
        return argc > 3 ? generate_types(argv[2]) : committed::compare(argv[2], generate_types);
    for (int i = 1; i < argc; ++i) {
        std::string bytes, error;
        Corpus c;
        if (!read_file(argv[i], bytes) || !parse(bytes, c, error)) {
            std::fprintf(stderr, "FAIL %s: %s\n", argv[i], error.empty() ? "cannot read" : error.c_str());
            return 1;
        }
        const int before = messages;
        const auto chain = [&](const std::string& name) {
            std::vector<const Entry*> entries;
            while (const Entry* e = c.find(name + "." + std::to_string(entries.size()))) entries.push_back(e);
            return entries;
        };
        for (const Entry& e : c.entries)
            if (e.name.rfind("w.", 0) == 0) read_wire<cc::World>(e, "content");
        for (const char* name : {"d.cmp", "d.touch", "d.touches", "d.digest", "d.whole"}) read_deltas<cc::World>(chain(name), "content");
        read_deltas<cc::World>({c.find("d.join"), c.find("d.cmp.3"), c.find("d.cmp.4")}, "content");
        // Each version of a family reads the other's.
        read_wire<fam1::Player>(*c.find("f.v1.wire"), "content");
        read_wire<fam2::Player>(*c.find("f.v1.wire"), "other");
        read_wire<fam2::Player>(*c.find("f.v2.wire"), "content");
        read_wire<fam1::Player>(*c.find("f.v2.wire"), "other");
        read_deltas<fam2::Player>(chain("f.d"), "content");
        read_deltas<fam1::Player>(chain("f.d"), "other");
        std::printf("native corpus: %s: %d messages ok\n", c.version.c_str(), messages - before);
        CHECK(messages - before >= 60);
    }
    return messages == 0;
}
