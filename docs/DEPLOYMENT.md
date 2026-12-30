# Deployment

What to decide and check before XBuffer runs between your servers and clients. How to use the library is in
[GUIDE.md](GUIDE.md).

## Checklist

- [ ] Servers and clients are built from one header with the messages. Every message that programs of different ages exchange, or
      that is stored, ended with an `XSpare` in its first version.
- [ ] Every connection begins with the [handshake](GUIDE.md#versions).
- [ ] Links are protected, with TLS or inside a network of your own: the library authenticates nothing.
- [ ] What comes from players is received over `XLink::untrusted`, and the program then checks values, permissions and rates.
- [ ] Every receiver has a limit, and so have the length of a frame, the length after decompression, the number of buffers and
      the queue of every connection.
- [ ] Every message that is exchanged with players is an `XBUFFER_CLIENT_MESSAGE`. Nothing reports a missing mark.
- [ ] What a client gets is an object of its own, without fields that only the server may know.
- [ ] One thread at a time uses a buffer.

## New versions

- A type whose new fields come out of an `XSpare` keeps old and new programs talking. Update them in any order.
- Every other change of a type makes another message. Release servers and clients together, or run the old and the new service
  side by side; the handshake tells an old client to ask for its update. Stored messages of the old type are read by a program
  that knows both types and copies the fields.
- Take a new release of the library in any order too, as long as its major version stays
  ([what a version promises](../CONTRIBUTING.md#versions)). Within one program all files use the same one.

## What a check guarantees

| | Guaranteed | Not guaranteed |
| --- | --- | --- |
| `load()`, `commit()` on `XLink::untrusted` | The message is one that `pack()` could have written: nothing is outside it, nothing overlaps, keys ascend, and there is nothing in it but content | Who sent it, that nobody changed a value on the way, that a value makes sense |
| `view()` on `XLink::untrusted` | Everything that can be read lies inside the message, and reading all of it takes time in proportion to its size | The above, the order of keys, that two lists do not share bytes, and that others take [what is copied from it](API.md#receiving) |
| Everything on `XLink::trusted` | The message has the right type and size | Everything else: **whoever can write such a message can make the program read and write anywhere** |

After any check an enum can hold any number, a string any bytes, a `float` a NaN. Treat them as the arguments of a request from
that sender.

The programs that receive over a trusted link are servers from servers, clients from servers, and whoever reads storage that
only your own programs write. Apply deltas there only: they have no other check.

## What players can find in a message

An `XBUFFER_CLIENT_MESSAGE` contains nothing but its content, in every form: removed elements and shortened texts are zeroed at
once, and its records have no padding. In an image and in the deltas of any other message there can be removed content and
whatever the program had in that memory before, and in every form the padding of its records.

What came from one player and goes to another was loaded over `XLink::untrusted`, so there is nothing hidden in it that the
sender could have put there, except in an `XSpare`, whose bytes nobody looks at.

## Limits

| Receiver | Limit |
| --- | --- |
| A server, for orders of players | A few KB: at most twice the largest valid order. Drop longer frames before reading them |
| A server, for its own servers and storage | Clearly more than the largest object of that kind, or an object that has grown over its limit can be stored but not loaded |
| A client | What it can hold |

The limit is what keeps a message of a few hundred bytes from taking a lot of memory. A buffer's own limit is for the program:
the call that sends or stores an object reports that it has outgrown it, and `transact()` refuses the change.

Without memory a growing container ends the program ([the order of attempts](API.md#memory)). A server that has to survive this
frees something in `set_memory_handler()`, and bounds what a player can add to an object with the limit of its buffer or
`try_resize()`.

## Network and storage

- **Frames**: send the length of every message before it, and refuse a long one before reading it. The library defines none of
  this.
- **Which form**: `pack()` for players and storage. `borrow()` between servers, for an object that goes on changing at the other
  end; it is larger, and costs no copy. When the other end has the object already, [deltas](GUIDE.md#send-only-what-changed).
- **Compression** pays off on links to clients and in storage: zstd at level 3 for messages from about 1 KB on, and with a
  dictionary or in batches for smaller ones; lz4 when CPU time is scarce. Bound the length after decompression, then receive as
  always.
- **Storage**: write the compact form, and a checksum beside it, because the library has none. Read it as `XLink::untrusted` if
  a damaged file must not stop the program.
- **Compare and deduplicate** compact messages, not images: the same content has the same compact bytes, on every platform, if
  its records have no padding.

## A game server

[`demo/gameserver`](../demo/gameserver/README.md) is this design as programs that run: TCP, several logic nodes, Redis.

```
 clients                  gateway                   logic nodes (1 thread per shard)      storage
 hello  --------------->  handshake
 order  --------------->  bound the length,  --->   untrusted view()
                          route by session          check the values, change the buffers
 XDeltaReceiver  <------  forward  <-------------   one XDeltaSender per client
                                                    pack()  -------------------------->   put(key, bytes)
                                                    load()  <--------------------------   get(key)
                                                    borrow()  --->  another shard or node
```

- **One buffer per entity**, a player, a city, an alliance, which one thread owns. Entities name each other by an id, never by
  an address. A save writes the entities that changed; a migration moves one.
- **The gateway** makes the handshake, bounds the length and routes by the player of the session. Orders stay untrusted for the
  node behind it.
- **A login, a reconnect and a migration** send the client the whole message in its next frame, `restart()`: one path for all.
- **A change of two entities on different nodes** is a pair of messages; each node changes only its own. On one node it is two
  nested [transactions](API.md#results).
- **The map** belongs to a service that keeps one view buffer per client and sends its deltas.
