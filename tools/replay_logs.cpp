// Replays every hand in a directory of published Pluribus logs through the
// engine and compares the engine's payoffs with the logged ones.
//
//   build/replay_logs data/5H1AI_logs

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "io/hand_log.h"

int main(int argc, char** argv) {
    const std::string dir = argc > 1 ? argv[1] : "data/5H1AI_logs";
    if (!std::filesystem::is_directory(dir)) {
        std::fprintf(stderr, "not a directory: %s\n", dir.c_str());
        return 2;
    }

    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() == ".log") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());

    const poker::GameConfig config;
    long hands = 0, showdowns = 0, failures = 0;
    for (const auto& path : files) {
        std::ifstream in(path);
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("STATE", 0) != 0) continue;
            ++hands;
            std::string error;
            const auto hand = poker::parse_logged_hand(line, &error);
            const auto payoffs = hand ? poker::replay_logged_hand(*hand, config, &error) : std::nullopt;
            bool ok = payoffs.has_value();
            if (ok) {
                for (size_t i = 0; i < payoffs->size(); ++i) {
                    if (std::fabs((*payoffs)[i] - hand->payoffs[i]) > 1e-6) {
                        ok = false;
                        error = "payoff mismatch at seat " + std::to_string(i);
                    }
                }
                showdowns += hand->board.size() == 5;
            }
            if (!ok) {
                ++failures;
                if (failures <= 20) {
                    std::printf("FAIL %s: %s\n  %s\n", path.filename().c_str(), error.c_str(), line.c_str());
                }
            }
        }
    }

    std::printf("%ld hands in %zu files, %ld with a full board, %ld failed\n", hands, files.size(), showdowns,
                failures);
    return failures == 0 && hands > 0 ? 0 : 1;
}
