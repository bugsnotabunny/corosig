# Cancellation

The short version: **to cancel a coroutine in corosig, you destroy it.** `Fut::drop()` ends a suspended coroutine right where it hangs, and ordinary C++ destructors take care of everything the coroutine owned. There are no cancellation tokens, no unwinding, no "please stop" flags to poll.

## What `drop()` actually does

```cpp
auto fut = some_task(reactor, /*things from my frame*/...); // starts eagerly
... fut.drop(); // that coroutine does not exist anymore
```

Destroying the frame at a suspension point cascades:

- Locals are destructed in reverse order — including the nested futures of every `co_await expr` the coroutine is parked on, which destroys _their_ frames, and so on down the await chain.
- Everything the frame had registered with the reactor disappears from it. Ready/poll/sleep nodes are intrusive `auto_unlink` hooks living inside those locals, so the destructor detaches them — even if the reactor is mid-iteration over that very list. After `drop()` the loop can never touch the dead coroutine.
- Owned resources close with the frame: sockets, files and pipes `close()` their fd; arena blocks return to the allocator.
- `drop()` is safe to repeat, and `~Fut` drops too.
- The only moments a coroutine can die are its `co_await` points. Code between two awaits is atomic and runs to completion, always. Moreover, if your `co_await` point does not actually suspend the coroutine (`awaiter.await_ready() == true`) you can expect the code to be synchronous and thus atomic all the way up to the next `co_await` which actually suspends.

## Run N things, stop when one wins pattern

The pattern `example/P2PChat.cpp` is built on. Two loops must run forever (socket→stdout, stdin→socket), and the chat must end the moment _either_ one finishes — even though the race loser is blocked in `poll()` on something that will never happen:

```cpp
Fut<void, ...> chat_session(Reactor &r, ...) noexcept {
  COROSIG_CO_TRY(Promise<Ending> done, Promise<Ending>::make(r));
  TcpSocket sock = /* connect or accept */;

  auto reader = read_loop(r, sock, done);  // running now
  auto writer = write_loop(r, sock, done); // running now

  Ending const ending =
      co_await done.get_awaiter(); // the first loop to finish wakes this
  /* ...report the ending... */
  reader.drop();
  writer
      .drop(); // the winner already finished; dropping it just frees its frame
  co_return Ok{}; // only after this do `sock` and `done` get destroyed
}
```

A trap to avoid here: `run_in_background(r, task)` gives you _detached_ execution — the reactor garbage-collects the frame when the task ends, but you hold no handle, so a detached task can be waited for and never cancelled (if only you do not consider improvising cancellation via setting some flag). Fine inside the signal trampoline (`drain_remaining_tasks()` guarantees completion) and fine for extra readers owned by a longer-lived parent; wrong for the pattern above.
