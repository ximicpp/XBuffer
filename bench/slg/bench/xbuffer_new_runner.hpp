// SLG benchmark: runner for the rewritten XBuffer (include/xbuffer), for the cases of SLG_CASES=demo. Every object of the
// game stays in its buffer, and messages are built, sent and read there. Servers and clients trust the server that sent a
// message; what a client sends arrives on an untrusted link. The library's own deltas (N*, NB, LK, LN, SN) are not measured.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "runner.hpp"
#include "slg/generic.hpp"
#include "slg/login.hpp"
#include "slg/model_xbuffer_new.hpp"
#include "slg/trace.hpp"
#include "slg/uplink.hpp"
#include "slg/view.hpp"

namespace slg {

// ToPlayers::image: a client message as it lies in its buffer. ToPlayers::packed: its compact form.
enum class ToPlayers { image, packed };

template <ToPlayers Form> class XBufferNewRunner final : public Runner {
    using XWire = xbuffer::XWire;
    template <class T> using XBuffer = xbuffer::XBuffer<T>;
    using PlayerState = xn::PlayerState;

    static constexpr std::size_t LIMIT = std::size_t(256) << 20;   // of a buffer and of a message, as in xbuffer_runner.hpp
    static constexpr xbuffer::XReceiver<xbuffer::XLink::trusted> TRUSTED{LIMIT};
    static constexpr xbuffer::XReceiver<xbuffer::XLink::untrusted> UNTRUSTED{LIMIT};

    // Apart from need(), so that the check costs a branch in what is measured, as in xbuffer_runner.hpp, and not a call.
    [[noreturn, gnu::noinline, gnu::cold]] static void fail(const char* what) {
        throw std::runtime_error(std::string("xbuffer_new: ") + what);
    }
    static void need(bool ok, const char* what) {
        if (!ok) [[unlikely]] fail(what);
    }

    // The bytes of a message, copied out as by every other format.
    template <class T> static std::size_t send(XBuffer<T>& message, std::string& out) {
        const XWire wire = message.borrow();
        need(bool(wire), "borrow");
        out.assign(reinterpret_cast<const char*>(wire.data()), wire.size());   // resize() would write zeros first
        return out.size();
    }
    template <class T> static std::size_t send_to_player(XBuffer<T>& message, std::string& out) {
        if constexpr (Form == ToPlayers::image) return send(message, out);
        else need(bool(message.pack(out)), "pack");
        return out.size();
    }
    template <class T, class F> static void edit(XBuffer<T>& object, F&& f) {
        need(bool(object.edit([&](T& content) { f(content); })), "edit");
    }
    // Messages are built in buffers that live as long as the server and have room for every message from the start, as in
    // xbuffer_runner.hpp. Each one starts empty: its size does not depend on those before it.
    static constexpr std::size_t MESSAGE_ROOM = std::size_t(1) << 20;
    template <class T, class Fill> static void build(XBuffer<T>& message, Fill&& fill) {
        need(bool(message.clear()), "clear");
        edit(message, fill);
    }
    template <class T> static void make_room(XBuffer<T>& message) {
        need(bool(message.reserve(MESSAGE_ROOM)), "reserve");
    }
    template <class T> static void receive(XBuffer<T>& target, std::string_view bytes) {
        need(bool(TRUSTED.load(target, bytes)), "load");
    }

    // SLG_XPORT=1 (runner.hpp): the message goes from its buffer to the transport, and arrives in the memory of the receiver.
    template <class T> static std::size_t send_x(XBuffer<T>& message) {
        const XWire wire = message.borrow();
        need(bool(wire), "borrow");
        xport_put(wire.data(), wire.size());
        return wire.size();
    }
    template <class T> static void receive_x(XBuffer<T>& target) {
        const auto bytes = xport_view();
        auto incoming = TRUSTED.prepare(target, bytes.size());
        need(bool(incoming), "prepare");
        std::memcpy(incoming.data(), bytes.data(), bytes.size());
        need(bool(incoming.commit(target)), "commit");
    }

public:
    std::string name() const override { return Form == ToPlayers::image ? "xbuffer_new" : "xbuffer_new_packed"; }

    void setup(const Scale& sc, uint64_t seed) override {
        need(demo_cases(), "needs SLG_CASES=demo and SLG_REUSE=1");
        sc_ = &sc; seed_ = seed;
        players_ = std::vector<XBuffer<PlayerState>>(std::size_t(sc.players));
        for (int i = 0; i < sc.players; ++i) {
            const stdm::PlayerState src = make_player(seed, i + 1);
            edit(players_[std::size_t(i)], [&](auto& player) { copy_player(player, src); });
            armies_.push_back(int(src.armies.size()));
        }
        const stdm::ShardState shard = make_shard(seed, sc);
        edit(shard_, [&](auto& s) { copy_shard(s, shard); });
        const ViewScale& vs = *find_view_scale(sc.name);
        for (int k = 0; k < ViewCases::count; ++k) {
            sessions_[k].setup(seed, vs, k);
            views_[k].setup(vs.clients);
        }
        login_.setup(sc, seed);
        store_.players = &players_;
        make_room(request_);
        make_room(store_.message);
    }

    void run_cycle(int cycle, CycleStats& st, SampleWires* keep) override {
        const Scale& sc = *sc_;
        for (const Pairing& pr : make_pairings(seed_, cycle, sc, armies_)) battle(pr, st, keep);

        // B: a player moves to the next server, which plays on in the buffer that it received.
        const auto migrants = pick_migrants(seed_, cycle, sc);
        for (std::size_t k = 0; k < migrants.size(); ++k) {
            XBuffer<PlayerState>& player = players_[std::size_t(migrants[k])];
            transfer(st, player, arrived_, out_, {"B.send+T", "B.recv+T", "B.out_encode", "B.in_decode"});
            untimed(st, "B.scene_edits", [&] {
                const uint64_t seed = mix_seed(seed_, uint64_t(cycle) * 1000003u + k);
                edit(arrived_, [&](auto& p) { season_edits(p, seed, sc.season_ops); });
            });
            timed(st, "B.install", [&] { std::swap(player, arrived_); });
            st.bytes["B.out"] += out_.size();
            if (keep) keep->player = out_;
        }

        // S: a player is saved to storage, which keeps the bytes, and loaded again.
        for (int p : pick_storage(seed_, cycle, sc.players, sc.migrants)) {
            XBuffer<PlayerState>& player = players_[std::size_t(p)];
            transfer(st, player, stored_, out_, {"S.send+T", "S.recv+T", "S.save_encode", "S.store_recv"});
            if (xport_on()) timed(st, "S.recv+T", [&] { receive_x(arrived_); });
            else timed(st, "S.load_recv", [&] { receive(arrived_, out_); });
            timed(st, "S.load_install", [&] { std::swap(player, arrived_); });
            st.bytes["S.player"] += out_.size();
        }
        run_dirty_save(store_, pick_storage(seed_, cycle, sc.players, sc.migrants), cycle, st);

        for (int k = 0; k < ViewCases::count; ++k)
            run_view_case(sessions_[k], views_[k], ViewCases::keys(k), cycle, st, keep ? &keep->view : nullptr,
                          keep ? &keep->delta : nullptr);
        run_login(login_, mix_seed(seed_, 0x1062), cycle, 4, st, sequence_);
        run_uplink(login_, mix_seed(seed_, 0x1063), cycle, 4, st);
    }

    uint64_t world_digest() override {
        Digest g;
        for (const auto& player : players_) player.read([&](const auto& p) { dig_player(g, p); });
        shard_.read([&](const auto& s) { dig_shard(g, s); });
        return g.h;
    }

    void memory(CycleStats& st) override {
        // The message as it lies in the buffer, and what the buffer has from the heap, on average.
        const auto add = [&](const std::string& key, const auto& buffers) {
            std::size_t used = 0, taken = 0;
            for (const auto& buffer : buffers) { used += buffer.size_bytes(); taken += buffer.memory_bytes(); }
            st.bytes["MEM." + key] = used / buffers.size();
            st.bytes["MEM." + key + "_arena"] = taken / buffers.size();
        };
        add("player", players_);
        add("L.player", login_.clients);
        for (int k = 0; k < ViewCases::count; ++k) {
            add((ViewCases::browse(k) ? ViewCases::keys(k).ename : ViewCases::keys(k).uname) + ".view", views_[k].clients);
            view_memory(sessions_[k], ViewCases::keys(k), st);
        }
    }

private:
    struct TransferKeys { const char *send_x, *receive_x, *send, *receive; };

    // One hop of a player between two servers. `out` gets the bytes in both transport models.
    static void transfer(CycleStats& st, XBuffer<PlayerState>& from, XBuffer<PlayerState>& to, std::string& out,
                         const TransferKeys& keys) {
        if (xport_on()) {
            timed(st, keys.send_x, [&] { send_x(from); });
            timed(st, keys.receive_x, [&] { receive_x(to); });
            out = xport_sv();
        } else {
            timed(st, keys.send, [&] { send(from, out); });
            timed(st, keys.receive, [&] { receive(to, out); });
        }
    }

    // A: the scene server sends two armies, the battle server fights in the message it received and sends it back.
    void battle(const Pairing& pr, CycleStats& st, SampleWires* keep) {
        XBuffer<PlayerState>& attacker = players_[std::size_t(pr.ap)];
        XBuffer<PlayerState>& defender = players_[std::size_t(pr.dp)];
        const auto army_of = [](auto& player, int index) -> auto& { return player.armies[std::size_t(index)]; };
        // The clock starts when the two armies are found, as in the other runners: each is some cache misses away.
        attacker.read([&](const auto& from) {
            const xn::Army& attacking = army_of(from, pr.aa);
            defender.read([&](const auto& to) {
                const xn::Army& defending = army_of(to, pr.da);
                timed(st, "A.req_encode", [&] {
                    build(request_, [&](xn::BattleMsg& m) {
                        m.battle_id = pr.battle_id; m.seed = pr.seed; m.winner = 0;
                        m.attacker = attacking;
                        m.defender = defending;
                    });
                    send(request_, request_bytes_);
                });
            });
        });
        timed(st, "A.req_decode", [&] { receive(fought_, request_bytes_); });
        untimed(st, "A.simulate", [&] { edit(fought_, [](auto& m) { simulate_battle(m); }); });
        timed(st, "A.res_encode", [&] { send(fought_, result_bytes_); });
        timed(st, "A.res_decode", [&] {
            attacker.read([&](const auto& player) { prefetch_army_for_apply(army_of(player, pr.aa)); });
            defender.read([&](const auto& player) { prefetch_army_for_apply(army_of(player, pr.da)); });
            result_ = TRUSTED.view<xn::BattleMsg>(result_bytes_);
            need(bool(result_), "view of a battle");
        });
        timed(st, "A.apply", [&] {
            edit(attacker, [&](auto& player) { apply_battle_army(army_of(player, pr.aa), result_->attacker); });
            edit(defender, [&](auto& player) { apply_battle_army(army_of(player, pr.da), result_->defender); });
        });
        timed(st, "A.cleanup", [] {});
        st.bytes["A.req"] += request_bytes_.size();
        st.bytes["A.res"] += result_bytes_.size();
        if (keep) { keep->req = request_bytes_; keep->res = result_bytes_; }
    }

    // L, LD, UL (login.hpp, uplink.hpp): a client keeps its player in a buffer of its own.
    struct Login {
        std::vector<XBuffer<PlayerState>> servers, clients, warm;
        XBuffer<xn::PlayerPatch> message;
        xbuffer::XView<xn::PlayerPatch> arrived;
        XBuffer<xn::March> order;
        std::string player_bytes, patch_bytes, order_bytes;

        void setup(const Scale& sc, uint64_t seed) {
            servers = std::vector<XBuffer<PlayerState>>(std::size_t(sc.migrants));
            clients = std::vector<XBuffer<PlayerState>>(std::size_t(sc.migrants));
            warm = std::vector<XBuffer<PlayerState>>(std::size_t(kWarmDevices));
            make_room(message);
            make_room(order);
            for (int i = 0; i < sc.migrants; ++i)
                edit(servers[std::size_t(i)], [&](auto& p) { copy_player(p, make_player(mix_seed(seed, 0x1061), i + 1)); });
        }
        int online() const { return int(servers.size()); }
        auto& server(int p) { return servers[std::size_t(p)]; }
        auto& held(int p) { return clients[std::size_t(p)]; }
        auto& held_w(int d) { return warm[std::size_t(d)]; }

        std::size_t login_encode(int p) { return send_to_player(server(p), player_bytes); }
        void login_recv(int p) { receive(held(p), player_bytes); }
        void login_recv_w(int d, std::string_view bytes) { receive(held_w(d), bytes); }
        std::size_t login_send_x(int p) { return send_x(server(p)); }
        void login_recv_x(int p) { receive_x(held(p)); }
        std::string_view login_wire() const { return player_bytes; }

        template <class Fill> std::size_t patch_encode(Fill&& fill) {
            build(message, fill);
            return send_to_player(message, patch_bytes);
        }
        // The change is applied from the bytes that arrived, which stay where they are until then.
        void patch_recv() { patch_recv_from(patch_bytes); }
        void patch_recv_from(const std::string& bytes) {
            arrived = TRUSTED.view<xn::PlayerPatch>(bytes);
            need(bool(arrived), "view of a patch");
        }
        const xn::PlayerPatch& patch() const { return *arrived; }
        std::string_view patch_wire() const { return patch_bytes; }

        std::size_t up_encode_input(const OrderInput& in) {
            build(order, [&](auto& m) { copy_order(m, in); });
            need(bool(order.pack(order_bytes)), "pack");
            return order_bytes.size();
        }
        uint64_t up_recv() {
            const auto arrived_order = UNTRUSTED.view<xn::March>(order_bytes);
            need(bool(arrived_order), "view of an order");
            return query_order(*arrived_order);
        }
        std::string_view up_wire() const { return order_bytes; }
    };

    // SD (login.hpp): only what changes often goes to storage.
    struct Store {
        std::vector<XBuffer<PlayerState>>* players = nullptr;
        XBuffer<xn::PlayerPatch> message, stored;
        std::string bytes;

        auto& player(int p) { return (*players)[std::size_t(p)]; }
        template <class Fill> std::size_t modules_encode(Fill&& fill) { build(message, fill); return send(message, bytes); }
        void modules_recv() { receive(stored, bytes); }
        template <class Fill> std::size_t modules_send_x(Fill&& fill) { build(message, fill); return send_x(message); }
        void modules_recv_x() { receive_x(stored); }
    };

    // EB, U* (view.hpp): a client keeps its view in a buffer and applies the changes from the bytes that arrived.
    struct Views {
        XBuffer<xn::ViewSnapshot> snapshot;
        XBuffer<xn::ViewDelta> change;
        xbuffer::XView<xn::ViewDelta> arrived;
        std::vector<XBuffer<xn::ViewSnapshot>> clients;
        std::string snapshot_bytes, compact_bytes, change_bytes;

        void setup(int count) {
            clients = std::vector<XBuffer<xn::ViewSnapshot>>(std::size_t(count + kWarmDevices));
            make_room(snapshot);
            make_room(change);
        }
        auto& held(int c, int k) { return clients[std::size_t(c + k)]; }

        template <class Fill> std::size_t snap_encode(int, Fill&& fill) {
            build(snapshot, fill);
            return send_to_player(snapshot, snapshot_bytes);
        }
        void snap_recv(int c, int k, int) { receive(held(c, k), snapshot_bytes); }
        std::string_view snap_wire(int) const { return snapshot_bytes; }
        std::string_view snap_compact(int) { need(bool(snapshot.pack(compact_bytes)), "pack"); return compact_bytes; }

        template <class Fill> std::size_t delta_encode(Fill&& fill) {
            build(change, fill);
            return send_to_player(change, change_bytes);
        }
        void delta_recv() { delta_recv_from(change_bytes); }
        void delta_recv_from(const std::string& bytes) {
            arrived = TRUSTED.view<xn::ViewDelta>(bytes);
            need(bool(arrived), "view of a change");
        }
        const xn::ViewDelta& delta() const { return *arrived; }
        std::string_view delta_wire() const { return change_bytes; }
    };

    const Scale* sc_ = nullptr;
    uint64_t seed_ = 0;
    std::vector<XBuffer<PlayerState>> players_;
    std::vector<int> armies_;
    XBuffer<xn::ShardState> shard_;
    XBuffer<xn::BattleMsg> request_, fought_;
    xbuffer::XView<xn::BattleMsg> result_;
    XBuffer<PlayerState> arrived_, stored_;
    std::string request_bytes_, result_bytes_, out_;
    ViewSession sessions_[ViewCases::count];
    Views views_[ViewCases::count];
    Login login_;
    Store store_;
    std::vector<int64_t> sequence_;
};

} // namespace slg
