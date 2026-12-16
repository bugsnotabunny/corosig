#ifndef COROSIG_SEMAPHORE_HPP
#define COROSIG_SEMAPHORE_HPP

#include "corosig/reactor/CoroList.hpp"
#include "corosig/reactor/Reactor.hpp"
#include "corosig/util/SetDefaultOnMove.hpp"

#include <boost/intrusive/intrusive_fwd.hpp>
#include <boost/intrusive/options.hpp>
#include <cassert>
#include <coroutine>
#include <cstddef>
#include <functional>
#include <new>
#include <optional>

namespace corosig {

/// @brief Synchronization primitive which helps to limit application parallelism which is usefull
///        to avoid resources exhaustion
struct Semaphore {
  /// @cond internal
  struct BaseAwaiter : CoroListNode {
    BaseAwaiter(Semaphore &semaphore, size_t units) noexcept;

    BaseAwaiter(BaseAwaiter const &) = delete;
    BaseAwaiter(BaseAwaiter &&) = delete;
    BaseAwaiter &operator=(BaseAwaiter const &) = delete;
    BaseAwaiter &operator=(BaseAwaiter &&) = delete;

    ~BaseAwaiter() override = default;

    /// @brief Resume underlying coroutine
    void resume_coro() noexcept override;

    [[nodiscard]] bool await_ready() noexcept;
    void await_suspend(std::coroutine_handle<> h) noexcept;

    Semaphore &semaphore;
    size_t units;
    std::coroutine_handle<> waiting_coro = nullptr;
  };
  /// @endcond

public:
  /// @brief Releases acquired units from semaphore when destroyed
  /// @warning Moving the semaphore while one of its holders is alive is unsafe: the holder frees
  ///          units back into the semaphore object it was acquired from, not the moved-to one
  struct Holder {
    Holder(Holder const &) = delete;
    Holder(Holder &&) = default;
    Holder &operator=(Holder const &) = delete;
    Holder &operator=(Holder &&rhs) noexcept {
      if (this != &rhs) {
        this->~Holder();
        new (this) Holder{std::move(rhs)};
      }
      return *this;
    }

    ~Holder();

    /// @brief Releases acquired units from semaphore on call
    void reset() noexcept;

  private:
    friend Semaphore;
    Holder(Semaphore &semaphore, size_t units) noexcept;

    SetDefaultOnMove<size_t, 0> m_units;
    SetDefaultOnMove<Semaphore *, nullptr> m_semaphore;
  };

  /// @brief   Awaits for specified units count to become available in semaphore
  /// @warning Methods within this type are not really intended to be called directly in user code.
  ///          Prefer sticking to just operator co_await
  /// @warning Moving the semaphore while such awaiter is alive or suspended on it is unsafe: the
  ///          resulting holder would refer to the moved-from semaphore
  struct [[nodiscard("forgot to await?")]] HolderAwaiter : private BaseAwaiter {
    ~HolderAwaiter() override = default;

    using BaseAwaiter::resume_coro;

    using BaseAwaiter::await_ready;
    using BaseAwaiter::await_suspend;
    [[nodiscard]] Holder await_resume() const noexcept;

  private:
    friend Semaphore;
    using BaseAwaiter::BaseAwaiter;
  };

  /// @brief   Awaits for specified units count to become available in semaphore
  /// @warning Methods within this type are not really intended to be called directly in user code.
  ///          Prefer sticking to just operator co_await
  struct [[nodiscard("forgot to await?")]] TakeAwaiter : private BaseAwaiter {
    ~TakeAwaiter() override = default;

    using BaseAwaiter::resume_coro;

    using BaseAwaiter::await_ready;
    using BaseAwaiter::await_suspend;
    void await_resume() const noexcept;

  private:
    friend Semaphore;
    using BaseAwaiter::BaseAwaiter;
  };

  /// @brief Construct a semaphore with given reactor to schedule tasks with and specified amount of
  ///        maximum units amount
  Semaphore(Reactor &, size_t max_parallelism) noexcept;

  Semaphore(Semaphore const &) = delete;
  Semaphore &operator=(Semaphore const &) = delete;

  Semaphore(Semaphore &&) noexcept = default;
  Semaphore &operator=(Semaphore &&) noexcept = default;

  ~Semaphore();

  /// @brief Tell if requested amount of units could be allocated right now
  [[nodiscard]] bool would_block(size_t units) const noexcept;

  /// @brief Get amount maximum amount of units to be allocated
  [[nodiscard]] size_t max_parallelism() const noexcept;

  /// @brief Get amount of currently allocated units
  [[nodiscard]] size_t current_parallelism() const noexcept;

  /// @brief Immediately get Holder for specified units count or nullopt if such amount is not
  ///        awailable right now
  [[nodiscard]] std::optional<Holder> try_hold(size_t units) noexcept;

  /// @brief Await for specified units count to become available in semaphore
  [[nodiscard]] HolderAwaiter hold(size_t units) noexcept;

  /// @brief Immediately take specified units count or return false if such amount is not
  ///        available right now. Taken units shall be released manually via free()
  [[nodiscard]] bool try_take(size_t units) noexcept;

  /// @brief Await for specified units count to become available in semaphore. Taken units shall
  ///        be released manually via free()
  [[nodiscard]] TakeAwaiter take(size_t units) noexcept;

  /// @brief Release specified units count back to semaphore, waking up pending waiters if possible
  void free(size_t units) noexcept;

private:
  void take_units(size_t units) noexcept;

  using waiters_queue_type =
      boost::intrusive::list<BaseAwaiter, boost::intrusive::constant_time_size<false>>;

  SetDefaultOnMove<size_t, 0> m_max_parallelism;
  SetDefaultOnMove<size_t, 0> m_current_parallelism;
  waiters_queue_type m_waiters;
  std::reference_wrapper<Reactor> m_reactor;
};

} // namespace corosig

#endif
