# What corosig is, and the shape it forces on your code

## The one idea

Corosig runs C++20 coroutines **inside a POSIX signal handler**.

It is not a general-purpose async runtime. You reach for it when the process is already dying — SIGSEGV, SIGFPE, an assert — and still has real work to finish before it goes: open a socket, stream diagnostics somewhere, wait for an answer, save a report that means something. That moment is exactly when ordinary async runtimes stop being safe, so corosig only ever uses what survives there.

There is nothing wrong with using corosig as a runtime for the entirety of your app but you should be aware that signal-safety requirement makes corosig lean towards sacrificing performance to meet this exact type of safety. For example, it uses `poll` when other more throughput-focused coroutine runtimes (such as `boost::cobalt`, for example) tend to use `epoll` on linux and `kqueue` on macos.

Signal handlers forbid `malloc` (the crash may have happened while holding its locks),
exceptions (because they can allocate memory), other threads (their mutexes may be held forever),
and most of libc. Corosig answers each forbid with a design choice:

- all memory, coroutine frames included, comes from one fixed buffer you hand in —
  running out of it is a plain error value;
- fallible code returns `Result<T, E>` instead of throwing; an exception that still
  escapes a coroutine aborts to enforce safety on users.

## Results and macros

A `Result<T, E>` holds one of three things: nothing (futures use this before completion),
a value, or an error. Success and failure are spelled `Ok{...}` and `Failure{...}` at the
construction site, so a glance at code tells you which calls can fail:

```cpp
Result<int, SyscallError> compute() noexcept {
  if (bad) {
    return Failure{SyscallError::current()};
  }
  return Ok{42};
}
```

Since there are no exceptions, propagation is macro-driven, Rust-`?`-style:

```cpp
Fut<Data, Error<AllocationError, SyscallError, ParseError>>
work(Reactor &r) noexcept {
  // bind or early co_return
  COROSIG_CO_TRY(auto sock, co_await TcpSocket::connect(r, addr));
  // discard or early co_return
  COROSIG_CO_TRYV(co_await sock.write(r, request));
  co_return data;
}
```

`COROSIG_TRY` / `COROSIG_TRYV` are the non-coroutine twins (`return` on error). Errors
aggregate into `Error<A, B, ...>` (a checked variant) and widen implicitly, so inner
functions list narrow failure sets and outer ones collect. `error.description()` gives a
printable string for any member — usually all a dying process has time for.

Two conversions earn their keep: `Result<int, E>` → `Result<void, E>` (value dropped),
and any narrower error set → a wider one. Together they are what lets
`co_return co_await producing_future;` work inside a `Fut<void, E>` coroutine.

## Futures

`Fut<T, E = AllocationError>` is the handle of a _started_ coroutine. The things that are worth to mention:

1. **Eager.** Calling the coroutine function runs it to its first `co_await` immediately.
2. **Its frame comes from the arena.** If the buffer is exhausted, you get a `Fut` that is already completed with `Failure{AllocationError{}}`. One sideeffect of this is that any E type you use shall be constructible from Failure{AllocationError{}}

## Reactor

A reactor is the event loop plus the allocator carved out of one memory range:

```cpp
Allocator::Memory<128 * 1024> mem;
Reactor reactor{mem};
```

Worth knowing:

- `block_on()` on any `Fut` runs the loop until that future completes — that is the whole driving API, used by the signal trampoline and by the tests.
- `drain_remaining_tasks()` keeps iterating while anything is still scheduled.
- The poll timeout is deliberately capped (~100 ms): a kernel that forgets to report an event delays the loop instead of wedging it. A process with microseconds left does not get to trust the OS either.
- `peak_memory()` / `current_memory()` tell you how big `N` in `Memory<N>` must be; tests assert against them.
- A debug build asserts at `~Reactor` if coroutines are still suspended. Finish them or drop them; the loop refuses to die mid-thought.
