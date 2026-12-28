# Security policy

Security fixes ship in the latest release, as a patch release of the current major version. Older releases get none.

## Reporting a vulnerability

Please do not open a public issue. Use **Report a vulnerability** under the repository's **Security > Advisories**, with

- the version or commit, compiler, platform, C++ standard and `XBUFFER_` settings;
- the call that received the bytes;
- the bytes, or a small program that shows it.

We aim to answer within 5 business days, and publish after a fix with a regression test is out.

## Scope

In scope: any bytes that make one of these calls read or write outside its memory, run into undefined behavior, never end, or take
memory beyond the limit of its receiver, or that do so when what was accepted is read or changed afterwards:

- `load()`, `view()` and `commit()` of an `XReceiver<XLink::untrusted>`, and `to_host_order()` with one;
- `view_fixed<XLink::untrusted, T>()`;
- `handshake_check()`.

Also in scope: a message of a type marked with `XBUFFER_CLIENT_MESSAGE` that contains anything but its content.

Out of scope: bytes that an attacker got into a trusted link (`XLink::trusted`, `XDeltaReceiver`), and valid messages with wrong
values. [Protect the link and check the values](docs/DEPLOYMENT.md#what-a-check-guarantees).
