/**
 * @file src/denbar/instance/residue.h
 * @brief Read-only checks of locally enrolled, disposable test profile directories.
 */
#pragma once

// standard includes
#include <filesystem>
#include <set>

// lib includes
#include <windows.h>

// local includes
#include "protocol.h"

namespace denbar::instance {
  /**
   * @brief Check every approved scratch directory without opening, logging or removing any player's files.
   * @param roots Administrator-defined list of local, absolute UTF-8 directories reserved for the synthetic account.
   * @return False for missing policy, aliases, reparse points, nonlocal paths, inaccessible or nonempty directories.
   */
  inline bool residue_free(const json &roots) {
    namespace fs = std::filesystem;
    if (!roots.is_array() || roots.empty() || roots.size() > 32) {
      return false;
    }
    try {
      std::set<fs::path> checked;
      for (const auto &item : roots) {
        const auto text = item.get<std::string>();
        const fs::path path {std::u8string(text.begin(), text.end())};
        const auto drive = path.root_name().native();
        if (text.contains('\0') || !path.is_absolute() || drive.size() != 2 || drive.back() != L':' || path == path.root_path() || path != path.lexically_normal() || !checked.insert(path).second || GetDriveTypeW(path.root_path().c_str()) != DRIVE_FIXED) {
          return false;
        }
        auto current = path.root_path();
        for (const auto &element : path.relative_path()) {
          const auto &name = element.native();
          if (name.empty() || name.back() == L'.' || name.back() == L' ' || name.find_first_of(L":*?\"<>|") != name.npos) {
            return false;
          }
          current /= element;
          const auto attrs = GetFileAttributesW(current.c_str());
          if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
            return false;
          }
        }
        if (fs::directory_iterator(path) != fs::directory_iterator()) {
          return false;
        }
      }
      return true;
    } catch (const std::exception &) {
      return false;
    }
  }
}  // namespace denbar::instance
