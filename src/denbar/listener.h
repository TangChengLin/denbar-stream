/**
 * @file src/denbar/listener.h
 * @brief Contain asynchronous listener failures without losing shutdown notification.
 */
#pragma once

// standard includes
#include <functional>
#include <string>

namespace denbar {
  /**
   * @brief Run the actual event loop, treating an unexpected return or any exception as failure.
   * @param run Listener initialization and event loop.
   * @param stopping True when shutdown is already in progress.
   * @param fail Safe startup failure reporter; its own exception cannot prevent shutdown.
   * @param shutdown Guaranteed attempt to notify the owning thread.
   */
  inline void guard_listener(const std::function<void()> &run, const std::function<bool()> &stopping, const std::function<void()> &fail, const std::function<void()> &shutdown) noexcept {
    try {
      run();
    } catch (...) {
      // All event-loop exceptions are contained at their actual thread boundary.
    }
    try {
      if (stopping()) {
        return;
      }
    } catch (...) {
      // An unreadable shutdown state is a failure, never proof of normal exit.
    }
    try {
      fail();
    } catch (...) {
      // Storage/diagnostic failures must not strand the listener owner in wait().
    }
    try {
      shutdown();
    } catch (...) {
      // The boundary is noexcept even if an injected notification fails.
    }
  }
}  // namespace denbar
