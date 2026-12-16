#ifndef COROSIG_CORO_HPP
#define COROSIG_CORO_HPP

#include "corosig/ErrorTypes.hpp"
#include "corosig/Result.hpp" // IWYU pragma: export
#include "corosig/reactor/CoroList.hpp"
#include "corosig/reactor/Reactor.hpp" // IWYU pragma: export
#include "corosig/reactor/SleepList.hpp"

#include <cassert>
#include <concepts>
#include <coroutine>
#include <cstddef>
#include <new>
#include <type_traits>
#include <utility>

namespace corosig {

template <typename T, typename E>
struct Fut;

namespace detail {

template <typename T>
concept NotReactor = !std::same_as<Reactor, T>;

template <typename T, typename E>
struct CoroutinePromiseType : CoroListNode {
  /// @brief Construct new coroutine promise bound to reactor
  /// @note For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  explicit CoroutinePromiseType(Reactor &reactor, NotReactor auto const &...) noexcept
      : m_reactor{reactor},
        m_needs_dealloc{std::exchange(reactor.ref_current_coro_was_allocated(), false)} {
  }

  /// @brief Construct new coroutine promise bound to reactor. This overload is used when some
  ///         object's method is declared as coroutine
  /// @note For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  CoroutinePromiseType(NotReactor auto const &,
                       Reactor &reactor,
                       NotReactor auto const &...) noexcept
      : CoroutinePromiseType{reactor} {
  }

  CoroutinePromiseType(CoroutinePromiseType const &) = delete;
  CoroutinePromiseType(CoroutinePromiseType &&) = delete;
  CoroutinePromiseType &operator=(CoroutinePromiseType const &) = delete;
  CoroutinePromiseType &operator=(CoroutinePromiseType &&) = delete;

  ~CoroutinePromiseType() override = default;

  /// @brief Allocate new coroutine frame using allocator from reactor
  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  static void *operator new(size_t n,
                            std::align_val_t align,
                            Reactor &reactor,
                            NotReactor auto const &...) noexcept {
    assert(reactor.ref_current_coro_was_allocated() == false);
    auto *res = reactor.allocator().allocate(n, static_cast<size_t>(align));
    reactor.ref_current_coro_was_allocated() = res != nullptr;
    return res;
  }

  /// @brief Allocate new coroutine frame using allocator from reactor. This overload is used when
  ///         some object's method is declared as coroutine
  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  static void *operator new(size_t n,
                            std::align_val_t align,
                            NotReactor auto const &,
                            Reactor &reactor,
                            NotReactor auto const &...) noexcept {
    return CoroutinePromiseType::operator new(n, std::align_val_t{align}, reactor);
  }

  /// @brief Allocate new coroutine frame using allocator from reactor
  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  static void *operator new(size_t n, Reactor &reactor, NotReactor auto const &...) noexcept {
    return CoroutinePromiseType::operator new(
        n, std::align_val_t{alignof(std::max_align_t)}, reactor);
  }

  /// @brief Allocate new coroutine frame using allocator from reactor. This overload is used when
  ///         some object's method is declared as coroutine
  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  static void *operator new(size_t n,
                            NotReactor auto const &,
                            Reactor &reactor,
                            NotReactor auto const &...) noexcept {
    return CoroutinePromiseType::operator new(
        n, std::align_val_t{alignof(std::max_align_t)}, reactor);
  }

  /// @brief Noop
  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  static void operator delete(void *) noexcept {
    // nothing to do in here since reactor is not accessible. instead, a coro frame is released when
    // future is destroyed
  }

  /// @brief Resume underlying coroutine
  void resume_coro() noexcept override { // NOLINT (false-report)
    return std::coroutine_handle<CoroutinePromiseType>::from_promise(*this).resume();
  }

  /// @brief Add this as a CoroListNode into reactor to be executed later
  void yield_to_reactor() noexcept {
    m_reactor.schedule(*this);
  }

  /// @brief Add this SleepListNode into reactor to be executed later, when time comes
  void queue_to_reactor(SleepListNode &node) noexcept {
    m_reactor.schedule_when_time_passes(node);
  }

  /// @brief Add this PollListNode into reactor to be executed later, when event becomes awailable
  void poll_to_reactor(PollListNode &node) noexcept {
    m_reactor.schedule_when_ready(node);
  }

  /// @brief Call an abort. Corosig expects no exceptions to be thrown around since they are not
  ///         safe to throw in sighandlers.
  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  [[noreturn]] static void unhandled_exception() noexcept {
    std::abort();
  }

  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  Fut<T, E> get_return_object() noexcept;

  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  static Fut<T, E> get_return_object_on_allocation_failure() noexcept;

  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  auto initial_suspend() noexcept {
    return std::suspend_never{};
  }

  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  auto final_suspend() noexcept {
    struct ReturnControlToCaller {
      static bool await_ready() noexcept {
        return false;
      }

      static auto await_suspend(std::coroutine_handle<CoroutinePromiseType> self) noexcept {
        return self.promise().m_waiting_coro;
      }

      static void await_resume() noexcept {
      }
    };

    // coro frame must be destroyed in Fut dtor so we don't let it fall off the end here
    return ReturnControlToCaller{};
  }

  /// @brief Return a value form coroutine
  /// @note C++20 coroutine's required method. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  template <std::convertible_to<Result<T, E>> U>
  void return_value(U &&value) noexcept {
    // NOLINTBEGIN (false-report)
    assert(m_future != nullptr);
    assert(!m_future->completed());
    assert(!m_waiting_coro.done());
    m_future->m_result.~Result();
    new (&m_future->m_result) Result<T, E>{std::forward<U>(value)};
    // NOLINTEND (false-report)
  }

private:
  friend struct Fut<T, E>;

  std::coroutine_handle<> m_waiting_coro = std::noop_coroutine();
  Reactor &m_reactor;
  Fut<T, E> *m_future = nullptr;
  bool m_needs_dealloc;
};

} // namespace detail

/// @brief A result, which will become available in the future
template <typename T = void, typename E = AllocationError>
struct [[nodiscard("forgot to await?")]] Fut {
  /// @note C++20 coroutine's required typedef. For more detailed explanation check
  ///        https://en.cppreference.com/w/cpp/language/coroutines.html
  using promise_type = detail::CoroutinePromiseType<T, E>;

  /// @brief Create a future which is already ready. Usefull to guarantee that no coroutine frame is
  ///        allocated
  template <typename U>
  static Fut make_ready(U &&result) noexcept {
    return Fut<T, E>{std::forward<U>(result)};
  }

  /// @brief Create a future representing an allocation failure
  static Fut make_failed_to_allocate() noexcept {
    return make_ready(Failure{AllocationError{}});
  }

  Fut(Fut const &) = delete;
  Fut(Fut &&rhs) noexcept
      : m_handle{std::exchange(rhs.m_handle, nullptr)},
        m_result{std::move(rhs.result())} {
    if (m_handle) {
      promise().m_future = this;
    }
  }

  Fut &operator=(Fut const &) = delete;
  Fut &operator=(Fut &&rhs) noexcept {
    if (this != &rhs) {
      this->~Fut();
      new (this) Fut{std::move(rhs)};
    }
    return *this;
  }

  ~Fut() {
    drop();
  }

  void drop() noexcept {
    if (m_handle != nullptr) {
      Reactor &reactor = promise().m_reactor;
      void *addr = m_handle.address();
      bool needs_dealloc = promise().m_needs_dealloc;
      m_handle.destroy();
      m_handle = nullptr;
      if (needs_dealloc) {
        reactor.allocator().deallocate(addr);
      }
    }
  }

  /// @brief Tell if future is already available. General-purpose code shall not use this method
  ///         and just simply co_await a future
  [[nodiscard]] bool completed() const noexcept {
    return !m_result.is_nothing();
  }

  /// @brief Get underlying result
  /// @warn  Result is nothing if call to completed() evaluates to false
  [[nodiscard]] Result<T, E> &result() noexcept {
    return m_result;
  }

  /// @brief Get underlying result
  /// @warn  Result is nothing if call to completed() evaluates to false
  [[nodiscard]] Result<T, E> const &result() const noexcept {
    return m_result;
  }

  /// @brief Run reactor's event loop until this future is ready and there is no more tasks in
  ///        reactor
  /// @returns The result value or error
  Result<T, extend_error<E, SyscallError>> block_on() && noexcept {
    while (!completed()) {
      COROSIG_TRYV(promise().m_reactor.do_event_loop_iteration());
    }
    return std::move(m_result);
  }

  /// @brief Await for result inside this future to become available
  /// @returns Awaiter that moves result out of the future
  auto operator co_await() && noexcept {
    return Awaiter<false>{*this};
  }

  /// @brief Get awaiter that preserves result in the future after completion
  /// @returns Awaiter that keeps result in future for later access via result() method
  /// @warn  It is user's responsibility to extend future's lifetime until the awaiter is ready if
  ///        it is awaited
  auto preserving_awaiter() & noexcept {
    return Awaiter<true>{*this};
  }

private:
  /// @cond internal
  template <bool PRESERVE_RESULT>
  struct Awaiter {
    Awaiter(Awaiter const &) = delete;
    Awaiter(Awaiter &&) = delete;
    Awaiter &operator=(Awaiter const &) = delete;
    Awaiter &operator=(Awaiter &&) = delete;

    [[nodiscard]] bool await_ready() const noexcept {
      return m_future.completed();
    }

    void await_suspend(std::coroutine_handle<> h) const noexcept {
      m_future.promise().m_waiting_coro = h;
    }

    Result<T, E> await_resume() const noexcept
      requires(!PRESERVE_RESULT)
    {
      assert(!m_future.m_result.is_nothing());
      return std::move(m_future.m_result);
    }

    void await_resume() const noexcept
      requires PRESERVE_RESULT
    {
    }

  private:
    friend Fut;
    explicit Awaiter(Fut &future) noexcept
        : m_future{future} {
    }

    Fut &m_future;
  };
  /// @endcond

  explicit Fut(std::coroutine_handle<promise_type> handle) noexcept
      : m_handle{handle} {
    promise().m_future = this;
  }

  template <typename U>
    requires(!std::same_as<Fut, std::decay_t<U>>)
  explicit Fut(U &&result) noexcept
      : m_result{std::forward<U>(result)} {
  }

  promise_type &promise() noexcept {
    return m_handle.promise();
  }

  promise_type const &promise() const noexcept {
    return m_handle.promise();
  }

  friend promise_type;

  std::coroutine_handle<promise_type> m_handle = nullptr;
  Result<T, E> m_result = {};
};

template <typename T, typename E>
Fut<T, E> detail::CoroutinePromiseType<T, E>::get_return_object() noexcept {
  return Fut<T, E>{
      std::coroutine_handle<CoroutinePromiseType>::from_promise(*this),
  };
}

template <typename T, typename E>
Fut<T, E> detail::CoroutinePromiseType<T, E>::get_return_object_on_allocation_failure() noexcept {
  return Fut<T, E>::make_failed_to_allocate();
}

} // namespace corosig

#endif
