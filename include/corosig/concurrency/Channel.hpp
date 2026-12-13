#ifndef COROSIG_CHANNEL_HPP
#define COROSIG_CHANNEL_HPP

#include "corosig/Result.hpp"
#include "corosig/reactor/CoroList.hpp"
#include "corosig/reactor/Reactor.hpp"

#include <boost/container/static_vector.hpp>
#include <boost/intrusive/intrusive_fwd.hpp>
#include <boost/intrusive/options.hpp>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <exception>
#include <functional>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace corosig {

/// @brief Error type returned to an awaiter when its channel is destroyed before the handover
struct BrokenChannel {
  auto operator<=>(BrokenChannel const &) const noexcept = default;

  [[nodiscard]] static std::string_view description() noexcept {
    return "Broken channel";
  }
};

/// @brief A FIFO rendezvous/buffered channel for passing values of type T between coroutines
/// @details Values are handed over in FIFO order. With BUFFER == 0 the channel is unbuffered, so
///          every push completes only once a puller takes the value (and the other way round).
///          Otherwise up to BUFFER values may be buffered inside the channel itself before pushes
///          start suspending.
///          Awaiting on push()/pull() suspends the calling coroutine until the handover happens,
///          so both sides are woken by the reactor, never by each other directly.
///          Destroying the channel does not require awaiters to be resolved first: every pending
///          awaiter is woken up. A suspended pusher loses its value silently, while a suspended
///          puller gets a value built from Failure{BrokenChannel{}} if T is able to hold the error
///          (make it `Result<..., BrokenChannel>` to use this), and terminates the program
///          otherwise. Values still buffered inside the channel are dropped as well
template <typename T, size_t BUFFER = 0>
  requires(std::is_nothrow_move_constructible_v<T>)
struct Channel {
  constexpr static bool CAN_PROPAGATE_BREAKAGE = std::convertible_to<Failure<BrokenChannel &&>, T>;

  /// @brief Awaiter returned by push(), suspends the caller until the value is taken by a puller
  ///        or accepted into the internal buffer
  /// @warning Methods within this type are not really intended to be called directly in user code.
  ///          Prefer sticking to just operator co_await
  struct [[nodiscard("forgot to await?")]] PushAwaiter : public CoroListNode {
    /// @brief Resume underlying coroutine
    void resume_coro() noexcept override {
      return m_waiting_coro.resume();
    }

    [[nodiscard]] bool await_ready() noexcept {
      return m_channel.place_value(m_value);
    }

    void await_suspend(std::coroutine_handle<> h) noexcept {
      m_waiting_coro = h;
      m_channel.m_pushers.push_back(*this);
    }

    void await_resume() const noexcept {
    }

    ~PushAwaiter() override = default;

  private:
    friend Channel;

    PushAwaiter(Channel &channel, T value) noexcept
        : m_value{std::move(value)},
          m_channel{channel} {
    }

    T m_value;
    std::coroutine_handle<> m_waiting_coro = nullptr;
    Channel &m_channel;
  };

  /// @brief Awaiter returned by pull(), suspends the caller until a value becomes available
  /// @warning Methods within this type are not really intended to be called directly in user code.
  ///          Prefer sticking to just operator co_await
  /// @warning If the channel was destroyed while this awaiter was suspended, the returned value
  ///          is constructed from Failure{BrokenChannel{}} when T can hold that error, and the
  ///          program is terminated otherwise
  struct [[nodiscard("forgot to await?")]] PullAwaiter : public CoroListNode {
    /// @brief Resume underlying coroutine
    void resume_coro() noexcept override {
      return m_waiting_coro.resume();
    }

    [[nodiscard]] bool await_ready() noexcept {
      return m_channel.take_value(m_value);
    }

    void await_suspend(std::coroutine_handle<> h) noexcept {
      m_waiting_coro = h;
      m_channel.m_pullers.push_back(*this);
    }

    T await_resume() noexcept {
      if constexpr (CAN_PROPAGATE_BREAKAGE) {
        if (m_broken) [[unlikely]] {
          return T{Failure{BrokenChannel{}}};
        }
      }
      assert(m_value != std::nullopt);
      return std::forward<T>(*m_value);
    }

    ~PullAwaiter() override = default;

  private:
    friend Channel;

    explicit PullAwaiter(Channel &channel) noexcept
        : m_channel{channel} {
    }

    std::coroutine_handle<> m_waiting_coro = nullptr;
    Channel &m_channel;
    [[no_unique_address]] std::optional<T> m_value;
    [[no_unique_address]] bool m_broken = false;
  };

  /// @brief Construct a channel bound to the given reactor
  /// @param reactor  Reactor used to wake up coroutines suspended on this channel
  explicit Channel(Reactor &reactor) noexcept
      : m_reactor{reactor} {
  }

  Channel(Channel const &) = delete;
  Channel &operator=(Channel const &) = delete;

  /// @warning Moving the channel while some pusher or puller is suspended on it is unsafe: those
  ///          awaiters keep referring to the moved-from channel
  Channel(Channel &&) noexcept = default;
  Channel &operator=(Channel &&) noexcept = default;

  /// @brief Destroy the channel, waking up every still suspended awaiter. Buffered values and the
  ///        values carried by suspended pushers are dropped, and suspended pullers either receive a
  ///        value built from Failure{BrokenChannel{}} or terminate the program if T cannot hold it
  /// @warning The reactor must outlive the channel, since awaiters are resumed through it
  ~Channel() {
    while (!m_pushers.empty()) {
      auto &pusher = m_pushers.front();
      m_pushers.pop_front();
      m_reactor.get().schedule(pusher);
    }

    while (!m_pullers.empty()) {
      auto &puller = m_pullers.front();
      m_pullers.pop_front();

      if constexpr (std::convertible_to<Failure<BrokenChannel &&>, T>) {
        puller.m_broken = true;
      } else {
        std::terminate();
      }

      m_reactor.get().schedule(puller);
    }
  }

  /// @brief Tell if a push of one more value would suspend the caller
  /// @note  An unbuffered channel blocks on push until a puller shows up, so this is only false
  ///        while somebody is already waiting to receive
  [[nodiscard]] bool push_would_block() noexcept {
    if constexpr (BUFFER != 0) {
      return m_pullers.empty() && m_buffer.size() >= BUFFER;
    } else {
      return m_pullers.empty();
    }
  }

  /// @brief Push the value without ever suspending the caller
  /// @return true if the value was taken by a waiting puller or buffered, false if it was
  ///         rejected
  /// @warning A rejected value is destroyed, since it is moved into this call. Use
  ///          push_would_block() first if the value must survive a failed push
  [[nodiscard]] bool try_push(T value) noexcept {
    return place_value(value);
  }

  /// @brief Push the value, suspending the caller until a puller takes it or it fits the buffer
  /// @return An awaiter which yields nothing when awaited
  [[nodiscard]] PushAwaiter push(T value) noexcept {
    return PushAwaiter{*this, std::move(value)};
  }

  /// @brief Tell if a pull would suspend the caller
  [[nodiscard]] bool pull_would_block() noexcept {
    if constexpr (BUFFER != 0) {
      return m_buffer.empty() && m_pushers.empty();
    } else {
      return m_pushers.empty();
    }
  }

  /// @brief Pull a value without ever suspending the caller
  /// @return The pulled value, or nullopt if nothing is buffered and no pusher is waiting
  [[nodiscard]] std::optional<T> try_pull() noexcept {
    std::optional<T> result;
    if (!take_value(result)) {
      return std::nullopt;
    }
    return result;
  }

  /// @brief Pull a value, suspending the caller until one is pushed or taken from the buffer
  /// @return An awaiter which yields the pulled value when awaited
  [[nodiscard]] PullAwaiter pull() noexcept {
    return PullAwaiter{*this};
  }

private:
  bool place_value(T &value) noexcept {
    if (!m_pullers.empty()) {
      auto &puller = m_pullers.front();
      m_pullers.pop_front();
      puller.m_value.emplace(std::move(value));
      m_reactor.get().schedule(puller);
      return true;
    }

    if constexpr (BUFFER != 0) {
      if (m_buffer.size() < BUFFER) {
        m_buffer.push_back(std::move(value));
        return true;
      }
    }

    return false;
  }

  void wake_pushers() noexcept
    requires(BUFFER != 0)
  {
    while (!m_pushers.empty() && m_buffer.size() < BUFFER) {
      auto &pusher = m_pushers.front();
      m_pushers.pop_front();
      m_buffer.push_back(std::move(pusher.m_value));
      m_reactor.get().schedule(pusher);
    }
  }

  bool take_value(std::optional<T> &destination) noexcept {
    if constexpr (BUFFER != 0) {
      if (!m_buffer.empty()) {
        destination.emplace(std::move(m_buffer.front()));
        m_buffer.erase(m_buffer.begin());
        wake_pushers();
        return true;
      }
    }

    if (!m_pushers.empty()) {
      auto &pusher = m_pushers.front();
      m_pushers.pop_front();
      destination.emplace(std::move(pusher.m_value));
      m_reactor.get().schedule(pusher);
      return true;
    }

    return false;
  }

  boost::intrusive::list<PullAwaiter, boost::intrusive::constant_time_size<false>> m_pullers;
  boost::intrusive::list<PushAwaiter, boost::intrusive::constant_time_size<false>> m_pushers;
  std::reference_wrapper<Reactor> m_reactor;
  [[no_unique_address]] std::conditional_t<BUFFER == 0,
                                           std::monostate,
                                           boost::container::static_vector<T, BUFFER>> m_buffer;
};

} // namespace corosig

#endif
