// Counts the betting tree of a bet menu and the memory the trainer needs.
//
//   build/tree_size [--menu menus/paper.menu] [--players 6] [--stack 10000] [--buckets 169,200,200,200]
//                   [--bomb-ante 1000]   a bomb pot: everyone antes this, the hand starts on the flop

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "abstraction/tree_size.h"

namespace {

std::string with_commas(uint64_t value) {
    std::string digits = std::to_string(value);
    for (int i = static_cast<int>(digits.size()) - 3; i > 0; i -= 3) digits.insert(static_cast<size_t>(i), ",");
    return digits;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace poker;
    std::string menu_path = "menus/paper.menu";
    GameConfig game;
    int buckets[kNumStreets] = {169, 200, 200, 200};
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--menu") menu_path = value;
        else if (flag == "--players") game.num_players = std::atoi(value.c_str());
        else if (flag == "--stack") game.starting_stack = std::atoi(value.c_str());
        else if (flag == "--bomb-ante") game.bomb_ante = std::atoi(value.c_str());
        else if (flag == "--buckets") std::sscanf(value.c_str(), "%d,%d,%d,%d", &buckets[0], &buckets[1], &buckets[2], &buckets[3]);
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    std::string error;
    const auto menu = BetMenu::load(menu_path, &error);
    if (!menu) return std::fprintf(stderr, "%s\n", error.c_str()), 2;

    const auto start = std::chrono::steady_clock::now();
    const TreeSize size = count_tree(game, *menu);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();

    static const char* names[] = {"preflop", "flop", "turn", "river"};
    if (game.bomb_ante > 0) {
        std::printf("%s, %d players, %d chips, a bomb pot with an ante of %d (big blind %d)\n\n", menu_path.c_str(), game.num_players,
                    game.starting_stack, game.bomb_ante, game.big_blind);
    } else {
        std::printf("%s, %d players, %d chips, blinds %d/%d\n\n", menu_path.c_str(), game.num_players, game.starting_stack,
                    game.small_blind, game.big_blind);
    }
    std::printf("%-8s %16s %16s %16s %8s %10s\n", "round", "decisions", "hand ends", "actions", "buckets", "regrets GB");
    double total_gb = 0;
    uint64_t total_actions = 0;
    for (int s = 0; s < kNumStreets; ++s) {
        // One 4-byte regret per (decision, bucket, action).
        const double gb = static_cast<double>(size.actions[s]) * buckets[s] * 4 / 1e9;
        total_gb += gb;
        total_actions += size.actions[s];
        std::printf("%-8s %16s %16s %16s %8d %10.1f\n", names[s], with_commas(size.decisions[s]).c_str(),
                    with_commas(size.terminals[s]).c_str(), with_commas(size.actions[s]).c_str(), buckets[s], gb);
    }
    std::printf("%-8s %16s %16s %16s %8s %10.1f\n\n", "total", with_commas(size.total_decisions()).c_str(),
                with_commas(size.total_terminals()).c_str(), with_commas(total_actions).c_str(), "", total_gb);
    // Every sequence except the empty one ends in an action, and the trainer
    // keeps one regret per bucket for it, so "actions" above is also the
    // number of sequences minus one.
    const double reached_gb = total_gb * 0.62;
    std::printf("betting sequences in all:  %s\n", with_commas(size.total_sequences()).c_str());
    std::printf("the paper's count:         664,845,654, of which 413,507,309 (62%%) were reached in training\n\n");
    std::printf("regret memory, every sequence allocated:  %5.0f GB\n", total_gb);
    std::printf("regret memory, 62%% reached as in the paper: %4.0f GB   (the paper reports under 512 GB)\n", reached_gb);
    std::printf("\nfits with every sequence allocated?   HBv5 (432 GB): %s   HX (1,408 GB): %s\n",
                total_gb < 432 * 0.9 ? "yes" : "no", total_gb < 1408 * 0.9 ? "yes" : "no");
    std::printf("fits if 62%% are reached?              HBv5 (432 GB): %s   HX (1,408 GB): %s\n",
                reached_gb < 432 * 0.9 ? "yes" : "no", reached_gb < 1408 * 0.9 ? "yes" : "no");
    std::printf("(\"fits\" leaves 10%% of the machine free; the first-round average strategy and\n"
                " bookkeeping add a few GB on top of the regrets)\n");
    std::printf("\ncounted from %s distinct round-start states in %.1f s\n", with_commas(size.distinct_states).c_str(), seconds);
    return 0;
}
