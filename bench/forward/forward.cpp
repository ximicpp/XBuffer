// A server that passes whole messages on, between two others, over TCP: source -> relay -> sink, three processes, and only the
// relay is measured. The source always has more to send, so the relay is always busy, and its processor time per message is what
// one more message costs.
//
//     forward --kind unit|player|region --work pass|route|change --io stream|place [--objects N] [--count N] [--cores 1,2,3]
//             [--clock] [--verify]
//
// Work, for each message:
//     pass     sends the bytes on without a look at them: the price of the sockets, the same for every library
//     route    reads where it lies one field, which says where it goes, and sends the bytes on
//     change   takes it as the new state of one of its N objects, makes a few changes and sends the object on
// With --clock it reads the clock around the calls of the library, which says how much of the time is theirs and makes small
// messages slower. --verify checks every message that arrives behind the relay.
// Input and output:
//     stream   reads as much as has arrived into one block of memory, load() copies out of it, and what goes out is collected
//              until the block is done. Few system calls.
//     place    reads each message into the memory of its object, prepare() and commit(), and sends it from there, borrow(), up to
//              32 of them at once. Fewer copies, but a system call for each message that arrives.
#if !defined(FORWARD_SUBJECT)
#define FORWARD_SUBJECT "subject_new.hpp"
#endif
#include FORWARD_SUBJECT

#include "world.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sched.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

namespace forward {

[[noreturn]] void fail(const char* what) {
    std::fprintf(stderr, "forward: %s failed (%s)\n", what, std::strerror(errno));
    std::exit(1);
}
void need(bool ok, const char* what) {
    if (!ok) [[unlikely]] {
        fail(what);
    }
}

// ---------------------------------------------------------------- frames

struct Frame {
    std::uint32_t bytes;     // of the message behind it, a multiple of 8
    std::uint32_t variant;   // which of the VARIANTS of the source it was
};
inline constexpr std::uint32_t VARIANTS = 64;
inline constexpr int HOPS = 8;   // the servers that a message has come through before
constexpr std::uint64_t seed_of(std::uint32_t variant, int hop) { return variant * std::uint64_t{1000003} + std::uint64_t(hop); }

struct Options {
    std::string kind = "player", work = "change", io = "stream";
    std::uint64_t objects = 8, count = 100000, links = 8;
    int cores[3] = {-1, -1, -1};   // of the source, the relay and the sink
    bool verify = false, clock = false;
};

void run_on(int core) {
    if (core >= 0) {
        cpu_set_t set;
        CPU_ZERO(&set);
        CPU_SET(core, &set);
        need(::sched_setaffinity(0, sizeof(set), &set) == 0, "sched_setaffinity");
    }
}

// ---------------------------------------------------------------- sockets

int listener(std::uint16_t& port) {
    const int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    need(fd >= 0 && ::bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 && ::listen(fd, 64) == 0, "listen");
    socklen_t size = sizeof(address);
    need(::getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size) == 0, "getsockname");
    port = ntohs(address.sin_port);
    return fd;
}
int prepared(int fd) {
    const int one = 1;
    need(fd >= 0 && ::setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)) == 0, "a connection");
    return fd;
}
std::vector<int> connect_to(std::uint16_t port, std::uint64_t count) {
    std::vector<int> result;
    for (std::uint64_t i = 0; i < count; ++i) {
        const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = htons(port);
        need(::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "connect");
        result.push_back(prepared(fd));
    }
    return result;
}
std::vector<int> accept_from(int listening, std::uint64_t count, int flags) {
    std::vector<int> result;
    for (std::uint64_t i = 0; i < count; ++i) {
        result.push_back(prepared(::accept4(listening, nullptr, nullptr, flags)));
    }
    return result;
}

// Memory that messages can be read in: it starts at a multiple of 64 and is not cleared.
class Block {
public:
    explicit Block(std::size_t bytes) : mData(static_cast<std::byte*>(::operator new(bytes, std::align_val_t{64}))), mSize(bytes) {}
    Block(Block&& other) noexcept : mData(std::exchange(other.mData, nullptr)), mSize(other.mSize) {}
    ~Block() {
        if (mData != nullptr) {
            ::operator delete(mData, std::align_val_t{64});
        }
    }
    std::byte* data() const { return mData; }
    std::size_t size() const { return mSize; }

private:
    std::byte* mData;
    std::size_t mSize;
};

// ---------------------------------------------------------------- the messages of the source

// Each variant as it leaves its last server, and what it says.
template <class Kind>
std::vector<std::vector<std::byte>> make_images() {
    std::vector<std::vector<std::byte>> result;
    for (std::uint32_t variant = 0; variant < VARIANTS; ++variant) {
        const typename Kind::Plain content = Kind::make(seed_of(variant, 1000));
        Object<typename Kind::Wire> object;
        need(object.change([&](auto& in, auto& root) { Kind::copy(in, root, content); }), "the first change");
        std::vector<std::byte> image;
        for (int hop = 0; hop < HOPS; ++hop) {
            const Bytes bytes = object.image();
            image.assign(bytes.begin(), bytes.end());
            need(object.load(image), "load");
            need(object.change([&](auto& in, auto& root) { Kind::change(in, root, seed_of(variant, hop)); }), "a change");
        }
        const Bytes bytes = object.image();
        result.emplace_back(bytes.begin(), bytes.end());
        need(bytes.size() % 8 == 0, "a size");
    }
    return result;
}
template <class Kind>
std::vector<std::uint64_t> make_digests(bool changed) {
    std::vector<std::uint64_t> result;
    for (std::uint32_t variant = 0; variant < VARIANTS; ++variant) {
        typename Kind::Plain content = Kind::make(seed_of(variant, 1000));
        for (int hop = 0; hop < HOPS + int(changed); ++hop) {
            Kind::change(slg::direct, content, seed_of(variant, hop));
        }
        Digest digest;
        Kind::digest(digest, slg::direct, std::as_const(content));
        result.push_back(digest.h);
    }
    return result;
}

// ---------------------------------------------------------------- the server in front

// Sends until the relay hangs up. Every link has its own place in the same endless row of messages.
template <class Kind>
[[noreturn]] void run_source(const Options& options, std::uint16_t relay) {
    run_on(options.cores[0]);
    const std::vector<int> links = connect_to(relay, options.links);
    std::vector<std::byte> tape;
    for (std::uint32_t variant = 0; const std::vector<std::byte>& image : make_images<Kind>()) {
        const Frame frame{static_cast<std::uint32_t>(image.size()), variant++};
        const std::byte* const head = reinterpret_cast<const std::byte*>(&frame);
        tape.insert(tape.end(), head, head + sizeof(frame));
        tape.insert(tape.end(), image.begin(), image.end());
    }
    const std::size_t once = tape.size();
    while (tape.size() < (std::size_t{1} << 18)) {
        tape.insert(tape.end(), tape.begin(), tape.begin() + std::ptrdiff_t(once));
    }
    std::vector<std::size_t> places(links.size());
    for (;;) {
        for (std::size_t i = 0; i < links.size(); ++i) {
            const std::size_t bytes = std::min<std::size_t>(tape.size() - places[i], std::size_t{1} << 17);
            const ssize_t sent = ::send(links[i], tape.data() + places[i], bytes, MSG_NOSIGNAL);
            if (sent < 0) {
                need(errno == EPIPE || errno == ECONNRESET, "send of the source");
                std::exit(0);
            }
            places[i] = (places[i] + std::size_t(sent)) % tape.size();
        }
    }
}

// ---------------------------------------------------------------- the server behind

// Drops what arrives, without a copy, or checks every message against the same change of std containers.
template <class Kind>
[[noreturn]] void run_sink(const Options& options, int listening) {
    run_on(options.cores[2]);
    std::vector<int> links = accept_from(listening, options.links, 0);
    const std::vector<std::uint64_t> digests = options.verify ? make_digests<Kind>(options.work == "change") : std::vector<std::uint64_t>();
    std::vector<std::vector<std::byte>> received(links.size());
    std::uint64_t good = 0;
    std::vector<pollfd> polled;
    for (const int fd : links) {
        polled.push_back({fd, POLLIN, 0});
    }
    Block block(std::size_t{1} << 20);
    for (std::size_t open = links.size(); open != 0;) {
        need(::poll(polled.data(), polled.size(), -1) >= 0, "poll");
        for (std::size_t i = 0; i < polled.size(); ++i) {
            if (polled[i].revents == 0) {
                continue;
            }
            const ssize_t got = ::recv(polled[i].fd, block.data(), block.size(), options.verify ? 0 : MSG_TRUNC);
            need(got >= 0, "recv of the sink");
            if (got == 0) {
                polled[i].fd = -1;
                need(received[i].empty(), "the end of a link");
                --open;
                continue;
            }
            if (!options.verify) {
                continue;
            }
            std::vector<std::byte>& bytes = received[i];
            bytes.insert(bytes.end(), block.data(), block.data() + got);
            std::size_t at = 0;
            Frame frame;
            while (bytes.size() - at >= sizeof(frame)) {
                std::memcpy(&frame, bytes.data() + at, sizeof(frame));
                if (bytes.size() - at - sizeof(frame) < frame.bytes) {
                    break;
                }
                Digest digest;
                need(look<typename Kind::Wire>(Bytes(bytes.data() + at + sizeof(frame), frame.bytes),
                                               [&](auto& in, const auto& root) { Kind::digest(digest, in, root); }),
                     "view of the sink");
                errno = 0;
                need(digest.h == digests[frame.variant], "the content of a message");
                ++good;
                at += sizeof(frame) + frame.bytes;
            }
            bytes.erase(bytes.begin(), bytes.begin() + std::ptrdiff_t(at));
        }
    }
    if (options.verify) {
        std::printf("%s %s %s: %llu messages, all as they have to be\n", options.kind.c_str(), options.work.c_str(),
                    options.io.c_str(), static_cast<unsigned long long>(good));
    }
    std::exit(options.verify && good < options.count ? 1 : 0);
}

// ---------------------------------------------------------------- the relay

// What waits for a link to the next server.
class Out {
public:
    explicit Out(int fd) : mFd(fd) {}

    // A copy, which goes out with others.
    void add(const Frame& frame, Bytes message) {
        const std::byte* const head = reinterpret_cast<const std::byte*>(&frame);
        mCopied.insert(mCopied.end(), head, head + sizeof(frame));
        mCopied.insert(mCopied.end(), message.begin(), message.end());
        if (mCopied.size() >= FULL) {
            flush();
        }
    }
    // Without a copy: the message stays where it is until flush().
    void lend(const Frame& frame, Bytes message) {
        mFrames[mLent] = frame;
        mParts[2 * mLent] = {&mFrames[mLent], sizeof(frame)};
        mParts[2 * mLent + 1] = {const_cast<std::byte*>(message.data()), message.size()};
        if (++mLent == MANY) {
            flush();
        }
    }
    std::size_t lent() const { return mLent; }

    void flush() {
        if (!mCopied.empty()) {
            iovec all{mCopied.data(), mCopied.size()};
            send_all(&all, 1);
            mCopied.clear();
        }
        if (mLent != 0) {
            send_all(mParts, 2 * mLent);
            mLent = 0;
        }
    }

private:
    static constexpr std::size_t FULL = std::size_t{1} << 18, MANY = 32;

    // If the next server is behind, the relay waits for it too: it has nothing else to do.
    void send_all(iovec* part, std::size_t count) {
        while (count != 0) {
            msghdr header{};
            header.msg_iov = part;
            header.msg_iovlen = count;
            const ssize_t sent = ::sendmsg(mFd, &header, MSG_DONTWAIT | MSG_NOSIGNAL);
            if (sent < 0) {
                need(errno == EAGAIN, "sendmsg");
                pollfd polled{mFd, POLLOUT, 0};
                need(::poll(&polled, 1, -1) == 1, "poll");
                continue;
            }
            std::size_t done = std::size_t(sent);
            for (; count != 0 && done >= part->iov_len; ++part, --count) {
                done -= part->iov_len;
            }
            if (count != 0) {
                part->iov_base = static_cast<std::byte*>(part->iov_base) + done;
                part->iov_len -= done;
            }
        }
    }

    int mFd;
    std::vector<std::byte> mCopied;
    std::size_t mLent = 0;
    Frame mFrames[MANY];
    iovec mParts[2 * MANY];
};

double seconds_now() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
struct Usage {
    double user, system, wall;
    static Usage now() {
        rusage used;
        need(::getrusage(RUSAGE_SELF, &used) == 0, "getrusage");
        const auto seconds = [](const timeval& time) { return double(time.tv_sec) + double(time.tv_usec) * 1e-6; };
        return {seconds(used.ru_utime), seconds(used.ru_stime), seconds_now()};
    }
};
// VmRSS or VmHWM of this process.
long memory_kb(const char* what) {
    std::unique_ptr<FILE, int (*)(FILE*)> file(std::fopen("/proc/self/status", "r"), std::fclose);
    char line[256];
    long result = 0;
    while (file && std::fgets(line, sizeof(line), file.get()) != nullptr) {
        if (std::strncmp(line, what, std::strlen(what)) == 0) {
            result = std::atol(line + std::strlen(what) + 1);
        }
    }
    return result;
}

enum class Work { pass, route, change };

template <class Kind, Work WORK>
class Relay {
    using Wire = typename Kind::Wire;

public:
    Relay(const Options& options, const std::vector<int>& from, const std::vector<int>& to)
        : mOptions(options), mStart(memory_kb("VmRSS")), mObjects(WORK == Work::change ? options.objects : 0), mTaken(from.size()), mFrom(from) {
        for (const int fd : to) {
            mTo.emplace_back(fd);
        }
        // Every object has had a message before the clock starts.
        mWarm = std::max<std::uint64_t>(mObjects.size() * 2, options.count / 8);
    }

    void run() {
        mOptions.io == "place" ? run_in_place() : run_stream();
        const Usage end = Usage::now();
        for (Out& out : mTo) {
            out.flush();
        }
        if (!mOptions.verify) {
            const double messages = double(mCount - mWarm);
            std::printf("{\"kind\":\"%s\",\"work\":\"%s\",\"io\":\"%s\",\"objects\":%llu,\"messages\":%.0f,\"cpu_ns\":%.1f,"
                        "\"receive_ns\":%.1f,\"change_ns\":%.1f,\"image_ns\":%.1f,\"wall_ns\":%.1f,\"in_bytes\":%.1f,\"out_bytes\":%.1f,\"objects_kb\":%ld,\"peak_kb\":%ld}\n",
                        mOptions.kind.c_str(), mOptions.work.c_str(), mOptions.io.c_str(),
                        static_cast<unsigned long long>(mObjects.size()), messages,
                        (end.user + end.system - mBegin.user - mBegin.system) / messages * 1e9, mReceive / messages * 1e9,
                        mChange / messages * 1e9, mImage / messages * 1e9, (end.wall - mBegin.wall) / messages * 1e9,
                        double(mIn) / messages, double(mOut) / messages, memory_kb("VmRSS") - mStart, memory_kb("VmHWM"));
        }
    }

private:
    bool is_done() const { return mCount >= mWarm + mOptions.count; }
    void count_one(std::size_t in, std::size_t out) {
        if (mCount == mWarm) [[unlikely]] {
            mBegin = Usage::now();
            mIn = mOut = 0;
            mReceive = mChange = mImage = 0;
        }
        ++mCount;
        mIn += in;
        mOut += out;
    }
    // Every link has its share of the objects, and uses them in an order that no processor foresees.
    Object<Wire>& next_object(std::size_t link) {
        const std::size_t share = mObjects.size() / mFrom.size();
        return mObjects[link + mFrom.size() * (mTaken[link]++ * 7919 % share)];
    }
    // With --clock: the time since the last call goes to this part.
    void clock(double* part) {
        if (mOptions.clock) {
            const double now = seconds_now();
            if (part != nullptr) {
                *part += now - mLast;
            }
            mLast = now;
        }
    }
    Out& link_of(Bytes message) {
        std::uint64_t to = 0;
        clock(nullptr);
        need(look<Wire>(message, [&](auto&, const auto& root) { to = Kind::goes_to(root); }), "view");
        clock(&mReceive);
        return mTo[to % mTo.size()];
    }
    // `receive` brings the message into the object. Then a few changes, and the image to send.
    template <class F>
    Bytes through(Object<Wire>& object, const Frame& frame, F&& receive) {
        clock(nullptr);
        need(receive(), "to receive");
        clock(&mReceive);
        need(object.change([&](auto& in, auto& root) { Kind::change(in, root, seed_of(frame.variant, HOPS)); }), "a change");
        clock(&mChange);
        const Bytes image = object.image();
        clock(&mImage);
        return image;
    }

    std::vector<int> wait(int epoll) {
        epoll_event events[64];
        const int count = ::epoll_wait(epoll, events, 64, -1);
        need(count > 0, "epoll_wait");
        std::vector<int> result;
        for (int i = 0; i < count; ++i) {
            result.push_back(events[i].data.fd);
        }
        return result;
    }
    int watch() {
        const int epoll = ::epoll_create1(EPOLL_CLOEXEC);
        for (std::size_t i = 0; i < mFrom.size(); ++i) {
            epoll_event event{};
            event.events = EPOLLIN;
            event.data.fd = int(i);
            need(::epoll_ctl(epoll, EPOLL_CTL_ADD, mFrom[i], &event) == 0, "epoll_ctl");
        }
        return epoll;
    }

    // ------------------------------------------------ stream

    void run_stream() {
        struct Link {
            Block block{std::size_t{1} << 18};
            std::size_t begin = 0, end = 0;
        };
        std::vector<Link> links(mFrom.size());
        const int epoll = watch();
        while (!is_done()) {
            for (const int i : wait(epoll)) {
                Link& link = links[std::size_t(i)];
                const ssize_t got = ::recv(mFrom[std::size_t(i)], link.block.data() + link.end, link.block.size() - link.end, MSG_DONTWAIT);
                if (got < 0 && errno == EAGAIN) {
                    continue;
                }
                need(got > 0, "recv");
                link.end += std::size_t(got);
                Frame frame;
                while (link.end - link.begin >= sizeof(frame) && !is_done()) {
                    std::memcpy(&frame, link.block.data() + link.begin, sizeof(frame));
                    if (link.end - link.begin - sizeof(frame) < frame.bytes) {
                        need(sizeof(frame) + frame.bytes <= link.block.size(), "a frame");
                        break;
                    }
                    pass_on(std::size_t(i), frame, Bytes(link.block.data() + link.begin + sizeof(frame), frame.bytes));
                    link.begin += sizeof(frame) + frame.bytes;
                }
                // The part of a message that has arrived goes to the front, unless there is much room behind it.
                if (link.begin == link.end) {
                    link.begin = link.end = 0;
                } else if (link.block.size() - link.end < link.block.size() / 2) {
                    std::memmove(link.block.data(), link.block.data() + link.begin, link.end - link.begin);
                    link.end -= link.begin;
                    link.begin = 0;
                }
            }
            for (Out& out : mTo) {
                out.flush();
            }
        }
    }
    void pass_on(std::size_t link, Frame frame, Bytes message) {
        if constexpr (WORK == Work::change) {
            Object<Wire>& object = next_object(link);
            const Bytes image = through(object, frame, [&] { return object.load(message); });
            frame.bytes = static_cast<std::uint32_t>(image.size());
            mTo[link].add(frame, image);
            count_one(message.size(), image.size());
        } else {
            (WORK == Work::route ? link_of(message) : mTo[link]).add(frame, message);
            count_one(message.size(), message.size());
        }
    }

    // ------------------------------------------------ in place

    struct Place {
        Frame frame{};
        std::size_t of_frame = 0, of_message = 0;   // what has arrived
        Object<Wire>* object = nullptr;
        typename Object<Wire>::Incoming incoming{};
        std::byte* message = nullptr;               // null until the frame says how large it is
        Block block{WORK == Work::change ? 0 : std::size_t{1} << 18};
    };
    void run_in_place() {
        std::vector<Place> links(mFrom.size());
        const int epoll = watch();
        while (!is_done()) {
            for (const int i : wait(epoll)) {
                Place& link = links[std::size_t(i)];
                // Not everything at once, or the others wait for long.
                for (int turn = 0; turn < 16 && !is_done(); ++turn) {
                    // The rest of this message, and the frame of the next one.
                    Frame next{};
                    iovec parts[2];
                    int count = 0;
                    const std::size_t rest = link.message != nullptr ? link.frame.bytes - link.of_message : 0;
                    if (link.message != nullptr) {
                        parts[count++] = {link.message + link.of_message, rest};
                        parts[count++] = {&next, sizeof(next)};
                    } else {
                        parts[count++] = {reinterpret_cast<std::byte*>(&link.frame) + link.of_frame, sizeof(Frame) - link.of_frame};
                    }
                    msghdr header{};
                    header.msg_iov = parts;
                    header.msg_iovlen = std::size_t(count);
                    const ssize_t received = ::recvmsg(mFrom[std::size_t(i)], &header, MSG_DONTWAIT);
                    if (received < 0 && errno == EAGAIN) {
                        break;
                    }
                    need(received > 0, "recvmsg");
                    const std::size_t got = std::size_t(received);
                    if (link.message == nullptr) {
                        link.of_frame += got;
                    } else if (got < rest) {
                        link.of_message += got;
                        break;   // no more is there
                    } else {
                        send_from_place(std::size_t(i), link);
                        link.frame = next;
                        link.of_frame = got - rest;
                        link.message = nullptr;
                    }
                    if (link.of_frame == sizeof(Frame)) {
                        link.of_message = 0;
                        if constexpr (WORK == Work::change) {
                            // An object that is still lent must not change.
                            if (mTo[std::size_t(i)].lent() >= mObjects.size() / mFrom.size()) {
                                mTo[std::size_t(i)].flush();
                            }
                            link.object = &next_object(std::size_t(i));
                            link.message = link.object->prepare(link.incoming, link.frame.bytes);
                            need(link.message != nullptr, "prepare");
                        } else {
                            need(link.frame.bytes <= link.block.size(), "a frame");
                            link.message = link.block.data();
                        }
                    }
                }
            }
            for (Out& out : mTo) {
                out.flush();
            }
        }
    }
    void send_from_place(std::size_t link, Place& from) {
        Frame frame = from.frame;
        const std::size_t bytes = frame.bytes;
        if constexpr (WORK == Work::change) {
            const Bytes image = through(*from.object, frame, [&] { return from.object->commit(from.incoming); });
            frame.bytes = static_cast<std::uint32_t>(image.size());
            mTo[link].lend(frame, image);
        } else {
            const Bytes whole(from.message, bytes);
            Out& out = WORK == Work::route ? link_of(whole) : mTo[link];
            out.lend(frame, whole);
            out.flush();   // the next message comes to the same place
        }
        count_one(bytes, frame.bytes);
    }

    const Options& mOptions;
    long mStart;   // memory of the program without objects
    std::vector<Object<Wire>> mObjects;
    std::vector<std::uint64_t> mTaken;   // by each link
    const std::vector<int>& mFrom;
    std::vector<Out> mTo;
    std::uint64_t mWarm, mCount = 0, mIn = 0, mOut = 0;
    double mReceive = 0, mChange = 0, mImage = 0, mLast = 0;
    Usage mBegin{};
};

template <class Kind>
[[noreturn]] void run_relay(const Options& options, int listening, std::uint16_t sink) {
    run_on(options.cores[1]);
    const std::vector<int> to = connect_to(sink, options.links);
    const std::vector<int> from = accept_from(listening, options.links, 0);
    if (options.work == "pass") {
        Relay<Kind, Work::pass>(options, from, to).run();
    } else if (options.work == "route") {
        Relay<Kind, Work::route>(options, from, to).run();
    } else {
        Relay<Kind, Work::change>(options, from, to).run();
    }
    std::exit(0);
}

template <class Kind>
int run(const Options& options) {
    std::uint16_t relay = 0, sink = 0;
    const int to_relay = listener(relay), to_sink = listener(sink);
    std::fflush(nullptr);
    std::vector<pid_t> children;
    const auto start = [&](auto&& program) {
        const pid_t child = ::fork();
        need(child >= 0, "fork");
        if (child == 0) {
            ::prctl(PR_SET_PDEATHSIG, SIGKILL);
            program();
        }
        children.push_back(child);
    };
    start([&] { run_sink<Kind>(options, to_sink); });
    start([&] { run_relay<Kind>(options, to_relay, sink); });
    start([&] { run_source<Kind>(options, relay); });
    ::close(to_relay);
    ::close(to_sink);
    int result = 0;
    for (std::size_t i = 0; i < children.size(); ++i) {
        int status = 0;
        const pid_t child = ::wait(&status);
        need(child > 0, "wait");
        if (status != 0 && result == 0) {
            result = 1;   // the others would wait for this one
            for (const pid_t other : children) {
                if (other != child) {
                    ::kill(other, SIGKILL);
                }
            }
        }
    }
    return result;
}

}  // namespace forward

int main(int count, char** arguments) {
    forward::Options options;
    for (int i = 1; i < count; ++i) {
        const std::string_view name = arguments[i];
        if (name == "--verify" || name == "--clock") {
            (name == "--verify" ? options.verify : options.clock) = true;
            continue;
        }
        const char* const value = i + 1 < count ? arguments[++i] : "";
        if (name == "--kind") {
            options.kind = value;
        } else if (name == "--work") {
            options.work = value;
        } else if (name == "--io") {
            options.io = value;
        } else if (name == "--objects") {
            options.objects = std::strtoull(value, nullptr, 10);
        } else if (name == "--count") {
            options.count = std::strtoull(value, nullptr, 10);
        } else if (name != "--cores" || std::sscanf(value, "%d,%d,%d", &options.cores[0], &options.cores[1], &options.cores[2]) != 3) {
            std::fprintf(stderr, "forward: what is %s?\n", arguments[i]);
            return 2;
        }
    }
    options.objects = std::max<std::uint64_t>(options.objects / options.links, 1) * options.links;
    if (options.kind == "unit") {
        return forward::run<forward::UnitKind>(options);
    }
    return options.kind == "region" ? forward::run<forward::RegionKind>(options) : forward::run<forward::PlayerKind>(options);
}
