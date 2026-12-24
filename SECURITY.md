# Security policy

Security fixes ship in the latest release, as a patch release of the current major version. Older releases get none.

## Reporting a vulnerability

Please do not open a public issue. Use **Report a vulnerability** under the repository's **Security > Advisories**, with

- the version or commit, compiler, platform, C++ standard and `XBUFFER_` switches;
- the entry point (`load`, `XReceiver<XLink::from_client>`, `XCheck::full`, a delta, the handshake);
- the bytes or a small program that shows it.

We aim to answer within 5 business days, and publish after a fix with a regression test is out.

## Scope

In scope: any input that makes a checked entry point access memory out of bounds, run into undefined behavior, never end, or
allocate beyond the receiver's `maximum_capacity`. Those entry points are listed in the
[threat model](docs/V2_THREAT_MODEL.md#2-entry-points).

Out of scope: bytes that an untrusted sender got into a trusted link (`server_peer`, `from_server`, `XCheck::admit`), servers
built with `XBUFFER_CHECK_UPLINK=0`, and a valid message with a wrong value: authenticate the link and check the values.
