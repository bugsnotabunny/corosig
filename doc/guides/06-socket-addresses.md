# Socket addresses

Every routine that waits on the network — `connect`, `accept`, `send_to`, a listener's
`Options` — takes one argument type, `SockaddrStorage`, and four small value classes exist
solely to build it. This article is about those types and what they plug into [IO](05-IO.md).

## Address types

| Type              | Family     | Built by                                                                     | Notes                                     |
| ----------------- | ---------- | ---------------------------------------------------------------------------- | ----------------------------------------- |
| `Ipv4Addr`        | `AF_INET`  | `loopback()`, `from_groups({127,0,0,1})`, `from_bytes`, `parse` → `optional` | one `uint32_t`, always network byte order |
| `Ipv6Addr`        | `AF_INET6` | same four, plus `parse_regular` / `parse_mapped_ipv4`                        | 16 bytes, always network byte order       |
| `IpvNAddr`        | either     | `parse` (tries v4 first), or implicitly from either half                     | a `Variant<Ipv4Addr, Ipv6Addr>`           |
| `UnixAddr`        | `AF_UNIX`  | `UnixAddr(u8"/path/to/sock")`                                                | paths longer than `MAX_LEN` are truncated |
| `SockaddrStorage` | —          | `to_sockaddr(port)` on all of the above                                      | the only type the io APIs accept          |

All of them are cheap value types with defaulted comparison; `value()` hands back the raw
bytes in network order so you never call `hton` yourself.

## Carrying the storage

`SockaddrStorage` is a transparent wrapper over the OS `sockaddr_storage` — you can
interact with it directly, inspecting or even filling `native_storage` when you need
something the classes do not model. Usually that is not worth it: the value is meant to be
built once and passed into the next `connect`/`bind`/`send_to`, not negotiated with. The
port argument of `to_sockaddr` is a plain host-order integer; the conversion happens inside.

```cpp
// Prepared long before any crash:
SockaddrStorage log_server = Ipv4Addr::from_groups({10, 0, 0, 7}).to_sockaddr(9999);

// Anything user-supplied gets one attempt at literal parsing, as in example/P2PChat.cpp:
if (auto literal = IpvNAddr::parse(given_address)) {
  cfg.addr = literal->to_sockaddr(cfg.port);
}
```

Reading an address back has no helpers either — accepted peers arrive as
`AcceptResult.incoming_connection_addr` and `address()` returns the same type, so you
switch on `native_storage.ss_family` and reinterpret to the concrete `sockaddr_in` /
`sockaddr_in6` / `sockaddr_un` yourself, exactly as the tests in `test/cases/io/` do.

## Names to addresses

Hostnames are the dns subsystem's job: `dns::Resolver` turns an ASCII name into
`dns::ResolvedAddress<IP>` values — the IP plus its `expires_at` — with no global state and
no libc resolver anywhere in sight (it is not signal-safe). A resolver is a cacheless
UDP engine plus a pluggable cache:

```cpp
Fut<dns::Resolver<>, Error<AllocationError, SyscallError>>
make_resolver(Reactor &r) noexcept {
  std::array<char, 32> seed;
  COROSIG_CO_TRYV(co_await read_dev_urandom(r, seed));
  COROSIG_CO_TRY(auto bare, dns::CachelessResolver::make(seed, Ipv4Addr{}.to_sockaddr()));
  co_return dns::Resolver{dns::Cache<>{r, dns::HOSTS_FILE_PATH, r.allocator()}, std::move(bare)};
}

Fut<SockaddrStorage, Error<AllocationError, SyscallError, dns::ResolveError>>
resolve_report_server(Reactor &r, std::string_view name, uint16_t port) noexcept {
  COROSIG_CO_TRY(auto resolver, co_await make_resolver(r));
  SockaddrStorage const cloudflare =
      Ipv4Addr::from_groups({1, 1, 1, 1}).to_sockaddr(dns::STANDARD_PORT);
  COROSIG_CO_TRY(auto v4,
                 resolver.resolve_name1<Ipv4Addr>(r, std::span{&cloudflare, 1}, name));
  co_return v4.value().address.to_sockaddr(port);
}
```

Worth knowing before using it:

- **Servers are a per-query argument**, not resolver state: `resolve_name` /
  `resolve_name1` take a `span<SockaddrStorage const>` of them, so a crashing process can
  hardcode `1.1.1.1` at the call site and carry no configuration at all.
- The default `dns::Cache<>` consults **`/etc/hosts` first**, then an arena-allocated
  in-memory cache, and only misses go to the wire; expired entries are pruned per query.
- `ResolveError` also covers malformed wire answers (`QUESTION_TRUNCATED`,
  `TOO_MANY_PARALLEL_REQUESTS`, …); as always, `description()` is the printable summary.
