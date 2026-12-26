#ifndef COROSIG_YIELD_HPP
#define COROSIG_YIELD_HPP

#include "corosig/reactor/CoroList.hpp"

#include <cassert>
#include <concepts>
#include <coroutine>

namespace corosig {

/// @brief  Break the execution of a coroutine to let other coroutines to work
struct [[nodiscard("forgot to await?")]] Yield {
  [[nodiscard]] static bool await_ready() noexcept {
    return false;
  }

  template <std::derived_from<CoroListNode> PROMISE>
  void await_suspend(std::coroutine_handle<PROMISE> h) const noexcept {
    auto &promise = h.promise();
    promise.reactor().schedule(promise);
  }

  void await_resume() const noexcept {
  }
};

} // namespace corosig

#endif
