// The messages in tests/format/samples: this library has to read them all, and to write those again byte for byte that do not
// depend on where it puts its blocks. README.md there says what the files are.
//
//   test_samples DIRECTORY           checks them
//   test_samples DIRECTORY --write   writes them, for a new version of the format
#include "../format/frames.hpp"
#include "samples.hpp"
#include "verify.hpp"

#include <xbuffer/ext/delta.hpp>
#ifndef XBUFFER_BIG_ENDIAN   // fixed messages are not converted
#include <xbuffer/ext/fixed.hpp>
#endif
#include <xbuffer/ext/handshake.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace sample {

// Took another field than Move2 from the bytes that Move1 kept.
template <class In>
struct OtherMove {
    std::uint32_t unit;
    std::uint32_t speed;
    XSpare<8> rest;
};

}  // namespace sample
GAME_RECORD(sample::OtherMove, unit, speed, rest)
XBUFFER_EVOLVES(sample::OtherMove<game::Lib>, sample::Move1<game::Lib>)
XBUFFER_MESSAGE(sample::OtherMove<game::Lib>, "sample.Move")

namespace {

using namespace sample;
using game::Lib, game::Marked, game::Std;
using lib::XErrc, lib::XLink;

std::string gDirectory;
bool gWriting = false;

std::string contents(const std::string& name) {
    std::ifstream file(gDirectory + "/" + name, std::ios::binary);
    std::string bytes(std::istreambuf_iterator<char>(file), {});
    if (!EXPECT_THAT(!bytes.empty(), "no file " + name)) {
        std::exit(1);
    }
    return bytes;
}
void write(const std::string& name, std::string_view bytes) {
    std::ofstream file(gDirectory + "/" + name, std::ios::binary);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    EXPECT_THAT(file.good(), name);
}

// What every version writes in the same way.
void same(const std::string& name, const std::string& bytes) {
    if (gWriting) {
        return write(name, bytes);
    }
    const std::string sample = contents(name);
    const auto differ = std::mismatch(sample.begin(), sample.end(), bytes.begin(), bytes.end()).first - sample.begin();
    EXPECT_THAT(sample == bytes, name + " differs at byte " + std::to_string(differ));
}
void same_text(const std::string& name, const std::string& type, const checker::Value& content) {
    same(name + ".txt", type + "\n" + checker::dump(*checker::parse(type).root, content) + "\n");
}

template <class T>
const T* const NO_OBJECT = nullptr;

// Loads a message in every way there is.
template <class T, XLink LINK>
void receive(const std::string& message, const checker::Value& content, const std::string& packed) {
    const lib::XReceiver<LINK> receiver(message.size());
    const test::Aligned aligned(message);
    const auto view = receiver.template view<T>(aligned.bytes());
    EXPECT(view && test::content_of(*view) == content);
    lib::XBuffer<T> loaded, committed;
    EXPECT(receiver.load(loaded, message));
    auto incoming = receiver.prepare(committed, message.size());
    REQUIRE(incoming.status());
    std::copy_n(reinterpret_cast<const std::byte*>(message.data()), message.size(), incoming.data());
    EXPECT(incoming.commit(committed));
    for (lib::XBuffer<T>* const buffer : {&loaded, &committed}) {
        EXPECT(test::content_in(*buffer) == content);
        EXPECT(test::packed(*buffer) == packed);
        test::verify_image<T>(test::text_of(buffer->borrow()), content);
    }
}

// A compact message: what this library writes, what the checker finds in it, and what this library reads.
template <template <class> class R, class Model>
void compact(const std::string& name, const std::string& message, const Model& model) {
    test::gWhere = name;
    same(name + ".packed", message);
    const std::string type = spelled(NO_OBJECT<R<Lib>>);
    const checker::Message described = checker::parse(type);
    const checker::Value content = test::content_of(model);
    same_text(name, type, content);
    const checker::Result result = checker::check_compact(described, checker::fingerprint(described), message);
    EXPECT_THAT(result.verdict == checker::Verdict::ok, result.reason);
    EXPECT(result.content == content);
    const std::string received = test::from_wire<R<Lib>>(message);
    receive<R<Lib>, XLink::trusted>(received, content, received);
    receive<R<Lib>, XLink::untrusted>(received, content, received);
    if constexpr (!std::is_same_v<R<Lib>, Gaps<Lib>>) {   // a type with padding cannot be one of messages for players
        receive<R<Marked>, XLink::trusted>(received, content, received);
        receive<R<Marked>, XLink::untrusted>(received, content, received);
    }
    test::gWhere.clear();
}
template <template <class> class R>
void compact(const std::string& name) {
    R<Std> model{};
    lib::XBuffer<R<Lib>> buffer;
    fill(model);
    EXPECT(buffer.edit([](R<Lib>& message) { fill(message); }));
    compact<R>(name, test::to_wire<R<Lib>>(test::packed(buffer)), model);
}

void compact_messages() {
    compact<Kinds>("kinds");
    compact<Kinds>("empty", test::to_wire<Kinds<Lib>>(test::packed(lib::XBuffer<Kinds<Lib>>())), test::EMPTY<Kinds<Std>>);

    // Padding goes along as it is, and a receiver does not look at it.
    Gaps<Std> model{};
    lib::XBuffer<Gaps<Lib>> buffer;
    fill(model);
    EXPECT(buffer.edit([](Gaps<Lib>& message) { fill(message); }));
    const checker::Message type = describe(NO_OBJECT<Gaps<Lib>>);
    std::string message = test::to_wire<Gaps<Lib>>(test::packed(buffer));
    for (const checker::Spot& gap : checker::check_compact(type, checker::fingerprint(type), message).padding) {
        std::fill_n(message.begin() + gap.at, gap.bytes, '\xa5');
    }
    compact<Gaps>("padding", message, model);
}

// ---------------------------------------------------------------- the memory of buffers

template <class Buffer>
void run_town(Buffer& buffer, Town<Std>& model, std::uint32_t from, std::uint32_t to) {
    for (std::uint32_t step = from; step != to; ++step) {
        EXPECT(buffer.edit([&](auto& town) { change(town, step); }));
        change(model, step);
    }
}

// This library goes on with what another version left behind: its room, its free blocks and its signposts.
template <class T>
void go_on(const std::string& image, Town<Std> model) {
    lib::XBuffer<T> buffer;
    EXPECT(lib::XReceiver<XLink::trusted>(image.size()).load(buffer, image));
    for (std::uint32_t step = TOWN_STEPS; step != TOWN_STEPS + 60; ++step) {
        run_town(buffer, model, step, step + 1);
        test::verify(buffer, model);
    }
}

template <class In>
void image(const std::string& name) {
    using T = Town<In>;
    test::gWhere = name;
    Town<Std> model{};
    lib::XBuffer<T> buffer;
    run_town(buffer, model, 0, TOWN_STEPS);
    if (gWriting) {
        write(name, test::to_wire<T>(std::string(test::text_of(buffer.borrow()))));
    }
    const std::string sample = contents(name);
    const checker::Message type = describe(NO_OBJECT<T>);
    const checker::Image seen = checker::check_image(type, checker::fingerprint(type), sample, test::IS_MARKED<T>);
    EXPECT_THAT(seen.faults.empty(), seen.faults.empty() ? "" : seen.faults[0]);
    const checker::Value content = test::content_of(model);
    EXPECT(seen.content == content);
    // The sample is only worth something with all this in it.
    std::vector<checker::u32> sizes;
    for (const checker::Block& block : seen.free) {
        sizes.push_back(block.bytes);
    }
    const std::size_t blocks = sizes.size();
    sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
    std::printf("%s: %zu bytes, %u of them dead, %zu free blocks in %zu chains, %u blocks with room, signposts for %u maps, "
                "in use for %u\n", name.c_str(), sample.size(), seen.dead, blocks, sizes.size(), seen.roomy, seen.signposts,
                seen.signposts_in_use);
    EXPECT(sizes.size() >= 3 && blocks > sizes.size() && seen.roomy >= 3);
    EXPECT(seen.signposts_in_use >= 3 && seen.signposts > seen.signposts_in_use);

    const std::string received = test::from_wire<T>(sample);
    const std::string packed = test::from_wire<T>(contents("town.packed"));
    receive<Town<Lib>, XLink::trusted>(received, content, packed);
    receive<Town<Marked>, XLink::trusted>(received, content, packed);
    lib::XBuffer<T> refused;
    EXPECT(lib::XReceiver<XLink::untrusted>(received.size()).load(refused, received).code() == XErrc::not_compact);
    go_on<Town<Lib>>(received, model);
    go_on<Town<Marked>>(received, model);
    test::gWhere.clear();
}

// An image with the same content as another library could write it: any order, any room, short texts in blocks of their own, and
// anything in the bytes that say nothing.
void foreign_image() {
    using T = Town<Lib>;
    const std::string name = "town.foreign";
    test::gWhere = name;
    Town<Std> model{};
    for (std::uint32_t step = 0; step != TOWN_STEPS; ++step) {
        change(model, step);
    }
    const checker::Message type = describe(NO_OBJECT<T>);
    const checker::Value content = test::content_of(model);
    if (gWriting) {
        test::Random random(1);
        write(name, checker::AnyImage(type, checker::fingerprint(type), random, false).write(content));
    }
    const std::string sample = contents(name);
    const checker::Image seen = checker::check_image(type, checker::fingerprint(type), sample, false);
    EXPECT_THAT(seen.faults.empty(), seen.faults.empty() ? "" : seen.faults[0]);
    EXPECT(seen.content == content && !seen.free.empty() && seen.signposts_in_use != 0);
    const std::string received = test::from_wire<T>(sample);
    const std::string packed = test::from_wire<T>(contents("town.packed"));
    receive<Town<Lib>, XLink::trusted>(received, content, packed);
    receive<Town<Marked>, XLink::trusted>(received, content, packed);
    go_on<Town<Lib>>(received, model);
    go_on<Town<Marked>>(received, model);
    test::gWhere.clear();
}

void images() {
    Town<Std> model{};
    lib::XBuffer<Town<Lib>> buffer;
    run_town(buffer, model, 0, TOWN_STEPS);
    compact<Town>("town", test::to_wire<Town<Lib>>(test::packed(buffer)), model);
    image<Lib>("town.image");
    image<Marked>("town.marked");
    foreign_image();
}

// ---------------------------------------------------------------- versions of a type

// The program with version T reads the message of another version, changes its name and sends it on.
template <class T, XLink LINK>
void read_as(const std::string& name) {
    test::gWhere = name + " as " + spelled(NO_OBJECT<T>);
    const std::string sample = contents(name);
    const checker::Message mine = describe(NO_OBJECT<T>), newest = describe(NO_OBJECT<Player3<Lib>>);
    const checker::u64 fingerprint = checker::fingerprint(mine);
    const checker::Result seen = checker::check_compact(mine, fingerprint, sample);
    EXPECT_THAT(seen.verdict == checker::Verdict::ok, seen.reason);
    const std::string received = test::from_wire<T>(sample);
    receive<T, LINK>(received, seen.content, received);
    lib::XBuffer<T> buffer;
    EXPECT(lib::XReceiver<LINK>(received.size()).load(buffer, received));
    EXPECT(buffer.edit([](T& player) { player.name = "a name that is much longer than the one before"; }));
    // The newest version finds what it would have found without this detour.
    checker::Value expected = checker::check_compact(newest, fingerprint, sample).content;
    expected.parts[1] = checker::text("a name that is much longer than the one before");
    const checker::Result sent = checker::check_compact(newest, fingerprint, test::to_wire<T>(test::packed(buffer)));
    EXPECT_THAT(sent.verdict == checker::Verdict::ok && sent.content == expected, sent.reason);
    test::gWhere.clear();
}

void versions() {
    compact<Player1>("player1");
    compact<Player2>("player2");
    compact<Player3>("player3");
    for (const char* const name : {"player1.packed", "player2.packed", "player3.packed"}) {
        read_as<Player1<Lib>, XLink::untrusted>(name);
        read_as<Player1<Marked>, XLink::trusted>(name);
        read_as<Player2<Lib>, XLink::untrusted>(name);
        read_as<Player2<Marked>, XLink::trusted>(name);
        read_as<Player3<Lib>, XLink::untrusted>(name);
        read_as<Player3<Marked>, XLink::trusted>(name);
    }
}

// ---------------------------------------------------------------- the handshake

template <class... Ts>
XErrc meet(std::vector<std::string_view>* different = nullptr) {
    return lib::handshake_check<Ts...>(contents("program.hello"), different).code();
}

void handshake() {
    using Town = Town<Lib>;
    const std::string hello = lib::handshake_hello<Player3<Lib>, Town, Move2<Lib>, Hit<Lib>>();
    same("program.hello", hello);
    same("program.txt", spelled(NO_OBJECT<Player3<Lib>>) + "\n" + spelled(NO_OBJECT<Town>) + "\n" +
                            spelled(NO_OBJECT<Move2<Lib>>) + "\n" + spelled(NO_OBJECT<Hit<Lib>>) + "\n");
    EXPECT(meet<Player3<Lib>, Town, Move2<Lib>, Hit<Lib>>() == XErrc::ok);
    EXPECT(meet<Hit<Lib>, Move1<Lib>, Player1<Lib>>() == XErrc::ok);
    EXPECT(meet<Player2<Lib>, Kinds<Lib>>() == XErrc::ok);
    std::vector<std::string_view> different;
    EXPECT(meet<Player2<Lib>, OtherMove<Lib>, Town>(&different) == XErrc::wrong_type);
    EXPECT(different == std::vector<std::string_view>{"sample.Move"});
}

#ifndef XBUFFER_BIG_ENDIAN
// ---------------------------------------------------------------- fixed messages

template <class T>
void read_fixed(const std::string& name) {
    const std::string sample = contents(name);
    const test::Aligned aligned(sample);
    const T* const trusted = lib::view_fixed<XLink::trusted, T>(aligned.bytes());
    const T* const untrusted = lib::view_fixed<XLink::untrusted, T>(aligned.bytes());
    EXPECT(trusted != nullptr && untrusted == trusted);
}

template <template <class> class R>
void fixed(const std::string& name) {
    using T = R<Lib>;
    test::gWhere = name;
    T value{};
    R<Std> model{};
    fill(value);
    fill(model);
    alignas(8) std::array<std::byte, lib::fixed_size<T>> message;
    message.fill(std::byte{0xa5});
    EXPECT(lib::write_fixed(std::span(message), value) == message.size());
    same(name + ".fixed", std::string(test::text_of(message)));
    const checker::Value content = test::content_of(model);
    same_text(name, spelled(NO_OBJECT<T>), content);
    const test::Aligned sample(contents(name + ".fixed"));
    const T* const seen = lib::view_fixed<XLink::untrusted, T>(sample.bytes());
    EXPECT(seen != nullptr && test::content_of(*seen) == content);
    test::gWhere.clear();
}

void fixed_messages() {
    fixed<Hit>("hit");
    fixed<Move1>("move1");
    fixed<Move2>("move2");
    for (const char* const name : {"move1.fixed", "move2.fixed"}) {
        read_fixed<Move1<Lib>>(name);
        read_fixed<Move2<Lib>>(name);
    }
}
#endif

// ---------------------------------------------------------------- deltas

struct Frame {
    const char* what;
    std::uint32_t from, to;      // steps of change()
    bool numbers, empty, whole;
};
constexpr Frame STREAM[] = {
    {"the whole content", 0, 4, false, false, true},
    {"numbers in place, some of them negative", 0, 0, true, false, false},
    {"a larger message, in which many distances change their sign", 4, 5, false, false, false},
    {"another change", 5, 8, false, false, false},
    {"a map that begins to use its signposts", 8, 32, false, false, false},
    {"a smaller message", 0, 0, false, true, false},
    {"nothing", 0, 0, false, false, false},
    {"the whole content again, as another stream", 32, 33, false, false, true},
    {"many places", 33, 40, true, false, false},
};
constexpr std::size_t SECOND_START = 7;
std::string frame_name(std::size_t i) { return "town" + std::to_string(i + 1); }

template <class In>
void change(Town<In>& town, const Frame& frame) {
    for (std::uint32_t step = frame.from; step != frame.to; ++step) {
        change(town, step);
    }
    if (frame.numbers) {
        town.tick += 1;
        for (auto&& entry : town.counts) {
            entry.second = -entry.second - 1;
        }
        for (auto& part : town.parts) {
            part.count = ~part.count;
        }
    }
    if (frame.empty) {
        town.parts.clear();
        town.by_id.clear();
        town.log.resize(2);
    }
}

void write_stream() {
    lib::XBuffer<Town<Lib>> buffer;
    lib::XDeltaSender<Town<Lib>> sender;
    for (std::size_t i = 0; i != std::size(STREAM); ++i) {
        EXPECT(buffer.edit([&](Town<Lib>& town) { change(town, STREAM[i]); }));
        if (STREAM[i].whole) {
            sender.restart();
        }
        std::string bytes;
        EXPECT(sender.next(buffer, bytes));
        write(frame_name(i) + ".delta", bytes);
        write(frame_name(i) + ".packed", test::to_wire<Town<Lib>>(test::packed(buffer)));
    }
}

// The frames as the checker reads them, and that they have what makes the sample worth something.
void look_at_stream() {
    const checker::Message type = describe(NO_OBJECT<Town<Lib>>);
    const checker::u64 fingerprint = checker::fingerprint(type);
    checker::DeltaReader reader(type, fingerprint);
    std::size_t size = 0;
    bool larger = false, smaller = false, signposts = false;
    for (std::size_t i = 0; i != std::size(STREAM); ++i) {
        test::gWhere = frame_name(i);
        const std::string frame = contents(frame_name(i) + ".delta");
        EXPECT(reader.apply(frame) == checker::DeltaReader::Answer::ok);
        const checker::Image seen = checker::check_image(type, fingerprint, reader.image(), false);
        EXPECT_THAT(seen.faults.empty(), seen.faults.empty() ? "" : seen.faults[0]);
        EXPECT(checker::pack(type, fingerprint, seen.content) == contents(frame_name(i) + ".packed"));
        std::printf("%s.delta: %s: %zu bytes, for a message of %zu\n", frame_name(i).c_str(), STREAM[i].what, frame.size(),
                    reader.image().size());
        larger = larger || (i != 0 && !STREAM[i].whole && reader.image().size() > size);
        smaller = smaller || (!STREAM[i].whole && reader.image().size() < size);
        signposts = signposts || seen.signposts_in_use != 0;
        size = reader.image().size();
    }
    test::gWhere.clear();
    EXPECT(larger && smaller && signposts);
    for (const checker::u64 uses : reader.inverting()) {
        EXPECT(uses != 0);
    }
}

template <class In>
void read_stream() {
    using T = Town<In>;
    Town<Std> model{};
    lib::XBuffer<T> buffer, late;
    lib::XDeltaReceiver<T> receiver, late_receiver;
    for (std::size_t i = 0; i != std::size(STREAM); ++i) {
        test::gWhere = frame_name(i);
        change(model, STREAM[i]);
        const std::string frame = contents(frame_name(i) + ".delta");
        const std::string packed = test::from_wire<T>(contents(frame_name(i) + ".packed"));
        EXPECT(receiver.apply(buffer, frame, test::LARGE_LIMIT));
        EXPECT(test::content_in(buffer) == test::content_of(model));
        EXPECT(test::packed(buffer) == packed);
        // One that missed the first frame has to wait for the next whole one.
        if (i != 0) {
            const bool takes = i >= SECOND_START;
            EXPECT(late_receiver.apply(late, frame, test::LARGE_LIMIT).code() == (takes ? XErrc::ok : XErrc::need_whole));
            EXPECT(!takes || test::packed(late) == packed);
        }
    }
    test::gWhere.clear();
    test::verify(buffer, model);
    test::verify(late, model);
}

void deltas() {
    if (gWriting) {
        write_stream();
    }
    look_at_stream();
    read_stream<Lib>();
    read_stream<Marked>();
}

}  // namespace

int main(int argc, char** argv) {
    gWriting = argc == 3 && std::string_view(argv[2]) == "--write";
    if (argc != (gWriting ? 3 : 2)) {
        std::fprintf(stderr, "usage: %s DIRECTORY [--write]\n", argv[0]);
        return 2;
    }
    gDirectory = argv[1];
    compact_messages();
    images();
    versions();
    handshake();
#ifndef XBUFFER_BIG_ENDIAN
    fixed_messages();
#endif
    deltas();
    return test::finish("test_samples");
}
