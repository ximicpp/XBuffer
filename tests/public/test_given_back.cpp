// What is dropped is given back, with all that is below it: for every kind of field in a list, a map and an optional, and in
// every way there is to drop it. Whatever a program does, once a message is empty, all of its bytes are dead but the header and
// the root. Dead bytes that nobody counts would make it grow without end.
#include "samples.hpp"
#include "verify.hpp"

#include <xbuffer/message.hpp>

#include <cstdint>
#include <string>
#include <utility>

namespace sample {

template <class In>
struct Shelf {
    std::uint32_t id;
    std::uint32_t reserved;
    typename In::template Vector<Kinds<In>> list;
    typename In::template Map<std::uint16_t, Kinds<In>> map;
    typename In::template Map<typename In::String, typename In::String> texts;   // values with one container
    typename In::template Optional<Kinds<In>> one;
    Kinds<In> here;
};

}  // namespace sample
GAME_RECORD(sample::Shelf, id, reserved, list, map, texts, one, here)
XBUFFER_MESSAGE(sample::Shelf<game::Lib>, "sample.Shelf")
XBUFFER_CLIENT_MESSAGE(sample::Shelf<game::Marked>, "sample.Shelf")

namespace {

template <class T>
using Buffer = lib::XBuffer<T>;

const std::string LONG = "a text that needs a block of its own";

template <class T>
void fill_shelf(Buffer<T>& buffer) {
    for (int i = 0; i != 3; ++i) {
        fill(buffer, buffer[buffer->list].emplace_back());
        fill(buffer, buffer[buffer->map][static_cast<std::uint16_t>(i * 7 % 5)]);
        buffer[buffer[buffer->texts][LONG + std::to_string(i)]] = LONG;
    }
    fill(buffer, buffer[buffer->one].emplace());
    fill(buffer, buffer->here);
}

template <class T, class F>
void drop(const char* what, F&& f) {
    test::gWhere = what;
    Buffer<T> buffer(test::LARGE_LIMIT);
    const std::uint32_t drops = lib::image::dropped.load();
    for (int round = 0; round != 3; ++round) {   // the second and third one in what the first has given back
        fill_shelf(buffer);
        f(buffer);
        const Buffer<T> empty;
        buffer.copy(*buffer, empty, *empty);
        const lib::image::Space& space = lib::image::space_of(buffer);
        const std::size_t alive = space.end - space.dead, expected = sizeof(lib::image::Header) + (sizeof(T) + 7) / 8 * 8;
        EXPECT_THAT(alive == expected, std::to_string(alive) + " instead of " + std::to_string(expected));
    }
    EXPECT(lib::image::dropped.load() == drops);
    test::gWhere.clear();
}

template <class T>
void everything() {
    using B = Buffer<T>;
    drop<T>("nothing before", [](B&) {});
    drop<T>("a list is cleared", [](B& b) { b[b->list].clear(); });
    drop<T>("a list gets shorter", [](B& b) { b[b->list].resize(1); });
    drop<T>("the first element", [](B& b) { b[b->list].erase(b[b->list].begin()); });
    drop<T>("the last element", [](B& b) { b[b->list].pop_back(); });
    drop<T>("an element that was taken out", [](B& b) { (void)b[b->list].extract(b[b->list].begin() + 1); });
    drop<T>("a map is cleared", [](B& b) { b[b->map].clear(), b[b->texts].clear(); });
    drop<T>("keys are erased", [](B& b) {
        EXPECT(b[b->map].erase(0) == 1 && b[b->map].erase(4) == 1);
        EXPECT(b[b->texts].erase(LONG + "1") == 1);
    });
    drop<T>("an optional has nothing any more", [](B& b) { b[b->one].reset(); });
    drop<T>("an optional begins again", [](B& b) { b[b->one].emplace().number = 1; });
    drop<T>("copies over what was there", [](B& b) {
        b.copy(b[b->list][0], b, b[b->list][2]);
        b.copy(b->here, b, b[b->list][1]);
        b.copy(b[b->map][0], b, b->here);
        b.copy(b->list, b, b->list);
        b.copy(b->map, b, b->map);
    });
    drop<T>("a record of a map that takes a small one", [](B& b) {
        const B other;
        b.copy(b[b->map][0], other, other->here);
        b.copy(b->one, other, other->one);
    });
    drop<T>("a record that goes to another message", [](B& b) {
        B other;
        other[other->list].push_back(b[b->list].extract(b[b->list].begin()));
        EXPECT(other[other->list].size() == 1);
    });
    drop<T>("all lists and maps below are cleared", [](B& b) {
        auto& kinds = b[b->list][1];
        b[kinds.words].clear();
        b[kinds.parts].clear();
        b[kinds.rows].clear();
        b[kinds.by_level].clear();
        b[kinds.by_text].clear();
        b[b[kinds.nested][1]].clear();
        b[kinds.nested].erase(9);
        b[kinds.text].reset();
        b[kinds.part].reset();
        b[kinds.list].reset();
    });
}

}  // namespace

int main() {
    everything<sample::Shelf<game::Lib>>();
    everything<sample::Shelf<game::Marked>>();
    return test::finish("test_given_back");
}
