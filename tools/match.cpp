// Plays a table of players against each other and reports who won.
//
//   build/match --players six-small,rules,rules,rules,rules,rules [--hands 100000] [--stacks carry|reset] [--stack 10000]
//               [--seed 1] [--engines engines] [--player-files players] [--bomb-ante 1000]
//
// --stack is the starting stack in chips (the big blind is 100).
//
// Players are listed by seat. Each is a built-in (call, fold, random, rules)
// or the name of a file in players/. Two to nine seats.
//
// Reports big blinds won per 100 hands for each seat with a 95% interval,
// how many answers the table had to correct, and how many hands were
// replayed through the rules and matched their recorded result.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>

#include "agents/players.h"
#include "table/table.h"

int main(int argc, char** argv) {
    using namespace poker;
    std::string names = "call,call", engines_directory = "engines", players_directory = "players";
    long hands = 100000;
    uint64_t seed = 1;
    TableConfig config;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--players") names = value;
        else if (flag == "--hands") hands = std::atol(value.c_str());
        else if (flag == "--stacks") config.carry_stacks = value != "reset";
        else if (flag == "--stack") config.starting_stack = std::atoi(value.c_str());
        else if (flag == "--bomb-ante") config.bomb_ante = std::atoi(value.c_str());
        else if (flag == "--seed") seed = static_cast<uint64_t>(std::atoll(value.c_str()));
        else if (flag == "--engines") engines_directory = value;
        else if (flag == "--player-files") players_directory = value;
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    EngineStore engines(engines_directory);
    std::vector<std::unique_ptr<SeatPlayer>> owned;
    std::vector<SeatPlayer*> seats;
    std::istringstream list(names);
    std::string name, error;
    while (std::getline(list, name, ',')) {
        auto player = make_player(name, engines, players_directory, seed + owned.size(), &error);
        if (!player) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
        seats.push_back(player.get());
        owned.push_back(std::move(player));
    }
    if (seats.size() < 2 || seats.size() > 9) return std::fprintf(stderr, "a table has two to nine seats\n"), 2;

    Table table(config, seats, seed);
    const size_t n = seats.size();
    std::vector<double> total(n, 0.0), squares(n, 0.0);
    long verified = 0;
    long fallbacks = 0, decisions = 0;
    std::map<std::string, long> by_engine;
    const auto started = std::chrono::steady_clock::now();
    for (long h = 0; h < hands; ++h) {
        const HandRecord record = table.play_hand();
        verified += Table::verify(record, config);
        decisions += static_cast<long>(record.actions.size());
        for (const RecordedAction& a : record.actions) {
            fallbacks += a.engine.rfind("fallback:", 0) == 0;
            if (!a.engine.empty()) ++by_engine[a.engine];
        }
        for (size_t p = 0; p < n; ++p) {
            const double won = record.payoffs[p] / config.big_blind;
            const size_t seat = static_cast<size_t>(record.seat_of_position[p]);
            total[seat] += won;
            squares[seat] += won * won;
        }
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("%ld hands, %zu seats, stacks of %d %s\n", hands, n, config.starting_stack,
                config.carry_stacks ? "carried over" : "reset every hand");
    std::printf("%-4s %-16s %14s %10s %8s\n", "seat", "player", "bb per 100", "+/- 95%", "rebuys");
    for (size_t seat = 0; seat < n; ++seat) {
        const double mean = total[seat] / static_cast<double>(hands);
        const double error95 = 1.96 * std::sqrt(std::max(0.0, squares[seat] / static_cast<double>(hands) - mean * mean) / static_cast<double>(hands));
        std::printf("%-4zu %-16s %+14.1f %10.1f %8d\n", seat, seats[seat]->name().c_str(), 100 * mean, 100 * error95,
                    table.rebuys(static_cast<int>(seat)));
    }
    std::printf("answers the table had to correct: %ld\nhands replayed through the rules and matched: %ld of %ld\n",
                table.corrections(), verified, hands);
    std::printf("%.1f microseconds per decision over %ld decisions, all seats\n", decisions ? 1e6 * seconds / static_cast<double>(decisions) : 0.0, decisions);
    for (const auto& [engine, count] : by_engine) std::printf("decisions answered by %s: %ld\n", engine.c_str(), count);
    // A player with no engine for the hand, or a remote one that got no answer.
    if (fallbacks > 0) std::printf("decisions answered by a player's fallback, not its engine: %ld\n", fallbacks);
    return verified == hands ? 0 : 1;
}
