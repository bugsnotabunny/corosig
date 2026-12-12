#ifndef COROSIG_CHANNEL_HPP
#define COROSIG_CHANNEL_HPP

#include "corosig/reactor/CoroList.hpp"
#include "corosig/reactor/Reactor.hpp"

#include <boost/container/static_vector.hpp>
#include <boost/intrusive/intrusive_fwd.hpp>
#include <boost/intrusive/options.hpp>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <type_traits>

namespace corosig {

/// @brief
template <typename T, size_t BUFFER = 0>
  requires(std::is_nothrow_move_constructible_v<T>)
struct Channel {
public:
  /// @brief
  /// @warning Methods within this type are not really intended to be called directly in user code.
  ///          Prefer sticking to just operator co_await
  struct [[nodiscard("forgot to await?")]] PushAwaiter : public CoroListNode {
    ~PushAwaiter() override = default;

    /// @brief Resume underlying coroutine
    void resume_coro() noexcept override;

    [[nodiscard]] bool await_ready() noexcept;
    void await_suspend(std::coroutine_handle<> h) noexcept;
    void await_resume() const noexcept;

  private:
    friend Channel;

    T m_value;
    std::coroutine_handle<> m_waiting_coro = nullptr;
    Channel &m_channel;
  };

  /// @brief
  /// @warning Methods within this type are not really intended to be called directly in user code.
  ///          Prefer sticking to just operator co_await
  struct [[nodiscard("forgot to await?")]] PullAwaiter : public CoroListNode {
    ~PullAwaiter() override = default;

    /// @brief Resume underlying coroutine
    void resume_coro() noexcept override;

    [[nodiscard]] bool await_ready() noexcept;
    void await_suspend(std::coroutine_handle<> h) noexcept;
    T await_resume() const noexcept;

  private:
    friend Channel;

    T m_value;
    std::coroutine_handle<> m_waiting_coro = nullptr;
    Channel &m_channel;
  };

  /// @brief
  Channel(Reactor &, size_t max_parallelism) noexcept;

  Channel(Channel const &) = delete;
  Channel &operator=(Channel const &) = delete;

  Channel(Channel &&) noexcept = default;
  Channel &operator=(Channel &&) noexcept = default;

  ~Channel();

  /// @brief
  [[nodiscard]] bool push_would_block() noexcept;

  /// @brief
  [[nodiscard]] bool try_push(T value) noexcept;

  /// @brief
  [[nodiscard]] PushAwaiter push(T value) noexcept;

  /// @brief
  [[nodiscard]] bool pull_would_block() noexcept;

  /// @brief
  [[nodiscard]] std::optional<T> try_pull(T value) noexcept;

  /// @brief
  [[nodiscard]] PushAwaiter pull(T value) noexcept;

private:
  boost::intrusive::list<PullAwaiter, boost::intrusive::constant_time_size<false>> m_pullers;
  boost::intrusive::list<PushAwaiter, boost::intrusive::constant_time_size<false>> m_pushers;
  std::reference_wrapper<Reactor> m_reactor;
  [[no_unique_address]] boost::container::static_vector<T, BUFFER> m_buffer;
};

} // namespace corosig

#endif
