// Prints an engine's strategy before the flop for every seat that can open:
// what each of the 169 starting hands does when everyone before it has folded.
//
//   build/preflop_chart --engine six-100bb [--engines engines]
//
// One line per seat and hand, tab separated: engine, seat, players still to
// act behind, hand, percent raise, percent call, percent fold, then the
// percent for each action on the menu in order. A header line per seat names
// those actions. Seats are positions: 0 the small blind, 1 the big blind, the
// last one the button.

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

#include "abstraction/bet_menu.h"
#include "abstraction/buckets.h"
#include "blueprint/blueprint_file.h"

int main(int argc, char** argv) {
    using namespace poker;
    std::string name, directory = "engines";
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--engine") name = value;
        else if (flag == "--engines") directory = value;
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    // The same few settings Engine::load reads; the rest of the file is ignored here.
    GameConfig game;
    std::string menu_path, tables, blueprint_path, line;
    std::ifstream in(directory + "/" + name + "/engine.txt");
    if (!in) return std::fprintf(stderr, "no engine named '%s'\n", name.c_str()), 2;
    while (std::getline(in, line)) {
        std::istringstream words(line.substr(0, line.find('#')));
        std::string key, value;
        if (!(words >> key >> value)) continue;
        if (key == "players") game.num_players = std::stoi(value);
        else if (key == "stack") game.starting_stack = std::stoi(value);
        else if (key == "small_blind") game.small_blind = std::stoi(value);
        else if (key == "big_blind") game.big_blind = std::stoi(value);
        else if (key == "menu") menu_path = value;
        else if (key == "tables") tables = value;
        else if (key == "blueprint") blueprint_path = value;
    }
    std::string error;
    const auto menu = BetMenu::load(menu_path, &error);
    if (!menu) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    const auto buckets = CardAbstraction::load(tables, &error);
    if (!buckets) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    int counts[kNumStreets];
    for (int r = 0; r < kNumStreets; ++r) counts[r] = buckets->num_buckets(r);
    const auto blueprint = BlueprintFile::open(blueprint_path, game, *menu, counts, &error);
    if (!blueprint) return std::fprintf(stderr, "%s\n", error.c_str()), 2;

    HandState state(game);
    int decision = 0;
    std::vector<Action> actions;
    // Everyone folds round to the big blind, who has nothing left to decide.
    for (int folded = 0; folded + 1 < game.num_players; ++folded) {
        menu->actions(state, actions);
        const BlueprintFile::Decision& at = blueprint->decision(decision);
        std::printf("#\t%s\tseat %d\tbehind %d\tactions:", name.c_str(), state.player_to_act(), game.num_players - 1 - folded);
        int fold_index = -1;
        for (size_t a = 0; a < actions.size(); ++a) {
            if (actions[a].type == ActionType::Fold) fold_index = static_cast<int>(a), std::printf("\tfold");
            else if (actions[a].type == ActionType::Call) std::printf("\tcall");
            else std::printf("\traise-to-%d", actions[a].raise_to);
        }
        std::printf("\n");
        for (int row = 12; row >= 0; --row) {
            for (int col = 12; col >= 0; --col) {
                // Row above column in rank: suited. Otherwise offsuit or a pair.
                const bool suited = row > col;
                const Card hole[2] = {make_card(row, 0), make_card(col, suited ? 0 : 1)};
                double sigma[16];
                blueprint->strategy(at, buckets->bucket(0, hole, nullptr), sigma);
                double raise = 0, call = 0, fold = 0;
                for (size_t a = 0; a < actions.size(); ++a) {
                    if (actions[a].type == ActionType::Raise) raise += sigma[a];
                    else if (actions[a].type == ActionType::Call) call += sigma[a];
                    else fold += sigma[a];
                }
                const int high = std::max(row, col), low = std::min(row, col);
                std::printf("%s\t%d\t%d\t%c%c%s\t%.1f\t%.1f\t%.1f", name.c_str(), state.player_to_act(), game.num_players - 1 - folded,
                            kRankChars[static_cast<size_t>(high)], kRankChars[static_cast<size_t>(low)], row == col ? "" : suited ? "s" : "o",
                            100 * raise, 100 * call, 100 * fold);
                for (size_t a = 0; a < actions.size(); ++a) std::printf("\t%.1f", 100 * sigma[a]);
                std::printf("\n");
            }
        }
        if (fold_index < 0) break;
        decision = at.child[fold_index];
        state.apply(actions[static_cast<size_t>(fold_index)]);
        if (decision < 0 || state.is_terminal()) break;
    }
    return 0;
}
