// What both demos share: processes, sockets that carry whole messages, and the same game in the standard library, which says
// what the character has to be at the end.
#pragma once

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace demo {

inline void need(bool fine, const char* what) {
    if (!fine) {
        std::fprintf(stderr, "failed: %s\n", what);
        std::exit(1);
    }
}

// One end of a connection. Every message goes behind its length.
class Socket {
public:
    explicit Socket(int file = -1) : mFile(file) {}
    void send(std::string_view message) const {
        const std::uint64_t size = message.size();
        all(::write, std::span(reinterpret_cast<const char*>(&size), sizeof(size)));
        all(::write, std::span(message));
    }
    std::uint64_t length() const {   // of the next message
        std::uint64_t size = 0;
        all(::read, std::span(reinterpret_cast<char*>(&size), sizeof(size)));
        return size;
    }
    void read(std::span<char> to) const { all(::read, to); }
    std::string receive() const {
        std::string message(length(), '\0');
        read(message);
        return message;
    }

private:
    template <class F, class T>
    void all(F f, std::span<T> bytes) const {
        while (!bytes.empty()) {
            const auto n = f(mFile, bytes.data(), bytes.size());
            need(n > 0, "the connection");
            bytes = bytes.subspan(static_cast<std::size_t>(n));
        }
    }
    int mFile;
};
struct Connection {
    Socket left, right;
    Connection() {
        int files[2];
        need(::socketpair(AF_UNIX, SOCK_STREAM, 0, files) == 0, "socketpair");
        left = Socket(files[0]);
        right = Socket(files[1]);
    }
};
template <class F>
pid_t process(F run) {
    std::fflush(nullptr);
    const pid_t child = ::fork();
    if (child == 0) {
        run();
        std::fflush(nullptr);
        ::_exit(0);
    }
    return child;
}
inline int finish(std::initializer_list<pid_t> children) {
    int failed = 0;
    for (std::size_t i = 0; i != children.size(); ++i) {
        int status = 0;
        ::wait(&status);
        failed += !WIFEXITED(status) || WEXITSTATUS(status) != 0;
    }
    return failed;
}

// The time that a server spends on a character, without the socket.
class Watch {
public:
    void start() { mStart = Clock::now(); }
    void stop() { mSum += Clock::now() - mStart; ++mCount; }
    double nanoseconds() const { return std::chrono::duration<double, std::nano>(mSum).count() / static_cast<double>(mCount); }

private:
    using Clock = std::chrono::steady_clock;
    Clock::time_point mStart{};
    Clock::duration mSum{};
    std::uint64_t mCount = 0;
};

// ---------------------------------------------------------------- the game

constexpr std::uint32_t MOVES = 20000;   // between the two servers

struct PlainItem {
    std::int32_t count = 0;
    std::string name;
    std::vector<float> affixes;
};
struct PlainHero {
    std::uint32_t level = 1;
    std::string name = "Ada";
    std::map<std::uint32_t, PlainItem> bag;
    std::vector<std::vector<std::uint32_t>> quests;
};
inline std::string potion(std::uint32_t turn) { return "Potion of turn " + std::to_string(turn); }

inline PlainHero expected() {
    PlainHero hero;
    for (std::uint32_t i = 0; i != 30; ++i) {
        hero.bag[1000 + i] = {1, i % 2 == 0 ? "Sword" : "A shield with a long name", {1.0f, float(i)}};
    }
    hero.quests.resize(5);
    for (std::uint32_t turn = 0; turn != MOVES; ++turn) {
        hero.level += 1;
        hero.bag[1000 + turn % 30].count += 1;
        hero.bag[5000 + turn] = {1, potion(turn), {0.5f, 1.5f, 2.5f}};
        hero.bag.erase(5000 + turn - 8);
        auto& progress = hero.quests[turn % 5];
        if (progress.size() == 10) {
            progress.clear();
        }
        progress.push_back(turn);
    }
    hero.bag.erase(1003);   // the order of the player
    return hero;
}

class Sum {
public:
    void add(std::uint64_t x) { mSum = (mSum ^ x) * 1099511628211u; }
    void add(std::string_view s) {
        for (const char c : s) {
            add(static_cast<unsigned char>(c));
        }
    }
    std::uint64_t value() const { return mSum; }

private:
    std::uint64_t mSum = 14695981039346656037u;
};
inline std::uint64_t sum_of(const PlainHero& hero) {
    Sum sum;
    sum.add(hero.level);
    sum.add(hero.name);
    for (const auto& [id, item] : hero.bag) {
        sum.add(id);
        sum.add(static_cast<std::uint64_t>(item.count));
        sum.add(item.name);
        for (const float a : item.affixes) {
            sum.add(static_cast<std::uint64_t>(a * 2));
        }
    }
    for (const auto& progress : hero.quests) {
        for (const std::uint32_t x : progress) {
            sum.add(x);
        }
    }
    return sum.value();
}

}  // namespace demo
