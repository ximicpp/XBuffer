// ============================================================================
// XBuffer in one file: build, send, receive, change in place, send on.
// The example behind the "Try it online" link in README.md. It includes the
// single-header build (tools/amalgamate.py); the online version includes the
// same file by URL. Builds with C++20, C++23 and C++26.
// ============================================================================

#include "../single_include/xbuffer_single.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <string>

using namespace xbuffer;

struct Task {
    std::uint32_t id{};
    bool done{};
    XString title;
};
XBUFFER_RECORD(Task, id, done, title)

struct Board {
    std::uint64_t version{};
    XVector<Task> tasks;
};
XBUFFER_RECORD(Board, version, tasks)
XBUFFER_REGISTER_SCHEMA_NAME(Board, "example.Board")

static void print(const char* who, XBuffer<Board>& buffer) {
    buffer.read([&](const Board& board) {
        std::cout << who << ": version " << board.version << "\n";
        for (const Task& task : board.tasks)
            std::cout << "  #" << task.id << (task.done ? " [x] " : " [ ] ")
                      << std::string(task.title.view()) << "\n";
    });
}

int main() {
    // 1. Sender: build the state directly in the buffer.
    auto sender = XBuffer<Board>::create(1024);
    auto board = sender.root();
    board.version() = 1;
    for (std::uint32_t id : {1u, 2u}) {
        auto task = board.tasks().emplace_back();
        task.id() = id;
        task.title() = id == 1 ? "Write docs" : "Ship";
    }
    std::string wire;
    sender.save_verified_into(wire);              // the buffer bytes are the message
    std::cout << "sent " << wire.size() << " bytes\n";

    // 2. Receiver: validate the bytes, then use and change them in place,
    //    including growing a string and appending to a vector.
    auto receiver = XBuffer<Board>::load(wire);
    auto received = receiver.root();
    received.tasks()[0].done() = true;
    received.tasks()[1].title() = "Ship the release to every platform";
    auto extra = received.tasks().emplace_back();
    extra.id() = 3;
    extra.title() = "Write the announcement";
    received.version() = 2;
    print("receiver", receiver);

    // 3. Forward the same buffer: no decode, no re-encode.
    std::string forwarded;
    receiver.save_verified_into(forwarded);
    auto next_hop = XBuffer<Board>::load(forwarded);
    print("next hop", next_hop);

    // 4. Bytes that fail validation are refused before anything reads them.
    std::string broken = forwarded.substr(0, forwarded.size() / 2);
    try {
        (void)XBuffer<Board>::load(broken);
        std::cout << "truncated wire accepted (unexpected)\n";
        return 1;
    } catch (const std::exception& e) {
        std::cout << "truncated wire refused: " << e.what() << "\n";
    }
    return 0;
}
