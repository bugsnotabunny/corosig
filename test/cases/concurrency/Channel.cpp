#include "corosig/concurrency/Channel.hpp"

#include "corosig/Coro.hpp"
#include "corosig/reactor/Reactor.hpp"
#include "corosig/testing/NonCopyable.hpp"
#include "corosig/testing/Signals.hpp"

#include <optional>
#include <utility>

namespace {

using namespace corosig;

} // namespace

COROSIG_SIGHANDLER_TEST_CASE("Unbuffered channel blocks both ways when idle") {
  Channel<int> ch{reactor};

  COROSIG_REQUIRE(ch.push_would_block());
  COROSIG_REQUIRE(ch.pull_would_block());
  COROSIG_REQUIRE(!ch.try_push(1));
  COROSIG_REQUIRE(!ch.try_pull().has_value());
}

COROSIG_SIGHANDLER_TEST_CASE("Buffered channel accepts up to BUFFER") {
  Channel<int, 2> ch{reactor};

  COROSIG_REQUIRE(!ch.push_would_block());
  COROSIG_REQUIRE(ch.try_push(1));
  COROSIG_REQUIRE(ch.try_push(2));
  COROSIG_REQUIRE(ch.push_would_block());
  // rejected value is destroyed, so 3 never enters the channel
  COROSIG_REQUIRE(!ch.try_push(3));

  COROSIG_REQUIRE(!ch.pull_would_block());
  auto first = ch.try_pull();
  COROSIG_REQUIRE(first.has_value());
  COROSIG_REQUIRE(*first == 1);
  auto second = ch.try_pull();
  COROSIG_REQUIRE(second.has_value());
  COROSIG_REQUIRE(*second == 2);
  COROSIG_REQUIRE(ch.pull_would_block());
  COROSIG_REQUIRE(!ch.try_pull().has_value());
}

COROSIG_SIGHANDLER_TEST_CASE("Push is handed over to an already waiting puller") {
  Channel<int> ch{reactor};

  int received = -1;
  bool pull_done = false;
  bool push_done = false;

  auto pull_coro = [](Reactor &, Channel<int> &ch, int &out, bool &done) -> Fut<void> {
    out = co_await ch.pull();
    done = true;
    co_return Ok{};
  };
  auto push_coro = [](Reactor &, Channel<int> &ch, int value, bool &done) -> Fut<void> {
    co_await ch.push(value);
    done = true;
    co_return Ok{};
  };

  auto puller = pull_coro(reactor, ch, received, pull_done);
  COROSIG_REQUIRE(!pull_done);
  COROSIG_REQUIRE(ch.pull_would_block());
  COROSIG_REQUIRE(!ch.push_would_block());

  auto pusher = push_coro(reactor, ch, 42, push_done);
  // the value went straight into the suspended puller, so the pusher never suspended
  COROSIG_REQUIRE(push_done);
  COROSIG_REQUIRE(received == -1);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(pull_done);
  COROSIG_REQUIRE(received == 42);
}

COROSIG_SIGHANDLER_TEST_CASE("Pull takes from an already waiting pusher") {
  Channel<int> ch{reactor};

  int received = -1;
  bool pull_done = false;
  bool push_done = false;

  auto pull_coro = [](Reactor &, Channel<int> &ch, int &out, bool &done) -> Fut<void> {
    out = co_await ch.pull();
    done = true;
    co_return Ok{};
  };
  auto push_coro = [](Reactor &, Channel<int> &ch, int value, bool &done) -> Fut<void> {
    co_await ch.push(value);
    done = true;
    co_return Ok{};
  };

  auto pusher = push_coro(reactor, ch, 7, push_done);
  COROSIG_REQUIRE(!push_done);
  COROSIG_REQUIRE(!ch.pull_would_block());
  COROSIG_REQUIRE(ch.push_would_block());

  auto puller = pull_coro(reactor, ch, received, pull_done);
  COROSIG_REQUIRE(pull_done);
  COROSIG_REQUIRE(received == 7);
  COROSIG_REQUIRE(!push_done);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(push_done);
}

COROSIG_SIGHANDLER_TEST_CASE("Buffered push suspends until the value fits") {
  Channel<int, 1> ch{reactor};

  bool pushed0 = false;
  bool pushed1 = false;

  auto push_coro = [](Reactor &, Channel<int, 1> &ch, int value, bool &done) -> Fut<void> {
    co_await ch.push(value);
    done = true;
    co_return Ok{};
  };

  auto first = push_coro(reactor, ch, 10, pushed0);
  COROSIG_REQUIRE(pushed0); // buffered

  auto second = push_coro(reactor, ch, 20, pushed1);
  COROSIG_REQUIRE(!pushed1); // buffer is full and nobody is receiving

  int received = -1;
  bool pull_done = false;
  auto pull_coro = [](Reactor &, Channel<int, 1> &ch, int &out, bool &done) -> Fut<void> {
    out = co_await ch.pull();
    done = true;
    co_return Ok{};
  };

  auto puller = pull_coro(reactor, ch, received, pull_done);
  COROSIG_REQUIRE(pull_done);
  COROSIG_REQUIRE(received == 10);
  COROSIG_REQUIRE(!pushed1);

  // waking the pusher moves its value into the freed buffer space
  auto another = ch.try_pull();
  COROSIG_REQUIRE(another.has_value());
  COROSIG_REQUIRE(*another == 20);
  COROSIG_REQUIRE(!pushed1);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(pushed1);
}

COROSIG_SIGHANDLER_TEST_CASE("Waiters are served in FIFO order") {
  Channel<int, 1> ch{reactor};

  bool pushed0 = false;
  bool pushed1 = false;

  auto push_coro = [](Reactor &, Channel<int, 1> &ch, int value, bool &done) -> Fut<void> {
    co_await ch.push(value);
    done = true;
    co_return Ok{};
  };
  auto pull_coro = [](Reactor &, Channel<int, 1> &ch, int &out, bool &done) -> Fut<void> {
    out = co_await ch.pull();
    done = true;
    co_return Ok{};
  };

  auto first = push_coro(reactor, ch, 1, pushed0);
  auto second = push_coro(reactor, ch, 2, pushed1);
  COROSIG_REQUIRE(pushed0);
  COROSIG_REQUIRE(!pushed1);

  int first_value = -1;
  int second_value = -1;
  bool pull0 = false;
  bool pull1 = false;
  auto third = pull_coro(reactor, ch, first_value, pull0);
  auto fourth = pull_coro(reactor, ch, second_value, pull1);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(pushed1);
  COROSIG_REQUIRE(pull0);
  COROSIG_REQUIRE(pull1);
  // the queued pusher was woken into the buffer, so the pull order follows the push order
  COROSIG_REQUIRE(first_value == 1);
  COROSIG_REQUIRE(second_value == 2);
}

COROSIG_SIGHANDLER_TEST_CASE("Pushes are distributed to pullers in arrival order") {
  Channel<int> ch{reactor};

  int first_value = -1;
  int second_value = -1;
  bool pull0 = false;
  bool pull1 = false;

  auto pull_coro = [](Reactor &, Channel<int> &ch, int &out, bool &done) -> Fut<void> {
    out = co_await ch.pull();
    done = true;
    co_return Ok{};
  };
  auto push_coro = [](Reactor &, Channel<int> &ch, int value) -> Fut<void> {
    co_await ch.push(value);
    co_return Ok{};
  };

  auto first = pull_coro(reactor, ch, first_value, pull0);
  auto second = pull_coro(reactor, ch, second_value, pull1);
  COROSIG_REQUIRE(!pull0);
  COROSIG_REQUIRE(!pull1);

  auto third = push_coro(reactor, ch, 11);
  auto fourth = push_coro(reactor, ch, 22);
  COROSIG_REQUIRE(third.completed());
  COROSIG_REQUIRE(fourth.completed());

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(first_value == 11);
  COROSIG_REQUIRE(second_value == 22);
}

COROSIG_SIGHANDLER_TEST_CASE("Move only value type is transferred without copying") {
  Channel<NonCopyable> ch{reactor};

  int received = 0;
  bool pull_done = false;
  bool push_done = false;

  auto pull_coro = [](Reactor &, Channel<NonCopyable> &ch, int &out, bool &done) -> Fut<void> {
    auto value = co_await ch.pull();
    out = value.value;
    done = true;
    co_return Ok{};
  };
  auto push_coro = [](Reactor &, Channel<NonCopyable> &ch, int value, bool &done) -> Fut<void> {
    co_await ch.push(NonCopyable{value});
    done = true;
    co_return Ok{};
  };

  auto puller = pull_coro(reactor, ch, received, pull_done);
  auto pusher = push_coro(reactor, ch, 42, push_done);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(pull_done);
  COROSIG_REQUIRE(push_done);
  COROSIG_REQUIRE(received == 42);
}

COROSIG_SIGHANDLER_TEST_CASE("Move construction of idle channel") {
  Channel<int, 2> ch{reactor};

  COROSIG_REQUIRE(ch.try_push(1));
  Channel<int, 2> moved{std::move(ch)};

  auto value = moved.try_pull();
  COROSIG_REQUIRE(value.has_value());
  COROSIG_REQUIRE(*value == 1);
  // NOLINTBEGIN(bugprone-use-after-move, clang-analyzer-cplusplus.Move)
  COROSIG_REQUIRE(!ch.try_pull().has_value());
  // NOLINTEND(bugprone-use-after-move, clang-analyzer-cplusplus.Move)
  COROSIG_REQUIRE(!moved.try_pull().has_value());
}

COROSIG_SIGHANDLER_TEST_CASE("Value goes to a waiting puller instead of the buffer") {
  Channel<int, 4> ch{reactor}; // room for four, yet direct handover must win

  int received = -1;
  bool pull_done = false;
  auto pull_coro = [](Reactor &, Channel<int, 4> &ch, int &out, bool &done) -> Fut<void> {
    out = co_await ch.pull();
    done = true;
    co_return Ok{};
  };

  auto puller = pull_coro(reactor, ch, received, pull_done);
  COROSIG_REQUIRE(!pull_done);

  COROSIG_REQUIRE(ch.try_push(5));
  // nothing was buffered, so there is nothing left to pull
  COROSIG_REQUIRE(ch.pull_would_block());
  COROSIG_REQUIRE(!ch.push_would_block());
  // the puller only resumes when the reactor says so
  COROSIG_REQUIRE(!pull_done);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(pull_done);
  COROSIG_REQUIRE(received == 5);
}

COROSIG_SIGHANDLER_TEST_CASE("Queued pushers enter the buffer in order") {
  Channel<int, 2> ch{reactor};

  bool pushed0 = false;
  bool pushed1 = false;
  auto push_coro = [](Reactor &, Channel<int, 2> &ch, int value, bool &done) -> Fut<void> {
    co_await ch.push(value);
    done = true;
    co_return Ok{};
  };

  COROSIG_REQUIRE(ch.try_push(1));
  COROSIG_REQUIRE(ch.try_push(2));
  auto queued1 = push_coro(reactor, ch, 3, pushed0);
  auto queued2 = push_coro(reactor, ch, 4, pushed1);
  COROSIG_REQUIRE(!pushed0);
  COROSIG_REQUIRE(!pushed1);
  COROSIG_REQUIRE(ch.push_would_block());

  for (int expected = 1; expected <= 4; ++expected) {
    auto value = ch.try_pull();
    COROSIG_REQUIRE(value.has_value());
    COROSIG_REQUIRE(*value == expected);
  }
  COROSIG_REQUIRE(!ch.try_pull().has_value());
  // queued values travelled through the buffer, but their owners resume later
  COROSIG_REQUIRE(!pushed0);
  COROSIG_REQUIRE(!pushed1);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(pushed0);
  COROSIG_REQUIRE(pushed1);
}

COROSIG_SIGHANDLER_TEST_CASE("Rejected push leaves buffered values untouched") {
  Channel<int, 3> ch{reactor};

  COROSIG_REQUIRE(ch.try_push(1));
  COROSIG_REQUIRE(ch.try_push(2));
  COROSIG_REQUIRE(!ch.push_would_block());
  COROSIG_REQUIRE(ch.try_push(3));
  COROSIG_REQUIRE(ch.push_would_block());
  COROSIG_REQUIRE(!ch.try_push(99));

  auto first = ch.try_pull();
  COROSIG_REQUIRE(first.has_value());
  COROSIG_REQUIRE(*first == 1);
  COROSIG_REQUIRE(!ch.push_would_block());
  COROSIG_REQUIRE(ch.try_push(4));
  COROSIG_REQUIRE(ch.push_would_block());

  for (int expected = 2; expected <= 4; ++expected) {
    auto value = ch.try_pull();
    COROSIG_REQUIRE(value.has_value());
    COROSIG_REQUIRE(*value == expected);
  }
  COROSIG_REQUIRE(!ch.try_pull().has_value());
}

COROSIG_SIGHANDLER_TEST_CASE("Producer and consumer cycle through a single slot buffer") {
  Channel<int, 1> ch{reactor};

  int produced = 0;
  int consumed_sum = 0;
  int consumed_count = 0;

  auto produce = [](Reactor &, Channel<int, 1> &ch, int last, int &produced) -> Fut<void> {
    for (int i = 1; i <= last; ++i) {
      co_await ch.push(i);
      produced = i;
    }
    co_return Ok{};
  };
  auto consume = [](Reactor &, Channel<int, 1> &ch, int count, int &sum, int &got) -> Fut<void> {
    for (int i = 0; i < count; ++i) {
      sum += co_await ch.pull();
      ++got;
    }
    co_return Ok{};
  };

  auto producer = produce(reactor, ch, 4, produced);
  // first value fits the buffer, the second one has to wait for a receiver
  COROSIG_REQUIRE(produced == 1);

  auto consumer = consume(reactor, ch, 4, consumed_sum, consumed_count);
  // the consumer drains everything available without suspending, then waits
  COROSIG_REQUIRE(consumed_count == 2);
  COROSIG_REQUIRE(consumed_sum == 3);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(produced == 4);
  COROSIG_REQUIRE(consumed_count == 4);
  COROSIG_REQUIRE(consumed_sum == 10);
}

COROSIG_SIGHANDLER_TEST_CASE("Move only values survive the buffer") {
  Channel<NonCopyable, 2> ch{reactor};

  COROSIG_REQUIRE(ch.try_push(NonCopyable{1}));
  COROSIG_REQUIRE(ch.try_push(NonCopyable{2}));
  COROSIG_REQUIRE(!ch.try_push(NonCopyable{3}));

  auto first = ch.try_pull();
  COROSIG_REQUIRE(first.has_value());
  COROSIG_REQUIRE(first->value == 1);
  auto second = ch.try_pull();
  COROSIG_REQUIRE(second.has_value());
  COROSIG_REQUIRE(second->value == 2);

  bool push_done = false;
  int received = 0;
  auto produce = [](Reactor &, Channel<NonCopyable, 2> &ch, bool &done) -> Fut<void> {
    co_await ch.push(NonCopyable{4});
    done = true;
    co_return Ok{};
  };
  auto consume = [](Reactor &, Channel<NonCopyable, 2> &ch, int &out) -> Fut<void> {
    auto value = co_await ch.pull();
    out = value.value;
    co_return Ok{};
  };

  auto producer = produce(reactor, ch, push_done);
  COROSIG_REQUIRE(push_done); // buffer is empty again, so it did not suspend

  auto consumer = consume(reactor, ch, received);
  COROSIG_REQUIRE(received == 4);
  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
}

COROSIG_SIGHANDLER_TEST_CASE("Destroying the channel wakes a suspended pusher without a report") {
  bool resumed = false;

  // the closure and the future must outlive the channel, so only the channel is scoped
  auto push_coro = [](Reactor &, Channel<int> &ch, bool &resumed) -> Fut<void> {
    co_await ch.push(1);
    resumed = true;
    co_return Ok{};
  };

  std::optional<Channel<int>> ch{std::in_place, reactor};
  auto pusher = push_coro(reactor, *ch, resumed);
  COROSIG_REQUIRE(!resumed);
  COROSIG_REQUIRE(!pusher.completed());

  ch.reset();                // the channel dies while the pusher is still suspended on it
  COROSIG_REQUIRE(!resumed); // resumption stays reactor driven

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(resumed);
  COROSIG_REQUIRE(pusher.completed());
}

COROSIG_SIGHANDLER_TEST_CASE("Destroying the channel delivers BrokenChannel to a capable puller") {
  using PullResult = Result<int, BrokenChannel>;

  static_assert(std::convertible_to<Failure<BrokenChannel &&>, PullResult>);
  // a puller of such a T would terminate instead, which is why this test cannot use int
  static_assert(!std::convertible_to<Failure<BrokenChannel &&>, int>);

  bool resumed = false;
  bool ok = true;
  int value = -1;

  auto pull_coro =
      [](Reactor &, Channel<PullResult> &ch, int &out, bool &ok, bool &resumed) -> Fut<void> {
    auto result = co_await ch.pull();
    ok = result.is_ok();
    if (result) {
      out = result.value();
    }
    resumed = true;
    co_return Ok{};
  };

  std::optional<Channel<PullResult>> ch{std::in_place, reactor};
  auto puller = pull_coro(reactor, *ch, value, ok, resumed);
  COROSIG_REQUIRE(!resumed);
  COROSIG_REQUIRE(!puller.completed());

  ch.reset();
  COROSIG_REQUIRE(!resumed);

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(resumed);
  COROSIG_REQUIRE(!ok);
}

COROSIG_SIGHANDLER_TEST_CASE("Destroying a buffered channel wakes pushers and drops values") {
  bool resumed = false;

  auto push_coro = [](Reactor &, Channel<int, 1> &ch, bool &resumed) -> Fut<void> {
    co_await ch.push(2);
    resumed = true;
    co_return Ok{};
  };

  std::optional<Channel<int, 1>> ch{std::in_place, reactor};
  COROSIG_REQUIRE(ch->try_push(1)); // occupies the only slot
  auto pusher = push_coro(reactor, *ch, resumed);
  COROSIG_REQUIRE(!resumed);

  ch.reset(); // both the buffered value and the queued one are dropped

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(resumed);
  COROSIG_REQUIRE(pusher.completed());
}

COROSIG_SIGHANDLER_TEST_CASE("A delivered puller is not broken by later destruction") {
  int received = -1;
  bool resumed = false;

  // awaiting a broken puller of an int channel would terminate, so passing this proves the value
  // had already been delivered before the channel died
  auto pull_coro = [](Reactor &, Channel<int, 2> &ch, int &out, bool &resumed) -> Fut<void> {
    out = co_await ch.pull();
    resumed = true;
    co_return Ok{};
  };

  std::optional<Channel<int, 2>> ch{std::in_place, reactor};
  auto puller = pull_coro(reactor, *ch, received, resumed);
  COROSIG_REQUIRE(!resumed);

  COROSIG_REQUIRE(ch->try_push(7)); // handed over right away, only the resumption is pending
  ch.reset();

  COROSIG_REQUIRE(reactor.drain_remaining_tasks());
  COROSIG_REQUIRE(resumed);
  COROSIG_REQUIRE(received == 7);
}
