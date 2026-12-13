#include "corosig/concurrency/Semaphore.hpp"

#include "corosig/Coro.hpp"
#include "corosig/reactor/Reactor.hpp"
#include "corosig/testing/Signals.hpp"

namespace {

using namespace corosig;

} // namespace

COROSIG_SIGHANDLER_TEST_CASE("Construction and basic properties") {
  constexpr size_t MAX_UNITS = 5;
  Semaphore sem{reactor, MAX_UNITS};

  COROSIG_REQUIRE(sem.max_parallelism() == MAX_UNITS);
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
  COROSIG_REQUIRE(!sem.would_block(1));
  COROSIG_REQUIRE(!sem.would_block(MAX_UNITS));
  COROSIG_REQUIRE(sem.would_block(MAX_UNITS + 1));
}

COROSIG_SIGHANDLER_TEST_CASE("try_hold success") {
  constexpr size_t MAX_UNITS = 5;
  Semaphore sem(reactor, MAX_UNITS);

  auto holder1 = sem.try_hold(3);
  COROSIG_REQUIRE(holder1.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  auto holder2 = sem.try_hold(2);
  COROSIG_REQUIRE(holder2.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 5);

  COROSIG_REQUIRE(sem.would_block(1));
}

COROSIG_SIGHANDLER_TEST_CASE("try_hold failure") {
  constexpr size_t MAX_UNITS = 5;
  Semaphore sem{reactor, MAX_UNITS};

  auto holder1 = sem.try_hold(MAX_UNITS);
  COROSIG_REQUIRE(holder1.has_value());

  auto holder2 = sem.try_hold(1);
  COROSIG_REQUIRE(!holder2.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == MAX_UNITS);
}

COROSIG_SIGHANDLER_TEST_CASE("Holder destruction frees units") {
  constexpr size_t MAX_UNITS = 5;
  Semaphore sem{reactor, MAX_UNITS};

  {
    auto holder = sem.try_hold(3);
    COROSIG_REQUIRE(holder.has_value());
    COROSIG_REQUIRE(sem.current_parallelism() == 3);
  }

  COROSIG_REQUIRE(sem.current_parallelism() == 0);

  auto holder = sem.try_hold(MAX_UNITS);
  COROSIG_REQUIRE(holder.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == MAX_UNITS);
}

COROSIG_SIGHANDLER_TEST_CASE("Multiple holders") {
  constexpr size_t MAX_UNITS = 5;
  Semaphore sem{reactor, MAX_UNITS};

  auto holder1 = sem.try_hold(2);
  auto holder2 = sem.try_hold(2);
  auto holder3 = sem.try_hold(1);

  COROSIG_REQUIRE(holder1.has_value());
  COROSIG_REQUIRE(holder2.has_value());
  COROSIG_REQUIRE(holder3.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 5);

  auto holder4 = sem.try_hold(1);
  COROSIG_REQUIRE(!holder4.has_value());

  holder1.reset();
  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  auto holder5 = sem.try_hold(2);
  COROSIG_REQUIRE(holder5.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 5);
}

COROSIG_SIGHANDLER_TEST_CASE("awaiter ready when units available") {
  constexpr size_t MAX_UNITS = 3;

  Semaphore sem{reactor, MAX_UNITS};
  {
    auto awaiter = sem.hold(2);
    COROSIG_REQUIRE(awaiter.await_ready());
    // Calling await_ready without resume at some point later is not an intended use case. In
    // practice, these methods should only be called via co_await operator
    auto holder = awaiter.await_resume();
  }

  auto holder = sem.try_hold(2);
  COROSIG_REQUIRE(holder.has_value());

  auto awaiter2 = sem.hold(2);
  COROSIG_REQUIRE(!awaiter2.await_ready());
}

COROSIG_SIGHANDLER_TEST_CASE("awaiter suspends when no units available") {
  constexpr size_t MAX_UNITS = 3;
  Semaphore sem{reactor, MAX_UNITS};

  // Take all units
  auto holder = sem.try_hold(MAX_UNITS);
  COROSIG_REQUIRE(holder.has_value());

  auto awaiter = sem.hold(1);

  // Should not be ready
  COROSIG_REQUIRE(!awaiter.await_ready());
}

COROSIG_SIGHANDLER_TEST_CASE("FIFO ordering of waiters") {
  constexpr size_t MAX_UNITS = 2;
  Semaphore sem{reactor, MAX_UNITS};

  auto holder1 = sem.try_hold(MAX_UNITS);
  COROSIG_REQUIRE(holder1.has_value());

  auto await_hold = [](Reactor &, Semaphore &sem) -> Fut<void> {
    (void)co_await sem.hold(1);
    co_return Ok{};
  };

  auto awaiter1 = await_hold(reactor, sem);
  auto awaiter2 = await_hold(reactor, sem);
  auto awaiter3 = await_hold(reactor, sem);

  COROSIG_REQUIRE(!awaiter1.completed());
  COROSIG_REQUIRE(!awaiter2.completed());
  COROSIG_REQUIRE(!awaiter3.completed());

  holder1.reset();

  COROSIG_REQUIRE(reactor.do_event_loop_iteration());

  COROSIG_REQUIRE(awaiter1.completed());
  COROSIG_REQUIRE(awaiter2.completed());
  COROSIG_REQUIRE(awaiter3.completed());
}

COROSIG_SIGHANDLER_TEST_CASE("Exact unit matching") {
  Semaphore sem(reactor, 5);

  // Take specific units
  auto holder1 = sem.try_hold(3);
  COROSIG_REQUIRE(holder1.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  // Try to take more than available
  auto holder2 = sem.try_hold(3);
  COROSIG_REQUIRE(!holder2.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  // But should be able to take exactly what's left
  auto holder3 = sem.try_hold(2);
  COROSIG_REQUIRE(holder3.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 5);
}

COROSIG_SIGHANDLER_TEST_CASE("Large unit requests") {
  Semaphore sem(reactor, 100);

  auto holder1 = sem.try_hold(50);
  COROSIG_REQUIRE(holder1.has_value());

  auto holder2 = sem.try_hold(50);
  COROSIG_REQUIRE(holder2.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 100);

  COROSIG_REQUIRE(sem.would_block(1));

  holder1.reset();
  COROSIG_REQUIRE(sem.current_parallelism() == 50);

  auto holder3 = sem.try_hold(50);
  COROSIG_REQUIRE(holder3.has_value());
  COROSIG_REQUIRE(sem.current_parallelism() == 100);
}

COROSIG_SIGHANDLER_TEST_CASE("Zero max parallelism") {
  Semaphore sem{reactor, 0};

  COROSIG_REQUIRE(sem.max_parallelism() == 0);
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
  COROSIG_REQUIRE(!sem.would_block(0));
  COROSIG_REQUIRE(sem.would_block(1));

  auto holder = sem.try_hold(0);
  COROSIG_REQUIRE(holder.has_value());
}

COROSIG_SIGHANDLER_TEST_CASE("Move semantics") {
  Semaphore sem{reactor, 5};

  auto holder1 = *sem.try_hold(3); // NOLINT
  auto holder2 = std::move(holder1);

  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  holder1.reset(); // NOLINT
  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  holder2.reset();
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("try_take and free") {
  Semaphore sem{reactor, 5};

  COROSIG_REQUIRE(sem.try_take(3));
  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  COROSIG_REQUIRE(sem.try_take(2));
  COROSIG_REQUIRE(sem.current_parallelism() == 5);

  COROSIG_REQUIRE(sem.would_block(1));
  COROSIG_REQUIRE(!sem.try_take(1));
  COROSIG_REQUIRE(sem.current_parallelism() == 5);

  sem.free(3);
  COROSIG_REQUIRE(sem.current_parallelism() == 2);

  sem.free(2);
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
  COROSIG_REQUIRE(!sem.would_block(5));
}

COROSIG_SIGHANDLER_TEST_CASE("Zero unit take requests") {
  Semaphore sem{reactor, 3};

  COROSIG_REQUIRE(sem.try_take(0));
  COROSIG_REQUIRE(sem.current_parallelism() == 0);

  auto awaiter = sem.take(0);
  COROSIG_REQUIRE(awaiter.await_ready());
  // Calling await_ready without resume at some point later is not an intended use case. In
  // practice, these methods should only be called via co_await operator
  awaiter.await_resume();
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("take awaiter ready when units available") {
  Semaphore sem{reactor, 3};

  auto awaiter = sem.take(2);
  COROSIG_REQUIRE(awaiter.await_ready());
  awaiter.await_resume();

  // unlike Holder, taken units are not released when awaiter goes out of scope
  COROSIG_REQUIRE(sem.current_parallelism() == 2);

  auto awaiter2 = sem.take(2);
  COROSIG_REQUIRE(!awaiter2.await_ready());

  sem.free(2);
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("take awaiter suspends when no units available") {
  Semaphore sem{reactor, 3};

  auto holder = sem.try_hold(3);
  COROSIG_REQUIRE(holder.has_value());

  auto awaiter = sem.take(1);
  COROSIG_REQUIRE(!awaiter.await_ready());

  holder.reset();
}

COROSIG_SIGHANDLER_TEST_CASE("take waiter is resumed when units are freed") {
  Semaphore sem{reactor, 2};

  auto holder = sem.try_hold(2);
  COROSIG_REQUIRE(holder.has_value());

  auto await_take = [](Reactor &, Semaphore &sem) -> Fut<void> {
    co_await sem.take(1);
    COROSIG_REQUIRE(sem.current_parallelism() == 1);
    sem.free(1);
    co_return Ok{};
  };

  auto fut = await_take(reactor, sem);
  COROSIG_REQUIRE(!fut.completed());

  holder.reset();

  COROSIG_REQUIRE(reactor.do_event_loop_iteration());

  COROSIG_REQUIRE(fut.completed());
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("FIFO ordering of take waiters") {
  Semaphore sem{reactor, 1};
  COROSIG_REQUIRE(sem.try_take(1));

  size_t resumed_count = 0;
  auto await_take =
      [](Reactor &, Semaphore &sem, size_t expected_order, size_t &resumed_count) -> Fut<void> {
    co_await sem.take(1);
    COROSIG_REQUIRE(resumed_count == expected_order);
    ++resumed_count;
    sem.free(1);
    co_return Ok{};
  };

  auto fut1 = await_take(reactor, sem, 0, resumed_count);
  auto fut2 = await_take(reactor, sem, 1, resumed_count);
  auto fut3 = await_take(reactor, sem, 2, resumed_count);

  COROSIG_REQUIRE(!fut1.completed());
  COROSIG_REQUIRE(!fut2.completed());
  COROSIG_REQUIRE(!fut3.completed());

  sem.free(1);

  COROSIG_REQUIRE(reactor.do_event_loop_iteration());

  COROSIG_REQUIRE(fut1.completed());
  COROSIG_REQUIRE(fut2.completed());
  COROSIG_REQUIRE(fut3.completed());
  COROSIG_REQUIRE(resumed_count == 3);
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("free wakes only waiters which fit") {
  Semaphore sem{reactor, 3};
  COROSIG_REQUIRE(sem.try_take(3));

  auto take_n = [](Reactor &, Semaphore &sem, size_t units) -> Fut<void> {
    co_await sem.take(units);
    co_return Ok{};
  };

  auto big = take_n(reactor, sem, 2);
  auto small = take_n(reactor, sem, 1);

  COROSIG_REQUIRE(!big.completed());
  COROSIG_REQUIRE(!small.completed());

  // not enough for the head waiter, the smaller one behind it shall not be skipped
  sem.free(1);
  COROSIG_REQUIRE(!big.completed());
  COROSIG_REQUIRE(!small.completed());
  COROSIG_REQUIRE(sem.current_parallelism() == 2);

  sem.free(1);
  COROSIG_REQUIRE(reactor.do_event_loop_iteration());
  COROSIG_REQUIRE(big.completed());
  COROSIG_REQUIRE(!small.completed());
  COROSIG_REQUIRE(sem.current_parallelism() == 3);

  sem.free(2);
  COROSIG_REQUIRE(reactor.do_event_loop_iteration());
  COROSIG_REQUIRE(small.completed());
  COROSIG_REQUIRE(sem.current_parallelism() == 2);

  sem.free(2);
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("free zero units wakes no waiters") {
  Semaphore sem{reactor, 1};
  COROSIG_REQUIRE(sem.try_take(1));

  auto await_take = [](Reactor &, Semaphore &sem) -> Fut<void> {
    co_await sem.take(1);
    co_return Ok{};
  };

  auto fut = await_take(reactor, sem);
  COROSIG_REQUIRE(!fut.completed());

  sem.free(0);
  COROSIG_REQUIRE(!fut.completed());
  COROSIG_REQUIRE(sem.current_parallelism() == 1);

  sem.free(1);
  COROSIG_REQUIRE(reactor.do_event_loop_iteration());
  COROSIG_REQUIRE(fut.completed());

  sem.free(1); // units acquired by the waiter are not released automatically
  COROSIG_REQUIRE(sem.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("holder from co_await hold manages units") {
  Semaphore sem{reactor, 3};
  COROSIG_REQUIRE(sem.try_take(2));

  auto hold_and_release = [](Reactor &, Semaphore &sem) -> Fut<void> {
    auto holder = co_await sem.hold(1);
    COROSIG_REQUIRE(sem.current_parallelism() == 3);
    holder.reset();
    COROSIG_REQUIRE(sem.current_parallelism() == 2);
    co_return Ok{};
  };

  auto fut = hold_and_release(reactor, sem);
  // did not block, so the coroutine ran to completion right away
  COROSIG_REQUIRE(fut.completed());
  COROSIG_REQUIRE(sem.current_parallelism() == 2);

  sem.free(2);
}

COROSIG_SIGHANDLER_TEST_CASE("Move construction of idle semaphore") {
  Semaphore sem{reactor, 4};
  Semaphore moved{std::move(sem)};

  COROSIG_REQUIRE(moved.max_parallelism() == 4);
  COROSIG_REQUIRE(moved.current_parallelism() == 0);
  // NOLINTBEGIN(bugprone-use-after-move, clang-analyzer-cplusplus.Move)
  COROSIG_REQUIRE(sem.max_parallelism() == 0);
  COROSIG_REQUIRE(sem.current_parallelism() == 0);

  auto holder = moved.try_hold(4);
  COROSIG_REQUIRE(holder.has_value());
  COROSIG_REQUIRE(moved.current_parallelism() == 4);
  COROSIG_REQUIRE(!sem.try_hold(1).has_value());
  // NOLINTEND(bugprone-use-after-move, clang-analyzer-cplusplus.Move)
}

COROSIG_SIGHANDLER_TEST_CASE("Move assignment of idle semaphore") {
  Semaphore sem1{reactor, 4};
  Semaphore sem2{reactor, 1};

  sem2 = std::move(sem1);

  COROSIG_REQUIRE(sem2.max_parallelism() == 4);
  COROSIG_REQUIRE(sem2.current_parallelism() == 0);
  // NOLINTBEGIN(bugprone-use-after-move, clang-analyzer-cplusplus.Move)
  COROSIG_REQUIRE(sem1.max_parallelism() == 0);
  COROSIG_REQUIRE(sem1.current_parallelism() == 0);
  // NOLINTEND(bugprone-use-after-move, clang-analyzer-cplusplus.Move)

  auto holder = sem2.try_hold(2);
  COROSIG_REQUIRE(holder.has_value());
  holder.reset();
  COROSIG_REQUIRE(sem2.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("Move with outstanding take units") {
  Semaphore sem{reactor, 4};
  COROSIG_REQUIRE(sem.try_take(3));

  Semaphore moved{std::move(sem)};

  COROSIG_REQUIRE(moved.max_parallelism() == 4);
  COROSIG_REQUIRE(moved.current_parallelism() == 3);

  // units taken via take()/try_take() have no object referring back to the semaphore, so they
  // can be released through the moved-to one
  moved.free(3);
  COROSIG_REQUIRE(moved.current_parallelism() == 0);
}

COROSIG_SIGHANDLER_TEST_CASE("Move with pending take waiters") {
  Semaphore sem{reactor, 1};
  COROSIG_REQUIRE(sem.try_take(1));

  auto await_take = [](Reactor &, Semaphore &sem) -> Fut<void> {
    co_await sem.take(1);
    co_return Ok{};
  };

  auto fut = await_take(reactor, sem);
  COROSIG_REQUIRE(!fut.completed());

  Semaphore moved{std::move(sem)};

  // TakeAwaiter is moved along with the waiters queue and never touches its semaphore member
  // again after suspension, so it gets woken correctly through the moved-to object
  moved.free(1);
  COROSIG_REQUIRE(reactor.do_event_loop_iteration());
  COROSIG_REQUIRE(fut.completed());
  COROSIG_REQUIRE(moved.current_parallelism() == 1);

  moved.free(1);
  COROSIG_REQUIRE(moved.current_parallelism() == 0);
}
