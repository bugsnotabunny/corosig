# Joining coroutines

Calling an async function in corosig starts the work: `Fut` is eager, and the future you get back
already runs. Awaiting it later only collects the result. Which means `co_await a(); co_await b();`
serializes two tasks that could have been in flight together. The helpers in
`concurrency/Parallel.hpp` are for the other direction: start several tasks, then wait once.

## when_all

`when_all(r, ...)` waits for every awaitable it is given and returns a tuple of their results, in
argument order, with nothing done to the errors. Each task's await result lands in its slot as it
is, so a task returning `Result` has that `Result` in the tuple and a `void` task yields
`std::monostate`. Use it when every outcome needs looking at on its own terms:

```cpp
auto upload = send_report(r, primary_server);  // both lines start their task
auto local = dump_to_file(r);

auto [up_res, file_res] = co_await when_all(r, std::move(upload), std::move(local));
if (!up_res.is_ok() && file_res.is_ok()) {
  COROSIG_CO_TRYV(co_await STDERR.write(r, up_res.error().description()));
}
```

Futures move into the join, since `Fut::operator co_await` is rvalue-qualified; hence the two
`std::move`s on the named locals. A task that was already running when the join began is not
paused, restarted or otherwise disturbed by being awaited here; the join just parks the awaiting
coroutine until every slot has its result.

## when_all_succeed

When every task returns a `Result`, `when_all_succeed` saves the per-slot checking: it yields a
tuple of the unwrapped values (`std::monostate` for `void` tasks), or fails with an error from
among them. The error type is an `extend_error` over all the tasks' failure types.

Two details about which error, and when. The scan for a failure runs in argument order, not
completion order: a task that died at 1 ms in the third slot loses to one that died at 2 ms in
the first. And the join waits for every task before deciding, because the tasks are eager and run
regardless; a failed one cancels nothing, its siblings still finish and still free their frames.

This is the shape from `example/SendLogsOnCrash.cpp` (trimmed to three channels): the same report
goes out through everything the dying process has, and one line of stderr names whatever broke
first.

```cpp
Result res = co_await when_all_succeed(r,
                                       write_to_file(r, FILE1.data()),
                                       send_via_tcp(r),
                                       write_to_stdout(r));
if (!res.is_ok()) {
  COROSIG_CO_TRYV(co_await STDERR.write(r, res.error().description()));
}
```

## with_deadline

A deadline races a task against the clock. `with_deadline(r, awaitable, deadline)` returns an
awaiter rather than a future, so it sits directly in front of `co_await`, and the deadline is
either a `SteadyClock::time_point` or a duration from now. Its result nests one level deeper than
the other joins:

```cpp
auto res = co_await with_deadline(r, send_report(r, backup_server), std::chrono::seconds{2});
if (res.is_err()) {
  if (res.error().holds<TimedOutError>()) {
    // two seconds went by before the task completed
  }
  // outer error type is Error<AllocationError, TimedOutError>: about the race only
} else {
  // res.value() is the task's own await result, which may itself be a failure
}
```

The outer `Result` says whether the task made it in time; the inner value says whether the work
succeeded. A task that finished early with an error still produces an ok outer result, and
`TimedOutError` never hides a real failure that was already there.

Under the hood it is two eager tasks on one shared slot, the wrapped work and a `Sleep{deadline}`,
first to write wins. The deadline branch re-checks that nothing arrived in the meantime before
declaring a timeout, so a task completing on the same loop iteration is adopted rather than
lost. And the loser is not left running: the awaiter owns both tasks' futures, and a destructor of
`Fut` destroys its coroutine frame, unlinking its nodes from the reactor's lists
([cancellation](04-cancellation.md)). When the statement ends, a timed-out task is gone.

## parallel_foreach

The packs above know their task count at compile time. For a range there is `parallel_foreach`,
whose body is called as `body(r, element)` and must return a future:

```cpp
Fut<void, Error<AllocationError, SyscallError>> refresh_host(Reactor &r, Host &h) noexcept {
  COROSIG_CO_TRY(auto sock, co_await TcpSocket::connect(r, h.addr));
  co_return co_await sock.write(r, h.greeting);
}

COROSIG_CO_TRYV(co_await parallel_foreach(r, hosts, refresh_host));
```

Like the others it is all-start-then-wait: every element's task is running before the first one is
awaited, so a thousand peers get connected concurrently, not in series. The return type is the
body's own future type: ok if all tasks were, otherwise the error of the first failed task in
range order. Same story as `when_all_succeed` about waiting everyone out; a failing element does
not stop the others from running.

The thing to watch is the arena. The bookkeeping vector of child futures is allocated from the
reactor's allocator (reserved up front when the range is sized), and each task allocates its frame
eagerly too, so the arena holds one frame per element for the whole duration, on top of whatever
work those frames do. The sighandler test cases run on an 8 KiB arena and 100 trivial tasks
already overflow it. When a range is too wide to fit, split it into chunks, run each through
`parallel_foreach` and join the chunks with `when_all`. Nesting is fine: the matrix of rows from
`test/cases/concurrency/Parallel.cpp` does exactly that.
