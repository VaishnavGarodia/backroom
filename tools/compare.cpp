// Plays one checkpoint against another and reports who wins.
//
//   build/compare --a A.checkpoint --b B.checkpoint [--snapshots-a FILE] [--snapshots-b FILE]
//                 [--deals 200000] [--players 6] [--stack 10000] [--menu menus/paper.menu]
//                 [--tables tables] [--threads N] [--seed 1] [--require-win yes]
//
// With --require-win yes the exit status is non-zero unless A beats B by more
// than the 95% margin.
//
// The game, menu and tables must be the ones the checkpoints were trained with.

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>

#include "abstraction/buckets.h"
#include "blueprint/match.h"
#include "blueprint/schedule.h"

int main(int argc, char** argv) {
    using namespace poker;
    GameConfig game;
    std::string path[2], snapshot_path[2], menu_path = "menus/paper.menu", tables = "tables";
    int64_t deals = 200000;
    int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    uint64_t seed = 1;
    bool require_win = false;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--a") path[0] = value;
        else if (flag == "--b") path[1] = value;
        else if (flag == "--snapshots-a") snapshot_path[0] = value;
        else if (flag == "--snapshots-b") snapshot_path[1] = value;
        else if (flag == "--deals") deals = std::atoll(value.c_str());
        else if (flag == "--players") game.num_players = std::atoi(value.c_str());
        else if (flag == "--stack") game.starting_stack = std::atoi(value.c_str());
        else if (flag == "--menu") menu_path = value;
        else if (flag == "--tables") tables = value;
        else if (flag == "--threads") threads = std::atoi(value.c_str());
        else if (flag == "--seed") seed = static_cast<uint64_t>(std::atoll(value.c_str()));
        else if (flag == "--require-win") require_win = value == "yes";
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    std::string error;
    const auto menu = BetMenu::load(menu_path, &error);
    if (!menu) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    const auto buckets = CardAbstraction::load(tables, &error);
    if (!buckets) return std::fprintf(stderr, "%s\n", error.c_str()), 2;

    const MccfrConfig config = paper_schedule(1).algorithm;  // only the storage layout matters here
    BlueprintTrainer trainers[2] = {{game, *menu, *buckets, config, seed, 1}, {game, *menu, *buckets, config, seed, 1}};
    std::optional<SnapshotAverage> snapshots[2];
    BlueprintPolicy policy[2];
    for (int i = 0; i < 2; ++i) {
        if (!trainers[i].load(path[i], &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
        policy[i].trainer = &trainers[i];
        if (!snapshot_path[i].empty()) {
            snapshots[i] = SnapshotAverage::load(trainers[i], snapshot_path[i], &error);
            if (!snapshots[i]) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
            policy[i].snapshots = &*snapshots[i];
        }
        std::printf("%c: %s, %lld iterations, %llu decisions reached%s\n", "AB"[i], path[i].c_str(),
                    static_cast<long long>(trainers[i].iterations()),
                    static_cast<unsigned long long>(trainers[i].decisions_reached()),
                    snapshots[i] ? (", " + std::to_string(snapshots[i]->snapshots()) + " snapshots averaged").c_str() : "");
    }
    const MatchResult result = play_match(policy[0], policy[1], deals, seed, threads);
    std::printf("A wins %+.1f mbb per hand against B (plus or minus %.1f at 95%%), %lld hands\n", result.mbb_per_hand,
                1.96 * result.standard_error, static_cast<long long>(result.hands));
    return require_win && result.mbb_per_hand <= 1.96 * result.standard_error ? 1 : 0;
}
