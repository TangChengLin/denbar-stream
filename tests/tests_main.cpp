/**
 * @file tests/tests_main.cpp
 * @brief Entry point definition.
 */

// test includes
#include "tests_common.h"
#include "tests_environment.h"
#include "tests_events.h"

// standard includes
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <thread>

// lib includes
#include <boost/interprocess/sync/file_lock.hpp>
#include <boost/interprocess/sync/scoped_lock.hpp>

namespace {
  /**
   * @brief Keep an actual save file open across client revocation until the parent allows the write to finish.
   * @return Nonzero on timeout or a write failure.
   */
  int simulate_game_save() {
    using namespace std::chrono_literals;
    boost::interprocess::file_lock lifetime("writer.lock");
    boost::interprocess::scoped_lock held(lifetime);
    std::ofstream save("save.dat", std::ios::binary);
    save << "started" << std::flush;
    const auto deadline = std::chrono::steady_clock::now() + 60s;
    while (!std::filesystem::exists("finish-save") && std::chrono::steady_clock::now() < deadline) {
      std::this_thread::sleep_for(10ms);
    }
    if (!std::filesystem::exists("finish-save")) {
      return 1;
    }
    save << "-committed";
    save.close();
    // The real close endpoint terminates this child. The deadline also bounds an orphan if its parent exits.
    std::this_thread::sleep_until(deadline);
    return save ? 0 : 1;
  }
}  // namespace

int main(int argc, char **argv) {
  if (argc == 2 && std::string_view(argv[1]) == "--denbar-game-save-fixture") {
    return simulate_game_save();
  }
  testing::InitGoogleTest(&argc, argv);
  testing::AddGlobalTestEnvironment(new SunshineEnvironment);
  testing::UnitTest::GetInstance()->listeners().Append(new SunshineEventListener);
  return RUN_ALL_TESTS();
}
