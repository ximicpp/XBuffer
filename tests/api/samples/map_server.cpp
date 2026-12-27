// A server that owns the pieces of a map and hands them to other servers and to viewers: a pool of buffers that messages
// arrive in, many borrowed images in one system call, a map with a record as its key, a projection for viewers, and fixed
// messages for the small updates. It is compiled, not linked.
#include <xbuffer/ext/delta.hpp>
#include <xbuffer/ext/fixed.hpp>
#include <xbuffer/ext/transact.hpp>
#include <xbuffer/xbuffer.hpp>

#include <algorithm>
#include <array>
#include <compare>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace xbuffer;

namespace atlas {

struct Cell {
    std::int32_t column;
    std::int32_t row;
    auto operator<=>(const Cell&) const = default;
};

struct Weather {
    float wind;
    float rain;
};

struct Marker {
    std::uint32_t id;
    std::uint32_t icon;
    XString label;
    XOptional<std::uint32_t> expires;
};

struct Tile {
    std::uint32_t terrain;
    std::uint32_t version;
    XVector<Marker> markers;
    std::array<XString, 2> captions;
};

struct Region {
    std::uint64_t region_id;
    std::uint32_t owner_server;
    std::uint32_t version;
    Weather weather;
    XMap<Cell, Tile> tiles;
    XMap<XString, XVector<double>> statistics;
    XVector<XVector<std::uint16_t>> heights;
};

// What viewers see of a region.
struct RegionView {
    std::uint64_t region_id;
    Weather weather;
    XVector<Marker> markers;
    std::uint32_t reserved;  // no padding in a message for players
};

struct WeatherUpdate {
    std::uint64_t region_id;
    Weather weather;
    XOptional<std::uint32_t> until;
    std::uint32_t version;
    std::uint32_t reserved;
};

}  // namespace atlas

XBUFFER_RECORD(atlas::Cell, column, row)
XBUFFER_RECORD(atlas::Weather, wind, rain)
XBUFFER_RECORD(atlas::Marker, id, icon, label, expires)
XBUFFER_RECORD(atlas::Tile, terrain, version, markers, captions)
XBUFFER_RECORD(atlas::Region, region_id, owner_server, version, weather, tiles, statistics, heights)
XBUFFER_RECORD(atlas::RegionView, region_id, weather, markers, reserved)
XBUFFER_RECORD(atlas::WeatherUpdate, region_id, weather, until, version, reserved)
XBUFFER_MESSAGE(atlas::Region, "atlas.Region")
XBUFFER_CLIENT_MESSAGE(atlas::RegionView, "atlas.RegionView")
XBUFFER_CLIENT_MESSAGE(atlas::WeatherUpdate, "atlas.WeatherUpdate")

namespace map_server_sample {

using atlas::Cell;
using atlas::Marker;
using atlas::Region;
using atlas::RegionView;
using atlas::Tile;
using atlas::WeatherUpdate;

constexpr std::size_t REGION_LIMIT = 256 << 10;
constexpr std::size_t MESSAGE_LIMIT = 2 << 20;
const XReceiver<XLink::trusted> PEER(MESSAGE_LIMIT);

// Memory for the messages to come. Its owner changes with every message, so buffers move all the time.
class Pool {
public:
    explicit Pool(std::size_t count) {
        for (std::size_t i = 0; i != count; ++i) {
            mFree.emplace_back(REGION_LIMIT);
        }
    }

    XBuffer<Region> take() {
        if (mFree.empty()) {
            return XBuffer<Region>(REGION_LIMIT);
        }
        XBuffer<Region> buffer = std::move(mFree.back());
        mFree.pop_back();
        return buffer;
    }
    void give(XBuffer<Region>&& buffer) {
        if (buffer.memory_bytes() <= 1 << 20 && buffer.clear()) {
            mFree.push_back(std::move(buffer));
        }
    }

private:
    std::vector<XBuffer<Region>> mFree;
};

// A decoder writes the message where it will stay; only afterwards is its size known.
std::optional<XBuffer<Region>> receive(Pool& pool, std::string_view packed,
                                       std::size_t (*decode)(std::string_view, std::byte*, std::size_t)) {
    XBuffer<Region> region = pool.take();
    XIncoming incoming = PEER.prepare(region, 16 << 10);
    if (!incoming) {
        return std::nullopt;
    }
    const std::size_t actual = decode(packed, incoming.data(), incoming.size());
    if (actual > incoming.size() || !incoming.commit(region, actual)) {
        pool.give(std::move(region));
        return std::nullopt;
    }
    return region;
}

// Bytes that come in with several calls of the network library.
struct Arriving {
    XIncoming<Region> memory;
    std::size_t have = 0;

    bool add(std::span<const std::byte> piece, XBuffer<Region>& target) {
        const std::size_t count = std::min(piece.size(), memory.size() - have);
        std::copy_n(piece.data(), count, memory.data() + have);
        have += count;
        return have == memory.size() && memory.commit(target);
    }
};

Arriving announce(Pool& pool, std::size_t bytes) {
    XBuffer<Region> memory = pool.take();
    return {PEER.prepare(memory, bytes)};
}

// Images of many regions in one system call. The wires are valid until one of the regions is changed.
std::size_t send_all(std::span<XBuffer<Region>> regions, std::vector<XWire>& wires,
                     std::size_t (*write)(std::span<const XWire>)) {
    wires.clear();
    for (XBuffer<Region>& region : regions) {
        XWire wire = region.borrow();
        if (wire) {
            wires.push_back(wire);
        }
    }
    return write(wires);
}

// Read without a copy in the receive buffer.
std::optional<std::uint32_t> version_of(XBytes message) {
    const XView<Region> region = PEER.view<Region>(message);
    return region ? std::optional(region->version) : std::nullopt;
}

bool copy(XBuffer<Region>& spare, const XBuffer<Region>& live) {
    return bool(spare.copy_from(live));
}

void place(XBuffer<Region>& region, Cell cell, std::uint32_t id, std::string_view label) {
    const XStatus status = region.edit([&](Region& r) {
        Tile& tile = r.tiles[cell];
        ++tile.version;
        ++r.version;
        for (Marker& marker : tile.markers) {
            if (marker.id == id) {
                marker.label = label;
                marker.expires.reset();
                return;
            }
        }
        tile.markers.reserve(tile.markers.size() + 1);
        Marker& marker = tile.markers.emplace_back();
        marker.id = id;
        marker.label = label;
        marker.expires = 600;
        tile.captions[0] = marker.label;
    });
    if (!status.applied()) {
        (void)region.reserve(4096);
    }
}

// The count comes from another program.
bool set_heights(XBuffer<Region>& region, std::uint32_t rows, std::span<const std::uint16_t> values) {
    return bool(transact(region, [&](const Region& r, XWriter& w) {
        XVector<XVector<std::uint16_t>>& heights = w.write(r.heights);
        if (rows == 0 || values.size() % rows != 0 || !heights.try_resize(rows)) {
            return false;
        }
        const std::size_t width = values.size() / rows;
        for (std::size_t row = 0; row != rows; ++row) {
            heights[row].assign(values.subspan(row * width, width));
        }
        return true;
    }));
}

// Kept whole or not at all, whatever the size of the region.
bool move_marker(XBuffer<Region>& region, const Cell& from, const Cell& to, std::uint32_t id) {
    return bool(transact(region, [&](const Region& r, XWriter& w) {
        const auto source = r.tiles.find(from);
        if (from == to || source == r.tiles.end() || !r.tiles.contains(to)) {
            return false;
        }
        const XVector<Marker>& markers = source->second.markers;
        const Marker* const marker = std::ranges::find(markers, id, &Marker::id);
        if (marker == markers.end()) {
            return false;
        }
        w.append(r.tiles.find(to)->second.markers) = *marker;  // a deep copy
        w.erase(markers, marker);
        w.write(r.version) += 1;
        return true;
    }));
}

void clean(XBuffer<Region>& region, std::uint32_t now) {
    (void)region.edit([&](Region& r) {
        for (auto& [cell, tile] : r.tiles) {
            erase_if(tile.markers, [&](const Marker& m) { return m.expires.has_value() && *m.expires < now; });
        }
        r.statistics.erase("yesterday");
        r.statistics["today"].append(std::array{1.0, 2.0});
        if (!r.heights.empty()) {
            r.heights.erase(r.heights.begin());
        }
    });
}

// Viewers get their own message, made of what they may see, and its changes.
struct Audience {
    XBuffer<RegionView> view{64 << 10};
    XDeltaSender<RegionView> stream;

    XDeltaFrame update(const XBuffer<Region>& region, std::string& frame) {
        region.read([&](const Region& source) {
            (void)view.edit([&](RegionView& v) {
                v.region_id = source.region_id;
                v.weather = source.weather;
                v.markers.clear();
                for (const auto& [cell, tile] : source.tiles) {
                    v.markers.append(tile.markers);
                }
            });
        });
        return stream.next(view, frame);
    }
    XDeltaFrame join(std::string& frame) const { return stream.whole(frame); }
};

// A viewer keeps two states: the one on the screen and the one that receives.
struct Viewer {
    XBuffer<RegionView> shown;
    XBuffer<RegionView> next;
    XDeltaReceiver<RegionView> stream;

    bool apply(std::string_view frame) {
        XDeltaReceiver<RegionView> ahead = stream;
        if (!next.copy_from(shown) || !ahead.apply(next, frame, MESSAGE_LIMIT)) {
            return false;
        }
        std::swap(shown, next);
        stream = ahead;
        return true;
    }
};

std::size_t write_weather(std::span<std::byte> row, const XBuffer<Region>& region, std::uint32_t until) {
    static_assert(fixed_size<WeatherUpdate> == 16 + 32);
    WeatherUpdate update = region.read([](const Region& r) {
        return WeatherUpdate{r.region_id, r.weather, {}, r.version, 0};
    });
    update.until = until;
    return write_fixed(row, update);
}

bool read_weather(XBytes row, WeatherUpdate& update) {
    if (const WeatherUpdate* const found = view_fixed<XLink::untrusted, WeatherUpdate>(row)) {
        update = *found;
        return true;
    }
    return false;
}

}  // namespace map_server_sample
