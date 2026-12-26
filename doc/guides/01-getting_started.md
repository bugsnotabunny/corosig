# Getting started

Corosig is a C++20 coroutine library built for one job: letting a process run real
asynchronous work — connect, send, wait, retry — **from inside a POSIX signal handler**,
when it is already crashing and has nothing else left. Every unusual choice in the API
(arena allocation, error values instead of exceptions, a single-threaded reactor,
cancellation by destruction) comes from surviving that context.

This guide takes a first handler from dependency line to running code. The rules behind
it are in [paradigm.md](02-paradigm.md), the ways work ends early are in
[cancellation.md](04-cancellation.md).

## Install

With xmake, register the package repository and require the library:

```lua
add_repositories("corosig-repo git@github.com:bugsnotabunny/corosig.git v0.1.2")
add_requires("corosig v0.1.2", { external = true })

-- override boost settings and version, if needed
add_requireconfs("corosig.boost", { override = true, version = "1.90.0" })
```

Using another build system? Export generated project files from a corosig checkout
instead:

```shell
xmake config --toolchain=clang --mode=release --tests=n --examples=n --benchmarks=n
xmake project -k (cmake|make|ninja)
```

## First handler

The entry point is always `set_sighandler`: it installs a real signal handler that,
when the process dies, sets up an arena-backed reactor and runs your coroutine on it.

```cpp
#include "corosig/Coro.hpp"
#include "corosig/ErrorTypes.hpp"
#include "corosig/Result.hpp"
#include "corosig/Sighandler.hpp"
#include "corosig/io/Stdio.hpp"
#include <csignal>

using namespace corosig;

// Runs only when application crashes
Fut<void, Error<AllocationError, SyscallError>>
flush_diagnostics(Reactor &r, int sig) noexcept {
  co_return co_await STDERR.write(r, "I am dying, but I can still talk\n");
}

int main() {
  set_sighandler<1024 * 1024, flush_diagnostics>(SIGSEGV);
  // ... live normally; if the process dies, the coroutine above runs first ...
}
```

Nothing here runs during normal execution: `main` lives its life, and the coroutine
body only starts once `SIGSEGV` lands. That is the before-crash / inside-handler split
the whole API is shaped around.

`set_sighandler` supplies the arena, the reactor, and the event loop around your
coroutine — and guarantees every child frame is finished or freed before the process is
gone. The `1024 * 1024` is the arena budget in bytes: every frame, buffer and vector the
handler allocates comes out of it, because the heap cannot be trusted mid-crash. This is
also why `flush_diagnostics` returns `Fut<void, Error<AllocationError, SyscallError>>` —
running out of arena, or a write failing, are values, never exceptions.
