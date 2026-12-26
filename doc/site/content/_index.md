---
title: Corosig
type: docs
hideTitle: true
---

Corosig (properly spelled as \[karа́s'ik\]) is a crossplatform (currently just POSIX) library for using C++20 coroutines safely after your application crashes. In POSIX systems this means operating inside C library's signal handlers.

## User guides

{{< cards >}}
{{< card link="guides/guides/getting-started/" title="Getting started" icon="play" subtitle="Install the package, run a first crash handler, learn what the arena budget means." >}}
{{< card link="guides/guides/paradigm/" title="Paradigm" icon="book-open" subtitle="The programming model: Result and the try-macros, eager Futs, the reactor+arena pair, rules that bite." >}}
{{< card link="guides/guides/building-blocks/" title="Building blocks" icon="cube" subtitle="Under the hood: the reactor's four intrusive lists, the awaiters built on them, and how to plug your own primitive in." >}}
{{< card link="guides/guides/cancellation/" title="Cancellation" icon="scissors" subtitle="Ending work early: Fut::drop(), run-N-stop-at-one, what promises and channels report when they die mid-await." >}}
{{< card link="guides/guides/io/" title="Input and output" icon="selector" subtitle="Every descriptor a handler can talk through — stdio, files, pipes, stream/unix sockets, listeners, UDP — behind one read/write surface." >}}
{{< card link="guides/guides/socket-addresses/" title="Socket addresses" icon="globe" subtitle="The address value classes and SockaddrStorage, strict IP parsing, and turning names into addresses with the DNS resolver." >}}
{{< card link="guides/guides/joining-coroutines/" title="Joining coroutines" icon="link" subtitle="Waiting on several eager tasks at once: when_all, when_all_succeed, with_deadline, parallel_foreach — and what each costs the arena." >}}
{{< /cards >}}
