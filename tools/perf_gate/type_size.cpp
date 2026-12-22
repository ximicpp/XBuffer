// Code size probe (tools/perf_gate/type_size.py): independent small messages, each
// created, edited through proxies, sent and received. Compiled only, never run.
#include "xbuffer.hpp"

#include <cstdint>
#include <string>

using namespace xbuffer;

#define XB_MESSAGE(K)                                                              \
    struct Item##K {                                                               \
        std::int32_t a, b;                                                         \
    };                                                                             \
    XBUFFER_RECORD(Item##K, a, b)                                                  \
    struct Message##K {                                                            \
        std::int32_t id;                                                           \
        XString name;                                                              \
        XVector<std::int32_t> scores;                                              \
        XMap<std::int32_t, std::int32_t> counts;                                   \
        XVector<Item##K> items;                                                    \
    };                                                                             \
    XBUFFER_RECORD(Message##K, id, name, scores, counts, items)                    \
    XBUFFER_REGISTER_SCHEMA_NAME(Message##K, "type_size.Message" #K)               \
    XBuffer<Message##K> make##K() { return XBuffer<Message##K>::create(1024); }    \
    XBuffer<Message##K> receive##K(const std::string& wire) {                      \
        return XBuffer<Message##K>::load(wire);                                    \
    }                                                                              \
    void send##K(XBuffer<Message##K>& buffer, std::string& wire) {                 \
        buffer.save_verified_into(wire);                                           \
    }                                                                              \
    long edit##K(XBuffer<Message##K>& buffer) {                                    \
        auto message = buffer.root();                                              \
        message.id() += 1;                                                         \
        message.name() = "abcdefghijklmnop";                                       \
        message.scores().push_back(3);                                             \
        message.counts()[message.id()] = 2;                                        \
        auto item = message.items().emplace_back();                                \
        item.a() = 4;                                                              \
        long sum = message.id();                                                   \
        for (auto score : message.scores()) sum += score;                          \
        for (auto each : message.items()) sum += each.a();                         \
        return sum;                                                                \
    }

XB_MESSAGE(1)
#if XB_MESSAGES == 3
XB_MESSAGE(2)
XB_MESSAGE(3)
#endif
