// The runner for cista in offset mode, used as XBuffer is: the receiver copies the message into a buffer that it owns,
// deserializes it there, and the game works on the deserialized object and serializes it again. A container that grows
// past its deserialized size moves to the heap, which is cista's own behaviour. Dropping the object walks it once to free
// those (cista_free.hpp), and that is timed where it happens.
//
// "cista" checks what it receives (mode::DEEP_CHECK). "cista_unchecked" (mode::CAST) is cista's way for trusted input, a
// cast without any traversal.
#pragma once
#include <cista/mode.h>
#include <cista/serialization.h>
#include <cista/targets/buf.h>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include "runner.hpp"
#include "slg/cista_free.hpp"
#include "slg/generic.hpp"
#include "slg/login.hpp"
#include "slg/model_cista.hpp"
#include "slg/model_std.hpp"
#include "slg/trace.hpp"
#include "slg/uplink.hpp"
#include "slg/view.hpp"

namespace slg {

template <cista::mode Mode> class CistaRunner final : public Runner {
    using Bytes = std::vector<uint8_t>;

    // A deserialized object in a buffer that this side owns. The buffer is reused for the next one.
    template <class T> struct Held {
        Bytes buf;
        T* p = nullptr;
        Held() = default;
        Held(Held&& o) noexcept : buf(std::move(o.buf)), p(std::exchange(o.p, nullptr)) {}
        Held& operator=(Held&& o) noexcept {
            if (this != &o) { drop(); buf = std::move(o.buf); p = std::exchange(o.p, nullptr); }
            return *this;
        }
        ~Held() { drop(); }
        friend void swap(Held& a, Held& b) noexcept { std::swap(a.buf, b.buf); std::swap(a.p, b.p); }
        void drop() { if (p) { cista_free::free_self_allocated(p); p = nullptr; } }
        void receive(std::span<const uint8_t> in) {
            drop();
            buf.assign(in.begin(), in.end());
            p = cista::deserialize<T, Mode>(buf);
        }
        T& operator*() const { return *p; }
        // For look_at() and change() of generic.hpp.
        template <class F> decltype(auto) read(F&& f) const { return f(direct, *p); }
        template <class F> void edit(F&& f) { f(direct, *p); }
    };

    template <class T> static void save(Bytes& out, T& v) {
        out.clear();
        cista::buf<Bytes&> b{out};
        cista::serialize<Mode>(b, v);
    }

public:
    std::string name() const override { return cista::is_mode_enabled(Mode, cista::mode::DEEP_CHECK) ? "cista" : "cista_unchecked"; }

    void setup(const Scale& sc, uint64_t seed) override {
        sc_ = &sc; seed_ = seed;
        Bytes bytes;
        const auto hold = [&](const stdm::PlayerState& src) {
            cm::PlayerState player;
            copy_player(direct, player, direct, src);
            save(bytes, player);
            Held<cm::PlayerState> held;
            held.receive(bytes);
            return held;
        };
        for (int i = 0; i < sc.players; ++i) {
            const stdm::PlayerState src = make_player(seed, i + 1);
            players_.push_back(hold(src));
            armies_.push_back(int(src.armies.size()));
        }
        cm::ShardState shard;
        copy_shard(direct, shard, direct, make_shard(seed, sc));
        save(bytes, shard);
        shard_.receive(bytes);
        const ViewScale& vs = *find_view_scale(sc.name);
        for (int i = 0; i < ViewCases::count; ++i) {
            sessions_[i].setup(seed, vs, i);
            views_[i].clients = std::vector<Held<cm::ViewSnapshot>>(std::size_t(vs.clients + kWarmDevices));
        }
        for (int i = 0; i < sc.migrants; ++i) login_.servers.push_back(hold(make_player(mix_seed(seed, 0x1061), i + 1)));
        login_.clients = std::vector<Held<cm::PlayerState>>(login_.servers.size());
        login_.warm = std::vector<Held<cm::PlayerState>>(std::size_t(kWarmDevices));
        store_.players = &players_;
    }

    void run_cycle(int cycle, CycleStats& st) override {
        const Scale& sc = *sc_;
        for (const Pairing& pr : make_pairings(seed_, cycle, sc, armies_)) {
            auto& att = (*players_[std::size_t(pr.ap)]).armies[std::size_t(pr.aa)];
            auto& def = (*players_[std::size_t(pr.dp)]).armies[std::size_t(pr.da)];
            timed(st, "A.req_encode", [&] {
                request_.battle_id = pr.battle_id; request_.seed = pr.seed; request_.winner = 0;
                request_.attacker = att;
                request_.defender = def;
                save(request_bytes_, request_);
            });
            timed(st, "A.req_decode", [&] { fought_.receive(request_bytes_); });
            simulate_battle(direct, *fought_);
            timed(st, "A.res_encode", [&] { save(result_bytes_, *fought_); });
            timed(st, "A.res_decode", [&] {
                prefetch_army_for_apply(direct, att);
                prefetch_army_for_apply(direct, def);
                result_.receive(result_bytes_);
            });
            timed(st, "A.apply", [&] {
                apply_battle_army(direct, att, direct, (*result_).attacker);
                apply_battle_army(direct, def, direct, (*result_).defender);
            });
            st.count("A.request", request_bytes_.size());
            st.count("A.result", result_bytes_.size());
        }

        // The next server keeps the player in the buffer that it received and plays on with it.
        const auto migrants = pick_migrants(seed_, cycle, sc);
        for (std::size_t k = 0; k < migrants.size(); ++k) {
            auto& player = players_[std::size_t(migrants[k])];
            timed(st, "B.out_encode", [&] { save(player_bytes_, *player); });
            timed(st, "B.in_decode", [&] { arrived_.receive(player_bytes_); });
            season_edits(direct, *arrived_, mix_seed(seed_, uint64_t(cycle) * 1000003u + k), sc.season_ops);
            timed(st, "B.install", [&] { swap(player, arrived_); });
            st.count("B.player", player_bytes_.size());
        }

        const auto saved = pick_storage(seed_, cycle, sc.players, sc.migrants);
        for (int p : saved) {
            auto& player = players_[std::size_t(p)];
            timed(st, "S.save_encode", [&] { save(player_bytes_, *player); });
            timed(st, "S.store_recv", [&] { stored_.receive(player_bytes_); });
            storage_ = player_bytes_;
            timed(st, "S.load_recv", [&] { arrived_.receive(storage_); });
            timed(st, "S.load_install", [&] { swap(player, arrived_); });
            st.count("S.player", player_bytes_.size());
        }
        run_dirty_save(store_, saved, cycle, st);

        for (int i = 0; i < ViewCases::count; ++i) run_view_case(sessions_[i], views_[i], ViewCases::keys(i), cycle, st);
        run_login(login_, mix_seed(seed_, 0x1062), cycle, 4, st, sequence_);
        run_uplink(login_, mix_seed(seed_, 0x1063), cycle, 4, st);
    }

    uint64_t world_digest() override {
        Digest g;
        for (auto& p : players_) dig_player(g, direct, *p);
        dig_shard(g, direct, *shard_);
        return g.h;
    }

private:
    struct Login {
        std::vector<Held<cm::PlayerState>> servers, clients, warm;
        cm::PlayerPatch message;
        Held<cm::PlayerPatch> arrived;
        cm::March order;
        Held<cm::March> received;
        Bytes player_bytes, patch_bytes, order_bytes;

        int online() const { return int(servers.size()); }
        auto& server(int p) { return servers[std::size_t(p)]; }
        auto& held(int p) { return clients[std::size_t(p)]; }
        auto& held_w(int d) { return warm[std::size_t(d)]; }
        void login_encode(int p) { save(player_bytes, *server(p)); }
        std::string_view login_wire() const { return text(player_bytes); }
        void login_recv(Held<cm::PlayerState>& player, std::string_view bytes) { player.receive(octets(bytes)); }
        template <class Fill> void patch_encode(Fill&& fill) { fill(direct, message); save(patch_bytes, message); }
        std::string_view patch_wire() const { return text(patch_bytes); }
        void patch_recv(std::string_view bytes) { arrived.receive(octets(bytes)); }
        const auto& patch() const { return arrived; }
        void up_encode(const OrderInput& in) { copy_order(direct, order, in); save(order_bytes, order); }
        std::string_view up_wire() const { return text(order_bytes); }
        uint64_t up_recv() { received.receive(order_bytes); return query_order(direct, *received); }
    };

    struct Store {
        std::vector<Held<cm::PlayerState>>* players = nullptr;
        cm::PlayerPatch message;
        Held<cm::PlayerPatch> stored;
        Bytes bytes;

        auto& player(int p) { return (*players)[std::size_t(p)]; }
        template <class Fill> std::size_t modules_encode(Fill&& fill) { fill(direct, message); save(bytes, message); return bytes.size(); }
        void modules_recv() { stored.receive(bytes); }
    };

    struct Views {
        std::vector<Held<cm::ViewSnapshot>> clients;
        cm::ViewSnapshot snapshot;
        cm::ViewDelta change;
        Held<cm::ViewDelta> arrived;
        Bytes snapshot_bytes, change_bytes;

        auto& held(int c) { return clients[std::size_t(c)]; }
        template <class Fill> void snap_encode(Fill&& fill) { fill(direct, snapshot); save(snapshot_bytes, snapshot); }
        std::string_view snap_wire() const { return text(snapshot_bytes); }
        void snap_recv(int c) { held(c).receive(snapshot_bytes); }
        template <class Fill> void delta_encode(Fill&& fill) { fill(direct, change); save(change_bytes, change); }
        std::string_view delta_wire() const { return text(change_bytes); }
        void delta_recv(std::string_view bytes) { arrived.receive(octets(bytes)); }
        const auto& delta() const { return arrived; }
    };

    const Scale* sc_ = nullptr;
    uint64_t seed_ = 0;
    std::vector<Held<cm::PlayerState>> players_;
    std::vector<int> armies_;
    Held<cm::ShardState> shard_;   // as in std_runner.hpp
    cm::BattleMsg request_;
    Held<cm::BattleMsg> fought_, result_;
    Held<cm::PlayerState> arrived_, stored_;
    Bytes request_bytes_, result_bytes_, player_bytes_, storage_;
    ViewSession sessions_[ViewCases::count];
    Views views_[ViewCases::count];
    Login login_;
    Store store_;
    std::vector<int64_t> sequence_;
};

} // namespace slg
