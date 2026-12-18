/**
 * @file src/denbar/launcher/broker.h
 * @brief One-shot launcher channel for an approved local interactive Windows user.
 */
#pragma once

// local includes
#include "game.h"

namespace denbar::instance {
  /**
   * @brief Construct the isolated Windows launcher using the enrolled ordinary user SID.
   *
   * @param sid Ordinary game account permitted to consume this launch.
   * @return Operations for the protected broker and its tracked process.
   */
  game_port_t windows_game(const std::string &sid);
  /**
   * @brief Verify the protected game manifest and executable before advertising an installed version.
   *
   * @param sid Ordinary game account authorized by the installation.
   * @return Verified version, or an empty string when verification fails.
   */
  std::string installed_game(const std::string &sid);
}  // namespace denbar::instance
