/// A very simple terminal peer-to-peer chat built on top of corosig's TcpSocket.
///
/// Usage: P2PChat [-l|--listen] [-a|--address <addr>] [-p|--port <port>]
///
/// Without --listen the client connects to the given address. With --listen the client binds it
/// instead and waits for one peer to connect. The address may be an IPv4/IPv6 literal or (when
/// connecting) a hostname, which is resolved with the library's dns resolver over the 1.1.1.1
/// nameserver (/etc/hosts is consulted first by the cache). Once a connection is established,
/// each line typed into stdin is sent to the other side and received messages are printed to
/// stdout. Ctrl-D closes the chat. When any of the peers leaves, the other one terminates as
/// well. Just like the other examples, the whole session runs inside a SIGFPE handler to showcase
/// coroutine machinery working from the signal context.
///
/// Wire protocol: every message consists of its length written as a hex number (letters case does
/// not matter) ending with a whitespace which is not a part of the message, followed by exactly
/// that many bytes of the message itself. The only situations considered protocol violations are
/// the ones where the number is 0, is bigger than 4 bytes can represent or is not a valid hex
/// number. std::from_chars is used directly to detect them.

#include "corosig/Coro.hpp"
#include "corosig/ErrorTypes.hpp"
#include "corosig/Random.hpp"
#include "corosig/Result.hpp"
#include "corosig/Sighandler.hpp"
#include "corosig/concurrency/Promise.hpp"
#include "corosig/io/Sockaddr.hpp"
#include "corosig/io/Stdio.hpp"
#include "corosig/io/TcpListener.hpp"
#include "corosig/io/TcpSocket.hpp"
#include "corosig/io/dns/Cache.hpp"
#include "corosig/io/dns/Resolver.hpp"
#include "corosig/reactor/Reactor.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cxxopts.hpp>
#include <exception>
#include <format>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

using namespace corosig;

/// @brief Amount of memory given to the reactor for its coroutines and their buffers
constexpr size_t REACTOR_MEMORY = 256ull * 1024;

/// @brief Largest message which can be typed into the chat at once
constexpr size_t MAX_MESSAGE_BYTES = 1024;

/// @brief Longest possible length header: 4 bytes worth of size written in hex
constexpr size_t MAX_LEN_DIGITS = 2 * sizeof(uint32_t);

constexpr uint16_t DEFAULT_PORT = 7777;

/// @brief Tells which event has ended the chat
enum class Ending : uint8_t {
  PEER_DISCONNECTED,
  INPUT_CLOSED,
  PROTOCOL_ERROR,
  IO_ERROR,
};

/// @brief An error signifying that the peer has closed the connection
struct EofError {
  auto operator<=>(EofError const &) const noexcept = default;

  [[nodiscard]] static std::string_view description() noexcept {
    return "Peer closed the connection";
  }
};

/// @brief An error signifying that the peer broke the message framing protocol
struct ProtocolError {
  auto operator<=>(ProtocolError const &) const noexcept = default;

  [[nodiscard]] static std::string_view description() noexcept {
    return "Peer sent a malformed message";
  }
};

/// @brief Writes a formatted text into stdout. Everything not fitting into 128 bytes is truncated
template <typename... ARGS>
Fut<void, Error<AllocationError, SyscallError>>
print(Reactor &r, std::format_string<ARGS...> fmt, ARGS &&...args) noexcept {
  std::array<char, 128> buf;
  auto *const end = std::format_to_n(buf.begin(), buf.size(), fmt, std::forward<ARGS>(args)...).out;
  COROSIG_CO_TRYV(co_await STDOUT.write(r, std::string_view{buf.begin(), end}));
  co_return Ok{};
}

/// @brief Reads a single length-prefixed message from the socket and prints it to stdout
/// @returns Ok once a full message is received, EofError if peer closed the connection,
///          ProtocolError on invalid framing or a syscall error on I/O failures
Fut<void, Error<AllocationError, SyscallError, ProtocolError, EofError>>
read_message(Reactor &r, TcpSocket &sock) noexcept {
  // The header is read in bulk: up to MAX_LEN_DIGITS number characters and the space which
  // terminates them. Anything which came along past that space is already the message body
  std::array<char, MAX_LEN_DIGITS + 1> header_buf;
  size_t filled = 0;
  size_t space_pos = std::string_view::npos;

  while (space_pos == std::string_view::npos) {
    space_pos = std::string_view{header_buf.data(), filled}.find(' ');
    if (space_pos != std::string_view::npos) {
      break;
    }
    if (filled == header_buf.size()) {
      co_return Failure{ProtocolError{}};
    }

    COROSIG_CO_TRY(size_t read, co_await sock.read(r, std::span<char>{header_buf}.subspan(filled)));
    if (read == 0) {
      co_return Failure{EofError{}};
    }
    filled += read;
  }

  uint32_t message_len = 0;
  auto const digits = std::string_view{header_buf.data(), space_pos};
  auto const [parsed_to, ec] = std::from_chars(
      digits.data(),
      digits.data() + digits.size(), // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      message_len,
      16);
  if (ec != std::errc{} ||
      parsed_to !=
          digits.data() + digits.size() // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
      || message_len == 0) {
    co_return Failure{ProtocolError{}};
  }

  COROSIG_CO_TRYV(co_await print(r, "> "));

  size_t const already_read = filled - space_pos - 1;
  if (already_read != 0) {
    COROSIG_CO_TRYV(co_await STDOUT.write(
        r,
        std::string_view{header_buf.data() + space_pos + 1,
                         already_read})); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
  }

  std::array<char, 256> chunk;
  for (uint32_t remaining =
           message_len > already_read ? static_cast<uint32_t>(message_len - already_read) : 0;
       remaining != 0;) {
    std::span<char> window{chunk};
    window = window.first(std::min<size_t>(remaining, chunk.size()));
    COROSIG_CO_TRY(size_t read, co_await sock.read_exact(r, window));
    if (read == 0) {
      co_return Failure{EofError{}};
    }
    COROSIG_CO_TRYV(co_await STDOUT.write(r, std::string_view{chunk.data(), read}));
    remaining -= static_cast<uint32_t>(read);
  }
  COROSIG_CO_TRYV(co_await STDOUT.write(r, "\n"));

  co_return Ok{};
}

/// @brief Receives and prints messages until the peer leaves or violates the protocol, then ends
///        the chat by fulfilling the promise
Fut<void, Error<AllocationError, SyscallError>>
reader_loop(Reactor &r, TcpSocket &sock, Promise<Ending> &done) noexcept {
  while (true) {
    auto result = co_await read_message(r, sock);
    if (result) {
      continue;
    }

    // The chat may have already been ended by the writer due to application shutdown
    if (done.is_set()) {
      co_return Ok{};
    }

    Ending reason =
        result.error().match([](EofError const &) { return Ending::PEER_DISCONNECTED; },
                             [](ProtocolError const &) { return Ending::PROTOCOL_ERROR; },
                             [](auto const &) { return Ending::IO_ERROR; });

    done.set(reason);
    if (!result.error().holds<EofError>()) {
      COROSIG_CO_TRYV(co_await print(r, "{}\n", result.error().description()));
    }
    co_return Ok{};
  }
}

/// @brief Sends messages typed into stdin until the input is closed or the socket fails, then
///        ends the chat by fulfilling the promise
Fut<void, Error<AllocationError, SyscallError>>
writer_loop(Reactor &r, TcpSocket &sock, Promise<Ending> &done) noexcept {
  std::array<char, MAX_MESSAGE_BYTES> buf;

  while (true) {
    auto read_result = co_await STDIN.read(r, buf);
    if (!read_result) {
      if (!done.is_set()) {
        done.set(Ending::IO_ERROR);
        COROSIG_CO_TRYV(
            co_await print(r, "Failed to read the input: {}\n", read_result.error().description()));
      }
      co_return Ok{};
    }

    if (read_result.value() == 0) { // End-of-file on the input (Ctrl-D)
      if (!done.is_set()) {
        done.set(Ending::INPUT_CLOSED);
      }
      co_return Ok{};
    }

    std::string_view message{buf.data(), read_result.value()};
    while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
      message.remove_suffix(1);
    }
    if (message.empty()) {
      continue; // Zero length messages are protocol violations, so blank input is dropped
    }

    std::array<char, MAX_LEN_DIGITS + 1> header;
    auto *const header_end =
        std::format_to_n(header.begin(), header.size(), "{:X} ", message.size()).out;
    std::span<char const> const header_span{
        header.data(),
        static_cast<size_t>(
            header_end - header.data())}; // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)

    auto send_result = co_await sock.write(r, header_span);
    if (send_result) {
      send_result = co_await sock.write(r, message);
    }
    if (!send_result) {
      if (!done.is_set()) {
        done.set(Ending::IO_ERROR);
        COROSIG_CO_TRYV(
            co_await print(r, "Failed to send a message: {}\n", send_result.error().description()));
      }
      co_return Ok{};
    }
  }
}

std::string_view ending_description(Ending ending) noexcept {
  switch (ending) {
  case Ending::PEER_DISCONNECTED:
    return "peer has disconnected";
  case Ending::INPUT_CLOSED:
    return "input was closed";
  case Ending::PROTOCOL_ERROR:
    return "peer violated the message protocol";
  case Ending::IO_ERROR:
    return "input or socket error";
  }
  return "unknown reason";
}

/// @brief Everything which is needed to bring a chat connection up
struct Config {
  bool listen = false;
  uint16_t port = DEFAULT_PORT;

  /// @brief Non-empty when a hostname should be resolved before connecting
  std::string hostname;

  /// @brief Parsed literal address. Only meaningful when hostname is empty
  SockaddrStorage addr = {};
};

/// @brief Builds the dns resolver which consults /etc/hosts and an in-memory cache before
///        actually sending requests over UDP, just like the DnsResolve example does
Fut<dns::Resolver<>, Error<AllocationError, SyscallError>> make_dns_resolver(Reactor &r) noexcept {
  std::array<char, 32> rnd_seed;
  COROSIG_CO_TRYV(co_await read_dev_urandom(r, rnd_seed));
  COROSIG_CO_TRY(auto cacheless_resolver,
                 dns::CachelessResolver::make(rnd_seed, Ipv4Addr{}.to_sockaddr()));

  co_return dns::Resolver{
      dns::Cache<>{r, dns::HOSTS_FILE_PATH, r.allocator()},
      std::move(cacheless_resolver),
  };
}

/// @brief Resolves a hostname into a socket address bound to the given port, preferring A records
///        and falling back to AAAA ones
Fut<SockaddrStorage, Error<AllocationError, SyscallError, dns::ResolveError>>
resolve_hostname(Reactor &r, std::string_view hostname, uint16_t port) noexcept {
  COROSIG_CO_TRY(auto resolver, co_await make_dns_resolver(r));

  // Queries always go to the cloudflare resolver
  SockaddrStorage const dns_server =
      Ipv4Addr::from_groups({1, 1, 1, 1}).to_sockaddr(dns::STANDARD_PORT);
  std::span<SockaddrStorage const, 1> const servers{&dns_server, 1};

  if (auto v4 = co_await resolver.resolve_name1<Ipv4Addr>(r, servers, hostname)) {
    co_return v4.value().address.to_sockaddr(port);
  }

  COROSIG_CO_TRY(auto v6, co_await resolver.resolve_name1<Ipv6Addr>(r, servers, hostname));
  co_return v6.address.to_sockaddr(port);
}

/// @brief Establishes the connection, runs both chat directions until either of them ends the
///        chat, and cancels the other one afterwards
Fut<void, Error<AllocationError, SyscallError, dns::ResolveError>>
chat_session(Reactor &r, Config const &cfg) noexcept {
  COROSIG_CO_TRY(Promise<Ending> done, Promise<Ending>::make(r));

  SockaddrStorage addr = cfg.addr;
  if (!cfg.hostname.empty()) {
    COROSIG_CO_TRYV(co_await print(r, "Resolving {}...\n", cfg.hostname));
    COROSIG_CO_TRY(auto resolved, co_await resolve_hostname(r, cfg.hostname, cfg.port));
    addr = resolved;
  }

  TcpSocket sock;
  if (cfg.listen) {
    COROSIG_CO_TRYV(co_await print(r, "Listening, waiting for a peer to connect...\n"));
    COROSIG_CO_TRY(auto listener, TcpListener::make({.addr = addr}));
    COROSIG_CO_TRY(auto accepted, co_await listener.accept(r));
    sock = std::move(accepted.incoming_connection);
  } else {
    COROSIG_CO_TRYV(co_await print(r, "Connecting to the peer...\n"));
    COROSIG_CO_TRY(auto connected, co_await TcpSocket::connect(r, addr));
    sock = std::move(connected);
  }
  COROSIG_CO_TRYV(
      co_await print(r, "Peer connected! Type messages to send them, press Ctrl-D to exit.\n"));

  // Futures start executing right away and live on this frame, so whichever of the loops is
  // still waiting on I/O when the chat ends can just be cancelled with drop() afterwards
  auto reader = reader_loop(r, sock, done);
  auto writer = writer_loop(r, sock, done);

  // Every regular loop exit fulfills the promise before finishing, so the only way for a loop
  // to be completed already with the promise untouched is a failed startup allocation
  if (!done.is_set() && reader.completed() && writer.completed()) {
    co_return Failure{AllocationError{}};
  }

  Ending const ending = co_await done.get_awaiter();
  COROSIG_CO_TRYV(co_await print(r, "Chat is over: {}\n", ending_description(ending)));

  co_return Ok{};
}

bool is_valid_hostname(std::string_view name) noexcept {
  if (name.empty() || name.size() > 253 || name.front() == '.' || name.back() == '.' ||
      name.front() == '-' || name.back() == '-') {
    return false;
  }
  return std::ranges::all_of(name, [](char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
           c == '-' || c == '_';
  });
}

/// @brief Parses command line arguments, detecting which of them are literals with IpvNAddr
///
/// Anything which is not an IP literal but looks like a hostname (and --listen is off) is kept
/// in the config unresolved, to be looked up with the dns resolver once the session runs
Result<Config, std::string> parse_args(int argc, char **argv) {
  cxxopts::Options cmd_line{
      "P2PChat",
      "A very simple terminal peer-to-peer chat over TcpSocket. Examples:\n"
      "  P2PChat --listen --port 7777\n"
      "  P2PChat --address 127.0.0.1\n"
      "  P2PChat -a friend.example.com -p 7777",
  };
  // clang-format off
  cmd_line.add_options()
      ("l,listen", "bind the given address and wait for a peer to connect instead of connecting to it")
      ("a,address", "IPv4/IPv6 literal or (when connecting) a hostname to look up", cxxopts::value<std::string>())
      ("p,port", "TCP port in range [1, 65535]", cxxopts::value<uint16_t>()->default_value(std::to_string(DEFAULT_PORT)))
      ("h,help", "print usage");
  // clang-format on

  cxxopts::ParseResult const parsed = cmd_line.parse(argc, argv);

  if (parsed.contains("help")) {
    std::cout << cmd_line.help() << "\n";
    return Failure{"exiting"};
  }

  Config cfg;
  cfg.listen = parsed.contains("listen");
  cfg.port = parsed["port"].as<uint16_t>();
  if (cfg.port == 0) {
    return Failure{"port must not be zero"};
  }

  auto given_address = [&]() -> std::string_view {
    if (parsed.contains("address")) {
      // The option was declared as value<std::string>; as<std::string_view> would fail the
      // dynamic_cast inside cxxopts. The view stays valid because `parsed` outlives this function
      return parsed["address"].as<std::string>();
    }
    if (cfg.listen) {
      return "0.0.0.0";
    }
    return "127.0.0.1";
  }();

  if (auto literal = IpvNAddr::parse(given_address)) {
    cfg.addr = literal->to_sockaddr(cfg.port);
    return cfg;
  }

  if (cfg.listen) {
    return Failure{"--listen only accepts IPv4/IPv6 literals to bind"};
  }
  if (!is_valid_hostname(given_address)) {
    return Failure{"address must be an IPv4/IPv6 literal or a valid hostname"};
  }

  cfg.hostname = given_address;
  return cfg;
}

/// @brief Chat is run from inside a signal handler, so it has no way of receiving the parsed
///        arguments except through a global holder
std::optional<Config> g_config;

/// @brief Tells main that the chat ended with an error, since the handler itself cannot set the
///        process exit code
bool g_chat_failed = false;

/// @brief Runs the whole chat on the reactor which the sighandler machinery provides, reporting
///        any error into stdout of the handler context instead of propagating it
Fut<void, Error<AllocationError, SyscallError, dns::ResolveError>> chat_sighandler(Reactor &r,
                                                                                   int) noexcept {
  if (!g_config.has_value()) {
    static_cast<void>(co_await print(r, "Chat failed: no config was provided\n"));
    g_chat_failed = true;
    co_return Ok{};
  }

  auto const result = co_await chat_session(r, *g_config);
  if (!result) {
    static_cast<void>(co_await print(r, "Chat failed: {}\n", result.error().description()));
    g_chat_failed = true;
  }
  co_return Ok{};
}

} // namespace

// NOLINTNEXTLINE (bugprone-exception-escape)
int main(int argc, char **argv) {
  try {
    auto config = parse_args(argc, argv);
    if (!config) {
      std::cerr << "Error: " << config.error() << "\n";
      return EXIT_FAILURE;
    }
    g_config = std::move(config.value());

    corosig::set_sighandler<REACTOR_MEMORY, chat_sighandler>(SIGFPE);
    ::raise(SIGFPE);
    return g_chat_failed ? EXIT_FAILURE : EXIT_SUCCESS;
  } catch (std::exception const &e) { // Catches cxxopts parsing errors among others
    std::cerr << "Error: " << e.what() << "\n";
    return EXIT_FAILURE;
  }
}
