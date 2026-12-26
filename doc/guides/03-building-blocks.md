# Building blocks

You can use corosig effectively without ever reading this; the io objects, futures,
promises and channels work as the other articles describe. It is worth knowing what
happens underneath, since that is where all the interfacing machinery lives, and
writing your own low-level synchronization primitive does need it: there is one way
in, and it goes through the reactor's lists.

## The lists

The reactor is four intrusive lists with a `poll()` call between iterations. Anything
the library can wait for is a node in one of them:

| Node                                  | Queue                                         | Payload                           | Woken when                                                     |
| ------------------------------------- | --------------------------------------------- | --------------------------------- | -------------------------------------------------------------- |
| `GcListNode`                          | gc list                                       | virtual `destroy()`               | the loop gets around to freeing it                             |
| `CoroListNode` (derives `GcListNode`) | ready list                                    | virtual `resume_coro()`           | the very next resume pass                                      |
| `PollListNode`                        | poll list                                     | `waiting_coro`, `handle`, `event` | `poll()` reports the fd ready                                  |
| `SleepListNode`                       | sleep list (ordered multiset on `awake_time`) | `waiting_coro`, `awake_time`      | the deadline passes; the earliest also caps the `poll` timeout |

Two properties of these lists do most of the work:

- They are intrusive, so the node is the object itself and registering with the
  reactor allocates nothing — what a signal-handler runtime requires.
- The hooks are `auto_unlink`, so destroying a node detaches it from whatever list
  holds it, even if the loop is mid-iteration over that very list. That is why
  destroying a coroutine parked in a `co_await` is safe
  ([cancellation.md](04-cancellation.md)): the frame dies, its nodes unlink, and the
  reactor never touches them again.

That the few node types above cover everything is not a figure of speech:
`CoroutinePromiseType`, the promise behind every corosig coroutine, derives
`CoroListNode`, and so do `Promise::State`, the `Channel` push/pull awaiters, the
`Semaphore` awaiters and the dns resolver's pending requests. Everything higher-level
is bookkeeping that ends in a call to `schedule()`. The gc list covers objects that
must outlive their own resumption: a `run_in_background` frame hands itself to
`destroy_later` when it finishes.

## The awaiter companions

Three public awaiters show the pattern for joining a queue:

```cpp
co_await Yield{};                                      // requeue the current frame
co_await PollEvent{fd, PollEventExpectance::CAN_READ}; // wait for fd readiness
co_await Sleep{std::chrono::milliseconds{50}};         // wait for time
```

- `Yield` carries no node at all, because it needs none: the awaiting coroutine's
  promise is already a `CoroListNode`, so its `await_suspend` merely calls
  `promise.reactor().schedule(promise)`.
- `PollEvent` derives `PollListNode`: the constructor fills `handle`/`event`,
  `await_suspend` stores the coroutine handle in `waiting_coro` and passes `*this` to
  `schedule_when_ready()`. Nothing is polled unless it is awaited.
- `Sleep` derives `SleepListNode` the same way, with `awake_time` set in the
  constructor and `schedule_when_time_passes()` in `await_suspend`.

The shape never changes: `await_ready()` returns false, `await_suspend` registers
`*this` with the reactor, `await_resume` returns nothing. Being woken up is being
resumed.

## Your own primitive

Inherit whichever node type fits the wait; inside `await_suspend` the reactor is
reachable through the awaiting coroutine's promise. This awaiter waits for a raw fd to
become readable, without any `File`/`StreamSocket` wrapper:

```cpp
struct AwaitRead : PollListNode {
  explicit AwaitRead(os::Handle h) noexcept {
    handle = h;
    event = PollEventExpectance::CAN_READ;
  }

  static bool await_ready() noexcept {
    return false;
  }

  template <typename PROMISE>
  void await_suspend(std::coroutine_handle<PROMISE> h) noexcept {
    waiting_coro = h;
    h.promise().reactor().schedule_when_ready(*this);
  }

  static void await_resume() noexcept {}
};

// co_await AwaitRead{pipe.underlying_handle()};
```

The one rule is that the node must outlive the suspension. A `co_await` temporary does
by construction, since it lives in the suspended frame. It is also why detached
`run_in_background` tasks cannot be cancelled: nobody is holding their node anymore.
