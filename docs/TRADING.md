# Trading systems with XBuffer

How to build the state layer of a trading system: order books, resting orders with an order-id index, quotes, positions
and risk usage. [`examples/trading/trading_state.cpp`](../examples/trading/trading_state.cpp) is this design as one
program, [`demo/trading`](../demo/trading/README.md) as processes. The order-id index `XIdIndex` and shared memory
publication are in [contrib/trading](../contrib/trading/README.md) and carry no stability promise.

## 1. Where it fits

| Part of the system | Use XBuffer |
| --- | --- |
| State, replicas, snapshots, late joins, checkpoints, readers on the same machine | Yes |
| Hot path between gateway, state and strategy | Fixed-size messages only (section 5) |
| Exchange protocols (ITCH, FIX, SBE), network transport, message rings | No: decode once at the edge |

## 2. Architecture

```
 exchange --> feed gateway --+-- one numbered stream --> state primary   (one shard: one buffer, one thread)
              decodes once,  |   of fixed messages
              keeps recent   +-- the same stream ------> replica --+--> late joiners, checkpoints (compact saves)
              packets                                              +--> strategy, risk, monitor (shared memory)
                                                                   +--> takeover (clone_into a prefaulted standby)
```

The primary only applies the stream. Everything else is served by the replica, whose bytes already are the snapshot.

## 3. Buffers and layout

- **One buffer per shard**, updated by one thread, with all its books, quotes and its order-id index. One buffer per book
  took 1.7 to 2.2 times as long. Shard by message rate, not by size; a buffer holds at most 2 GiB.
- **Pools linked by numbers** ([`trading_schema.hpp`](../examples/trading/trading_schema.hpp)): a vector of order slots with
  a free list, sorted price levels, and queues linked by slot number.
- **The order-id index in the buffer** arrives with every snapshot and replica. Kept outside, each joiner rebuilds it.

## 4. Sizing before the open

1. Create the buffer with `maximum_capacity(bytes).with_growth(XGrowPolicy::Automatic)` and `reserve` every pool, level
   array and the index for the worst day. A growth during the session is a stall.
2. Call `buf.prefault()`, so that the session takes no page fault on it.
3. On Linux build the service with `XBUFFER_RETIRE_DISCARD_BYTES=0`, so that freed pages are not given back.
4. During the session insert with `try_insert`, which never grows the index.
5. Create and prefault a standby buffer for a takeover.

## 5. The hot path

Orders and market data are [fixed-size messages](USER_GUIDE.md#45-fixed-size-messages): records without containers, sent as
their own bytes and read where they landed. The same record is the payload and the entry in the pool.

## 6. Replication

**Replay is the default.** The replica applies the same numbered stream with the same code, which costs the primary nothing.
On a gap it asks the gateway for the missing packets, or reloads a snapshot. Compare a digest of the values, not the
bytes, now and then.

**Deltas** serve readers that do not run the order book's logic, updates that are not deterministic, and the two sides of a
rolling upgrade. Let the replica send them ([DELTA_SYNC.md](DELTA_SYNC.md), `touched_only`): touching and encoding cost
several times the update itself.

## 7. Snapshots and checkpoints

- Write them with `save_compact_into`: `save_verified_into` can send the spare capacity of nested containers.
- A joiner reloads the snapshot, then applies the stream from its sequence number on. One that will change the state
  reserves and prefaults again.
- Load a checkpoint file with the full check. After content from a link that is not trusted, rebuild the index
  (`index.rebuild`): its hash is public.

## 8. Readers on the same machine

The replica publishes its compact state every 10 ms or more with `XShmPublisher<T>`. Readers read the latest publication in
place under a lease, or copy it. One writer per region; Linux and Apple systems.

## 9. Failover

The replica clones itself into the standby, which applies the packets after its sequence number and becomes the primary. A
buffer that kept a touch log for delta readers calls `stop_delta_tracking()` when it becomes the primary.

## 10. Versions

- Every connection starts with the schema handshake, the hot path's too. A stale build cannot connect, nor open the shared
  memory region.
- **When a field changes its meaning, change its name.** The handshake sees layouts and names, not meanings.
- Records that exist a few times per shard end with `XSpare`. Orders, slots and levels keep no spare bytes; changing one of
  them updates both ends together ([SCHEMA_EVOLUTION.md](SCHEMA_EVOLUTION.md)).

The measurements behind these rules are in [bench/hft](../bench/hft/README.md), [bench/shm](../bench/shm/README.md) and
[PERFORMANCE.md](PERFORMANCE.md#4-trading-scorecard).
