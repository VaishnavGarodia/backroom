// Measures what search adds to an engine at a table of any size.
//
//   build/evaluate_multi --engine six-100bb-river-search [--deals 20000] [--threads N] [--seed 1] [--stack 10000]
//                        [--field blueprint|search] [--jitter 0.5] [--passes N] [--seconds S] [--vector-passes N]
//                        [--vector-seconds S] [--solver vector|sampled] [--buckets N] [--ranges search|blueprint] [--flop-many leaves|end] [--turn-iterations N]
//                        [--river-iterations N] [--play final|average] [--exact-two yes|no] [--preflop yes|no]
//                        [--adaptive yes] [--min-seconds S] [--stable-within P] [--big-pot-bb N] [--turn-seconds S]
//                        [--river-seconds S] [--search-threads N] [--sampled-threads N]
//                        [--first flop|turn|river|none] [--last flop|turn|river] [--engines engines]
//                        [--short CHIPS] [--shover made|any]
//
// Every deal is played twice with the same cards and the same luck: once with
// every seat on the engine's blueprint, once with one seat (a different one
// each deal) searching. Until the searching seat first searches, the two
// hands are the same hand, so the difference between its two results is all
// the search's doing and most of the noise cancels. A deal on which the seat
// never reaches a searched decision is played once and counts as no
// difference.
//
// With --jitter J every raise by another seat is scaled by a random factor
// between e^-J and e^J, so the seat meets bet sizes the blueprint was not
// trained with: the blueprint has to round them to a size it knows, search
// puts the real size in its tree.
//
// With --field search the other seats search too, in both hands, so the
// figure is what the seat gains by searching among players who search.
//
// With --short one seat (a different one every few deals) starts the hand
// with that many chips and the rest with the table's stack; the seat
// measured is always one of the others. With --shover the short seat moves
// all-in the first time it may raise on the flop: with top pair or better or
// a draw ("made"), or with every hand ("any"), the same in both hands of a
// pair. That is the table the trained strategy never saw: a small all-in
// with players still to act.
//
// The budget flags replace the engine's own, so one engine file can be
// measured at several budgets. Each search runs on one thread and the
// threads play deals side by side, unless --search-threads says otherwise:
// for a measurement at the budgets the engines play with, give
// --search-threads 16 and the times in seconds, and a small --threads.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include "agents/engine.h"
#include "flop_kinds.h"

namespace {

using namespace poker;


struct Tally {
    long deals = 0, searched_deals = 0, decisions = 0, solves = 0, settled = 0, timed_out = 0;
    double solve_seconds = 0;
    long decisions_by_players[kMaxSeats + 1] = {};
    double seconds = 0, sum = 0, squares = 0, base = 0;
    double sum_by_players[kMaxSeats + 1] = {};
    long deals_by_players[kMaxSeats + 1] = {};
    void add(const Tally& other) {
        deals += other.deals, searched_deals += other.searched_deals, decisions += other.decisions;
        seconds += other.seconds, sum += other.sum, squares += other.squares, base += other.base;
        solves += other.solves, settled += other.settled, timed_out += other.timed_out, solve_seconds += other.solve_seconds;
        for (int i = 0; i <= kMaxSeats; ++i) {
            decisions_by_players[i] += other.decisions_by_players[i];
            sum_by_players[i] += other.sum_by_players[i];
            deals_by_players[i] += other.deals_by_players[i];
        }
    }
};

struct Outcome {
    double payoff = 0;        // the seat's result, in big blinds
    int searched = 0;         // decisions the seat would search (or did)
    int players_at_first = 0; // how many were in the hand at the first of them
    double seconds = 0;
    int solves = 0;           // subgames the seat solved, before the flop included
    int settled = 0, timed_out = 0;
    double solve_seconds = 0;
};

}  // namespace

int main(int argc, char** argv) {
    std::string engine_name, engines_directory = "engines", field = "blueprint";
    long deals = 20000;
    int threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    uint64_t seed = 1;
    int stack = 0, short_stack = 0;
    std::string shover;
    double jitter = 0;
    std::vector<std::pair<std::string, std::string>> overrides;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--engine") engine_name = value;
        else if (flag == "--engines") engines_directory = value;
        else if (flag == "--deals") deals = std::atol(value.c_str());
        else if (flag == "--threads") threads = std::atoi(value.c_str());
        else if (flag == "--seed") seed = static_cast<uint64_t>(std::atoll(value.c_str()));
        else if (flag == "--stack") stack = std::atoi(value.c_str());
        else if (flag == "--field") field = value;
        else if (flag == "--jitter") jitter = std::atof(value.c_str());
        else if (flag == "--short") short_stack = std::atoi(value.c_str());
        else if (flag == "--shover") shover = value;
        else overrides.emplace_back(flag, value);
    }
    std::string error;
    const auto engine = Engine::load(engines_directory, engine_name, &error);
    if (!engine) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    SearchSettings searching = engine->search_settings();
    searching.threads = 1;
    int search_threads = 1, sampled_threads = 0;
    for (const auto& [flag, value] : overrides) {
        if (flag == "--passes") searching.multi_passes = std::atoll(value.c_str());
        else if (flag == "--seconds") searching.multi_seconds = std::atof(value.c_str()), searching.multi_passes = 0;
        else if (flag == "--vector-passes") searching.vector_passes = std::atoll(value.c_str());
        else if (flag == "--vector-seconds") searching.vector_seconds = std::atof(value.c_str()), searching.vector_passes = 0;
        else if (flag == "--adaptive") searching.adaptive = value == "yes";
        else if (flag == "--adaptive-stretch") searching.adaptive_stretch = std::atof(value.c_str());
        else if (flag == "--min-seconds") searching.min_seconds = std::atof(value.c_str());
        else if (flag == "--stable-within") searching.stable_within = std::atof(value.c_str());
        else if (flag == "--big-pot-bb") searching.big_pot_bb = std::atof(value.c_str());
        else if (flag == "--turn-seconds") searching.turn_seconds = std::atof(value.c_str()), searching.turn_iterations = 0;
        else if (flag == "--river-seconds") searching.river_seconds = std::atof(value.c_str()), searching.river_iterations = 0;
        else if (flag == "--search-threads") search_threads = std::atoi(value.c_str());
        else if (flag == "--sampled-threads") sampled_threads = std::atoi(value.c_str());
        else if (flag == "--ranges") searching.blueprint_opponent_ranges = value == "blueprint";
        else if (flag == "--buckets") searching.own_buckets = std::atoi(value.c_str());
        else if (flag == "--solver") searching.whole_ranges = value != "sampled";
        else if (flag == "--flop-many") searching.flop_depth_limit = value != "end";
        else if (flag == "--turn-iterations") searching.turn_iterations = std::atoi(value.c_str());
        else if (flag == "--river-iterations") searching.river_iterations = std::atoi(value.c_str());
        else if (flag == "--play") searching.play_final = value != "average";
        else if (flag == "--exact-two") searching.exact_two_players = value != "no";
        else if (flag == "--preflop") searching.search_preflop = value == "yes";
        else if (flag == "--off-tree") searching.search_off_tree = value == "yes";
        else if (flag == "--off-tree-ratio") searching.off_tree_ratio = std::atof(value.c_str());
        else if (flag == "--off-tree-all-in") searching.off_tree_all_in = value == "yes";
        else if (flag == "--first") searching.first_street = value == "flop" ? 1 : value == "turn" ? 2 : value == "river" ? 3 : kNumStreets;
        else if (flag == "--last") searching.last_street = value == "flop" ? 1 : value == "turn" ? 2 : 3;
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    searching.threads = search_threads;
    searching.sampled_threads = sampled_threads;
    const SearchSettings plain;  // the blueprint alone
    const SearchSettings& others = field == "search" ? searching : plain;

    GameConfig table = engine->game();
    if (stack > 0) table.starting_stack = stack;
    const int n = table.num_players;
    const BlueprintPlayer player(engine->game(), table, engine->menu(), engine->buckets(), engine->blueprint());

    // Plays one deal. Each seat sees the hand through its own eyes, and draws
    // its luck from the deal, its seat and how far the hand has got, so the
    // same decisions get the same luck in both hands of a pair.
    const auto play = [&](uint64_t deal, int hero, int short_seat, bool hero_searches) {
        std::vector<int> stacks(static_cast<size_t>(n), table.starting_stack);
        if (short_seat >= 0) stacks[static_cast<size_t>(short_seat)] = short_stack;
        bool shover_acted = false;
        Rng cards_rng(seed, deal * 4 + 1);
        std::array<Card, kNumCards> deck;
        for (int c = 0; c < kNumCards; ++c) deck[static_cast<size_t>(c)] = static_cast<Card>(c);
        for (int i = kNumCards - 1; i > 0; --i) std::swap(deck[static_cast<size_t>(i)], deck[cards_rng.below(static_cast<uint32_t>(i + 1))]);
        std::vector<std::array<Card, 2>> hole(static_cast<size_t>(n));
        for (int p = 0; p < n; ++p) hole[static_cast<size_t>(p)] = {deck[static_cast<size_t>(2 * p)], deck[static_cast<size_t>(2 * p + 1)]};
        std::array<Card, 5> board;
        for (int i = 0; i < 5; ++i) board[static_cast<size_t>(i)] = deck[static_cast<size_t>(2 * n + i)];

        std::vector<SearchHand> seats;
        seats.reserve(static_cast<size_t>(n));
        for (int p = 0; p < n; ++p) {
            seats.emplace_back(player, engine->buckets(), engine->blueprint(), p == hero ? (hero_searches ? searching : plain) : others, stacks);
        }
        HandState state(table, stacks);
        Outcome out;
        int step = 0;
        while (!state.is_terminal()) {
            const int actor = state.player_to_act();
            Rng luck(seed ^ 0xA5A5A5A5ull, deal * 4096 + static_cast<uint64_t>(step) * 16 + static_cast<uint64_t>(actor));
            // Searches before the flop are not counted: they only follow a
            // raise of a size the blueprint does not have, and nobody at
            // this table makes one.
            const bool counts = actor == hero && state.street() >= searching.first_street && state.street() <= searching.last_street;
            if (counts && out.searched++ == 0) out.players_at_first = state.players_in_hand();
            const auto start = std::chrono::steady_clock::now();
            Action action = seats[static_cast<size_t>(actor)].decide(hole[static_cast<size_t>(actor)].data(), board.data(), luck);
            if (counts) out.seconds += std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
            // The scripted short stack: all-in the first time it may raise on the flop.
            if (actor == short_seat && !shover.empty() && state.street() == 1 && !shover_acted) {
                shover_acted = true;
                const Action all_in = Action::raise(state.max_raise_to());
                if (state.is_legal(all_in) && shover_moves_in(shover.c_str(), hole[static_cast<size_t>(actor)], board.data())) action = all_in;
            }
            // Opponents who do not bet the sizes the blueprint knows: every
            // raise by another seat is made larger or smaller by a random
            // factor, the same in both hands of a pair.
            if (jitter > 0 && actor != hero && action.type == ActionType::Raise && action.raise_to < state.max_raise_to()) {
                Rng size(seed ^ 0x3C3C3C3Cull, deal * 4096 + static_cast<uint64_t>(step) * 16 + static_cast<uint64_t>(actor));
                const double factor = std::exp((2 * size.uniform() - 1) * jitter);
                const int to = state.bet_to() + static_cast<int>(std::lround((action.raise_to - state.bet_to()) * factor));
                const Action odd = Action::raise(std::clamp(to, std::min(state.min_raise_to(), state.max_raise_to()), state.max_raise_to()));
                if (state.is_legal(odd)) action = odd;
            }
            if (!state.is_legal(action)) {
                std::fprintf(stderr, "illegal action on deal %llu\n", static_cast<unsigned long long>(deal));
                std::exit(1);
            }
            for (int p = 0; p < n; ++p) {
                Rng seen(seed ^ 0x5A5A5A5Aull, deal * 4096 + static_cast<uint64_t>(step) * 16 + static_cast<uint64_t>(p));
                seats[static_cast<size_t>(p)].observe(action, board.data(), seen);
            }
            state.apply(action);
            ++step;
        }
        out.solves = seats[static_cast<size_t>(hero)].solves();
        out.settled = seats[static_cast<size_t>(hero)].settled();
        out.timed_out = seats[static_cast<size_t>(hero)].timed_out();
        out.solve_seconds = seats[static_cast<size_t>(hero)].solve_seconds();
        out.payoff = state.payoffs({hole.data(), hole.size()}, board)[static_cast<size_t>(hero)] / table.big_blind;
        return out;
    };

    std::atomic<long> next{0};
    std::mutex mutex;
    Tally total;
    const auto started = std::chrono::steady_clock::now();
    const auto work = [&] {
        Tally mine;
        for (;;) {
            const long d = next.fetch_add(1);
            if (d >= deals) break;
            // With a short seat: it moves round the table, and the seat measured is each of the others in turn.
            const int short_seat = short_stack > 0 ? static_cast<int>(d / (n - 1) % n) : -1;
            const int hero = short_stack > 0 ? (short_seat + 1 + static_cast<int>(d % (n - 1))) % n : static_cast<int>(d % n);
            const Outcome before = play(static_cast<uint64_t>(d), hero, short_seat, false);
            double difference = 0;
            ++mine.deals;
            mine.base += before.payoff;
            // With a searching field the other seats' searches use their own
            // luck inside the solver, so both hands are always played.
            if (before.searched > 0 || field == "search" || ((jitter > 0 || short_stack > 0) && (searching.search_preflop || searching.search_off_tree))) {
                const Outcome after = play(static_cast<uint64_t>(d), hero, short_seat, true);
                difference = after.payoff - before.payoff;
                if (after.searched > 0 || after.solves > 0) {
                    ++mine.searched_deals;
                    mine.decisions += after.searched;
                    mine.seconds += after.seconds;
                    mine.solves += after.solves, mine.settled += after.settled, mine.timed_out += after.timed_out;
                    mine.solve_seconds += after.solve_seconds;
                    mine.decisions_by_players[after.players_at_first] += after.searched;
                    mine.sum_by_players[after.players_at_first] += difference;
                    ++mine.deals_by_players[after.players_at_first];
                }
            }
            mine.sum += difference;
            mine.squares += difference * difference;
        }
        std::lock_guard<std::mutex> lock(mutex);
        total.add(mine);
    };
    std::vector<std::thread> running;
    for (int t = 1; t < threads; ++t) running.emplace_back(work);
    work();
    for (std::thread& thread : running) thread.join();
    const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();

    const double mean = total.sum / static_cast<double>(total.deals);
    const double error95 = 1.96 * std::sqrt(std::max(0.0, total.squares / static_cast<double>(total.deals) - mean * mean) / static_cast<double>(total.deals));
    std::printf("%s: %ld deals, %d seats, stacks of %d, field on %s", engine_name.c_str(), total.deals, n, table.starting_stack, field.c_str());
    if (jitter > 0) std::printf(", other seats' raises scaled by up to %.2fx either way", std::exp(jitter));
    if (short_stack > 0) std::printf(", one seat short with %d%s%s", short_stack, shover.empty() ? "" : ", moving in on the flop with ", shover == "any" ? "any hand" : shover.empty() ? "" : "top pair or better or a draw");
    std::printf("\n");
    std::printf("search over the blueprint: %+.2f bb per 100 hands, plus or minus %.2f at 95%%\n", 100 * mean, 100 * error95);
    std::printf("the seat on the blueprint alone: %+.2f bb per 100 hands (unpaired, noisy)\n", 100 * total.base / static_cast<double>(total.deals));
    std::printf("deals with a searched decision: %ld (%.1f%%), %ld decisions, %.3f s each on one thread\n", total.searched_deals,
                100.0 * static_cast<double>(total.searched_deals) / static_cast<double>(total.deals), total.decisions,
                total.decisions ? total.seconds / static_cast<double>(total.decisions) : 0.0);
    if (total.solves > 0) {
        std::printf("subgames solved: %ld, %.3f s each", total.solves, total.solve_seconds / static_cast<double>(total.solves));
        if (total.settled + total.timed_out > 0) {
            std::printf("; of the adaptive ones %ld stopped settled and %ld at the most they may take", total.settled, total.timed_out);
        }
        std::printf("\n");
    }
    for (int k = 2; k <= kMaxSeats; ++k) {
        if (!total.deals_by_players[k]) continue;
        std::printf("  first searched with %d players in: %ld deals, %ld decisions, %+.2f bb per 100 of all hands\n", k, total.deals_by_players[k],
                    total.decisions_by_players[k], 100 * total.sum_by_players[k] / static_cast<double>(total.deals));
    }
    std::printf("%.0f seconds on %d threads\n", elapsed, threads);
    return 0;
}
