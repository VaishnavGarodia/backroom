// Trains a blueprint with the paper's schedule.
//
//   build/train --out DIR --iterations N [--players 6] [--stack 10000] [--bomb-ante 0] [--menu menus/paper.menu]
//               [--tables tables] [--threads N] [--seed 1] [--checkpoints 10]
//               [--milestones 10] [--report-seconds 60]
//               [--strategy-interval 10000] [--resume DIR/latest.checkpoint]
//               [--snapshots-dir DIR]  keep the working snapshots.sum here (fast storage); copies still go to --out
//               [--true-average yes]   keep a true average on every round, no snapshots
//
// Writes into DIR:
//   checkpoint_<iterations>.checkpoint  at --checkpoints even intervals. Only
//       the newest is kept, plus --milestones evenly spaced ones that are
//       never deleted (a checkpoint is as large as the tree in memory).
//   latest.checkpoint                   a link to the newest checkpoint
//   snapshots.sum                       the running sum of the later-round
//       strategy, with a copy snapshots_<iterations>.sum at each milestone

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <string>
#include <thread>

#include <sys/resource.h>

#include "abstraction/buckets.h"
#include "blueprint/schedule.h"
#include "blueprint/snapshot.h"
#include "blueprint/trainer.h"

int main(int argc, char** argv) {
    using namespace poker;
    GameConfig game;
    std::string out, menu_path = "menus/paper.menu", tables = "tables", resume, snapshots_dir;
    int64_t iterations = 0, strategy_interval = 10000;
    int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency())), checkpoints = 10, milestones = 10;
    double report_seconds = 60;
    uint64_t seed = 1;
    bool true_average = false;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--out") out = value;
        else if (flag == "--iterations") iterations = std::atoll(value.c_str());
        else if (flag == "--players") game.num_players = std::atoi(value.c_str());
        else if (flag == "--stack") game.starting_stack = std::atoi(value.c_str());
        else if (flag == "--bomb-ante") game.bomb_ante = std::atoi(value.c_str());
        else if (flag == "--menu") menu_path = value;
        else if (flag == "--tables") tables = value;
        else if (flag == "--threads") threads = std::atoi(value.c_str());
        else if (flag == "--seed") seed = static_cast<uint64_t>(std::atoll(value.c_str()));
        else if (flag == "--checkpoints") checkpoints = std::atoi(value.c_str());
        else if (flag == "--milestones") milestones = std::atoi(value.c_str());
        else if (flag == "--report-seconds") report_seconds = std::atof(value.c_str());
        else if (flag == "--strategy-interval") strategy_interval = std::atoll(value.c_str());
        else if (flag == "--resume") resume = value;
        else if (flag == "--snapshots-dir") snapshots_dir = value;
        else if (flag == "--true-average") true_average = value == "yes";
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    if (out.empty() || iterations <= 0) return std::fprintf(stderr, "--out and --iterations are required\n"), 2;

    std::string error;
    const auto menu = BetMenu::load(menu_path, &error);
    if (!menu) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    const auto buckets = CardAbstraction::load(tables, &error);
    if (!buckets) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    std::filesystem::create_directories(out);
    if (snapshots_dir.empty()) snapshots_dir = out;
    std::filesystem::create_directories(snapshots_dir);
    const std::string snapshots_sum = snapshots_dir + "/snapshots.sum";

    const Schedule schedule = true_average ? true_average_schedule(iterations) : paper_schedule(iterations, strategy_interval, first_round(game));
    BlueprintTrainer trainer(game, *menu, *buckets, schedule.algorithm, seed, threads);
    if (!resume.empty() && !trainer.load(resume, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 2;

    std::printf("%d players, %d chips, menu %s, buckets %d/%d/%d/%d, %d threads, seed %llu\n", game.num_players,
                game.starting_stack, menu_path.c_str(), buckets->num_buckets(0), buckets->num_buckets(1),
                buckets->num_buckets(2), buckets->num_buckets(3), threads, static_cast<unsigned long long>(seed));
    std::printf("schedule over %lld iterations: discount every %lld until %lld, prune after %lld, "
                "snapshots every %lld from %lld, average-strategy update every %lld\n",
                static_cast<long long>(iterations), static_cast<long long>(schedule.algorithm.discount_interval),
                static_cast<long long>(schedule.algorithm.discount_until), static_cast<long long>(schedule.algorithm.prune_after),
                static_cast<long long>(schedule.snapshot_interval), static_cast<long long>(schedule.snapshot_start),
                static_cast<long long>(strategy_interval));
    if (true_average) std::printf("true average on every round, built as the other players act; no snapshots\n");
    if (trainer.iterations() > 0) std::printf("resumed at iteration %lld\n", static_cast<long long>(trainer.iterations()));
    std::printf("%12s %6s %12s %14s %14s %9s %9s\n", "iteration", "done", "hands/s", "decisions", "hand ends", "tree GB", "peak GB");

    // Progress lines are spaced by time; the chunk size follows the measured speed.
    int64_t report_every = 100000;
    const int64_t checkpoint_every = std::max<int64_t>(1, iterations / std::max(1, checkpoints));
    const int64_t milestone_every = std::max<int64_t>(1, iterations / std::max(1, milestones));
    std::string previous_checkpoint;
    const auto next_multiple = [](int64_t t, int64_t every) { return (t / every + 1) * every; };
    const auto next_snapshot = [&](int64_t t) {
        if (true_average) return std::numeric_limits<int64_t>::max();
        return t < schedule.snapshot_start ? schedule.snapshot_start
                                           : schedule.snapshot_start + next_multiple(t - schedule.snapshot_start, schedule.snapshot_interval);
    };
    using Clock = std::chrono::steady_clock;
    while (trainer.iterations() < iterations) {
        const int64_t t = trainer.iterations();
        const int64_t until = std::min({iterations, t + report_every, next_multiple(t, checkpoint_every), next_snapshot(t)});
        const auto start = Clock::now();
        trainer.run(until - t);
        const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
        report_every = std::max<int64_t>(1000, static_cast<int64_t>(static_cast<double>(until - t) / seconds * report_seconds));

        rusage usage{};
        getrusage(RUSAGE_SELF, &usage);
#ifdef __APPLE__
        const double peak_gb = static_cast<double>(usage.ru_maxrss) / 1e9;  // bytes
#else
        const double peak_gb = static_cast<double>(usage.ru_maxrss) / 1e6;  // kilobytes
#endif
        // One hand is dealt and played out per player per iteration.
        std::printf("%12lld %5.0f%% %12.0f %14llu %14llu %9.2f %9.2f\n", static_cast<long long>(until),
                    100.0 * static_cast<double>(until) / static_cast<double>(iterations),
                    static_cast<double>(until - t) * game.num_players / seconds,
                    static_cast<unsigned long long>(trainer.decisions_reached()),
                    static_cast<unsigned long long>(trainer.hand_ends_reached()),
                    static_cast<double>(trainer.bytes_allocated()) / 1e9, peak_gb);
        std::fflush(stdout);

        if (!true_average && until >= schedule.snapshot_start && (until - schedule.snapshot_start) % schedule.snapshot_interval == 0) {
            if (!add_snapshot(trainer, snapshots_sum, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
            std::printf("  snapshot added at %lld\n", static_cast<long long>(until));
        }
        if (until % checkpoint_every == 0 || until == iterations) {
            const auto write_start = Clock::now();
            const std::string name = out + "/checkpoint_" + std::to_string(until) + ".checkpoint";
            if (!trainer.save(name, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
            std::error_code ignored;
            std::filesystem::remove(out + "/latest.checkpoint", ignored);
            std::filesystem::create_symlink(std::filesystem::path(name).filename(), out + "/latest.checkpoint", ignored);
            const bool milestone = until % milestone_every == 0 || until == iterations;
            // The snapshot sum as it stood at a milestone, so each can be played later.
            // When the working sum lives elsewhere, keep a copy beside the
            // checkpoint so a restart after losing that storage can go on.
            if (snapshots_dir != out && std::filesystem::exists(snapshots_sum)) {
                std::filesystem::copy_file(snapshots_sum, out + "/snapshots.sum", std::filesystem::copy_options::overwrite_existing);
            }
            if (milestone && std::filesystem::exists(snapshots_sum)) {
                std::filesystem::copy_file(snapshots_sum, out + "/snapshots_" + std::to_string(until) + ".sum",
                                           std::filesystem::copy_options::overwrite_existing);
            }
            if (!previous_checkpoint.empty()) std::filesystem::remove(previous_checkpoint, ignored);
            previous_checkpoint = milestone ? "" : name;
            std::printf("  checkpoint written in %.0f s%s: %s\n", std::chrono::duration<double>(Clock::now() - write_start).count(),
                        milestone ? " (milestone, kept)" : "", name.c_str());
        }
    }
    return 0;
}
