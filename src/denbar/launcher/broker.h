/**
 * @file src/denbar/launcher/broker.h
 * @brief One-shot launcher channel for an approved local interactive Windows user.
 */
#pragma once

// local includes
#include "game.h"

namespace denbar::instance {
  /** @brief Construct the isolated Windows launcher using the enrolled ordinary user SID. */
  game_port_t windows_game(const std::string &sid);
  /** @brief Verify the protected game manifest and executable before advertising an installed version. */
  std::string installed_game(const std::string &sid);
}  // namespace denbar::instance
