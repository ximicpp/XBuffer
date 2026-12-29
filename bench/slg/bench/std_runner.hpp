// The runner for formats that decode into plain objects with std containers: cereal, Protocol Buffers, FlatBuffers, zpp_bits.
//
// A Format is its codec, which keeps an encoder per kind of message:
//   static constexpr const char* name
//   std::span<const uint8_t> encode(int slot, const T& message)
//   std::span<const uint8_t> encode_battle_request(int slot, id, seed, attacker, defender)    straight from the two armies
//   void decode(std::span<const uint8_t>, T& message)
//   void store_check(std::span<const uint8_t>, T&)                                            optional, see runner.hpp
#pragma once
#include <span>
#include <utility>
#include <vector>
#include "runner.hpp"
#include "slg/generic.hpp"
#include "slg/login.hpp"
#include "slg/model_std.hpp"
#include "slg/trace.hpp"
#include "slg/uplink.hpp"
#include "slg/view.hpp"

namespace slg {

template <class Format> class StdRunner final : public Runner {
    using Bytes = std::span<const uint8_t>;

public:
    std::string name() const override { return Format::name; }

    void setup(const Scale& sc, uint64_t seed) override {
        sc_ = &sc; seed_ = seed;
        for (int i = 0; i < sc.players; ++i) {
            players_.push_back(make_player(seed, i + 1));
            armies_.push_back(int(players_.back().armies.size()));
        }
        shard_ = make_shard(seed, sc);
        const ViewScale& vs = *find_view_scale(sc.name);
        for (int i = 0; i < ViewCases::count; ++i) {
            sessions_[i].setup(seed, vs, i);
            views_[i].codec = &codec_;
            views_[i].clients.resize(std::size_t(vs.clients + kWarmDevices));
        }
        login_.codec = store_.codec = &codec_;
        for (int i = 0; i < sc.migrants; ++i) login_.servers.push_back(make_player(mix_seed(seed, 0x1061), i + 1));
        login_.clients.resize(login_.servers.size());
        login_.warm.resize(std::size_t(kWarmDevices));
        store_.players = &players_;
    }

    void run_cycle(int cycle, CycleStats& st) override {
        const Scale& sc = *sc_;
        for (const Pairing& pr : make_pairings(seed_, cycle, sc, armies_)) {
            auto& att = players_[std::size_t(pr.ap)].armies[std::size_t(pr.aa)];
            auto& def = players_[std::size_t(pr.dp)].armies[std::size_t(pr.da)];
            Bytes request, result;
            timed(st, "A.req_encode", [&] { request = codec_.encode_battle_request(kReq, pr.battle_id, pr.seed, att, def); });
            timed(st, "A.req_decode", [&] { codec_.decode(request, fought_); });
            simulate_battle(direct, fought_);
            timed(st, "A.res_encode", [&] { result = codec_.encode(kRes, fought_); });
            timed(st, "A.res_decode", [&] {
                prefetch_army_for_apply(direct, att);
                prefetch_army_for_apply(direct, def);
                codec_.decode(result, result_);
            });
            timed(st, "A.apply", [&] {
                apply_battle_army(direct, att, direct, result_.attacker);
                apply_battle_army(direct, def, direct, result_.defender);
            });
            st.count("A.request", request.size());
            st.count("A.result", result.size());
        }

        // The next server keeps the player that it decoded and plays on with it.
        const auto migrants = pick_migrants(seed_, cycle, sc);
        for (std::size_t k = 0; k < migrants.size(); ++k) {
            auto& player = players_[std::size_t(migrants[k])];
            Bytes bytes;
            timed(st, "B.out_encode", [&] { bytes = codec_.encode(kOut, player); });
            timed(st, "B.in_decode", [&] { codec_.decode(bytes, arrived_); });
            season_edits(direct, arrived_, mix_seed(seed_, uint64_t(cycle) * 1000003u + k), sc.season_ops);
            timed(st, "B.install", [&] { std::swap(player, arrived_); });
            st.count("B.player", bytes.size());
        }

        const auto saved = pick_storage(seed_, cycle, sc.players, sc.migrants);
        for (int p : saved) {
            auto& player = players_[std::size_t(p)];
            Bytes bytes;
            timed(st, "S.save_encode", [&] { bytes = codec_.encode(kBack, player); });
            timed(st, "S.store_recv", [&] { store_check(codec_, bytes, stored_); });
            storage_.assign(bytes.begin(), bytes.end());
            timed(st, "S.load_recv", [&] { codec_.decode(Bytes(storage_), arrived_); });
            timed(st, "S.load_install", [&] { std::swap(player, arrived_); });
            st.count("S.player", bytes.size());
        }
        run_dirty_save(store_, saved, cycle, st);

        for (int i = 0; i < ViewCases::count; ++i) run_view_case(sessions_[i], views_[i], ViewCases::keys(i), cycle, st);
        run_login(login_, mix_seed(seed_, 0x1062), cycle, 4, st, sequence_);
        run_uplink(login_, mix_seed(seed_, 0x1063), cycle, 4, st);
    }

    uint64_t world_digest() override {
        Digest g;
        for (const auto& p : players_) dig_player(g, direct, p);
        dig_shard(g, direct, shard_);
        return g.h;
    }

private:
    struct Login {
        Format* codec = nullptr;
        std::vector<stdm::PlayerState> servers, clients, warm;
        stdm::PlayerPatch message, arrived;
        stdm::March order, received;
        Bytes player_bytes, patch_bytes, order_bytes;

        int online() const { return int(servers.size()); }
        auto& server(int p) { return servers[std::size_t(p)]; }
        auto& held(int p) { return clients[std::size_t(p)]; }
        auto& held_w(int d) { return warm[std::size_t(d)]; }
        void login_encode(int p) { player_bytes = codec->encode(kOut, server(p)); }
        std::string_view login_wire() const { return text(player_bytes); }
        void login_recv(stdm::PlayerState& player, std::string_view bytes) { codec->decode(octets(bytes), player); }
        template <class Fill> void patch_encode(Fill&& fill) { fill(direct, message); patch_bytes = codec->encode(kDelta, message); }
        std::string_view patch_wire() const { return text(patch_bytes); }
        void patch_recv(std::string_view bytes) { codec->decode(octets(bytes), arrived); }
        const stdm::PlayerPatch& patch() const { return arrived; }
        void up_encode(const OrderInput& in) { copy_order(direct, order, in); order_bytes = codec->encode(kReq, order); }
        std::string_view up_wire() const { return text(order_bytes); }
        uint64_t up_recv() { codec->decode(order_bytes, received); return query_order(direct, received); }
    };

    struct Store {
        Format* codec = nullptr;
        std::vector<stdm::PlayerState>* players = nullptr;
        stdm::PlayerPatch message, stored;
        Bytes bytes;

        auto& player(int p) { return (*players)[std::size_t(p)]; }
        template <class Fill> std::size_t modules_encode(Fill&& fill) {
            fill(direct, message);
            bytes = codec->encode(kBack, message);
            return bytes.size();
        }
        void modules_recv() { store_check(*codec, bytes, stored); }
    };

    struct Views {
        Format* codec = nullptr;
        std::vector<stdm::ViewSnapshot> clients;
        stdm::ViewSnapshot snapshot;
        stdm::ViewDelta change, arrived;
        Bytes snapshot_bytes, change_bytes;

        auto& held(int c) { return clients[std::size_t(c)]; }
        template <class Fill> void snap_encode(Fill&& fill) { fill(direct, snapshot); snapshot_bytes = codec->encode(kView, snapshot); }
        std::string_view snap_wire() const { return text(snapshot_bytes); }
        void snap_recv(int c) { codec->decode(snapshot_bytes, held(c)); }
        template <class Fill> void delta_encode(Fill&& fill) { fill(direct, change); change_bytes = codec->encode(kDelta, change); }
        std::string_view delta_wire() const { return text(change_bytes); }
        void delta_recv(std::string_view bytes) { codec->decode(octets(bytes), arrived); }
        const stdm::ViewDelta& delta() const { return arrived; }
    };

    const Scale* sc_ = nullptr;
    uint64_t seed_ = 0;
    std::vector<stdm::PlayerState> players_;
    std::vector<int> armies_;
    stdm::ShardState shard_;   // nothing changes it here: part of the state that is compared and of the memory of the process
    Format codec_;
    stdm::BattleMsg fought_, result_;
    stdm::PlayerState arrived_, stored_;
    std::vector<uint8_t> storage_;
    ViewSession sessions_[ViewCases::count];
    Views views_[ViewCases::count];
    Login login_;
    Store store_;
    std::vector<int64_t> sequence_;
};

} // namespace slg
