// Turns a finished training run into the compact strategy file the player
// reads, and prints the strategy before the flop so it can be eyeballed.
//
//   build/export_blueprint --checkpoint FILE --snapshots FILE --out FILE [--players 6] [--stack 10000]
//                          [--menu menus/paper.menu] [--tables tables] [--chart-only yes]
//                          [--true-average yes]   for a run trained with train --true-average yes

#include <cstdio>
#include <cstdlib>
#include <string>

#include "abstraction/buckets.h"
#include "blueprint/blueprint_file.h"
#include "blueprint/schedule.h"

namespace {

using namespace poker;

// Prints a 13 x 13 grid: suited hands above the diagonal, offsuit below.
void grid(const char* title, const BlueprintPolicy& policy, const Node* node, const HandState& state, const Bucketer& buckets,
          const std::vector<Action>& actions, int what) {
    std::printf("\n%s\n    ", title);
    for (int c = 12; c >= 0; --c) std::printf("%4c", kRankChars[static_cast<size_t>(c)]);
    std::printf("\n");
    double weighted = 0, hands = 0;
    for (int row = 12; row >= 0; --row) {
        std::printf("%4c", kRankChars[static_cast<size_t>(row)]);
        for (int col = 12; col >= 0; --col) {
            // Row above column in rank: suited. Otherwise offsuit or a pair.
            const bool suited = row > col;
            const Card hole[2] = {make_card(row, 0), make_card(col, suited ? 0 : 1)};
            double sigma[16];
            policy.strategy(BlueprintTrainer::as_decision(node), buckets.bucket(0, hole, nullptr), sigma);
            double share = 0;
            for (size_t a = 0; a < actions.size(); ++a) {
                const bool raise = actions[a].type == ActionType::Raise;
                const bool fold = actions[a].type == ActionType::Fold;
                if ((what == 0 && raise) || (what == 1 && !raise && !fold) || (what == 2 && fold)) share += sigma[a];
            }
            std::printf("%4.0f", 100 * share);
            const double combos = row == col ? 6 : suited ? 4 : 12;
            weighted += combos * share;
            hands += combos;
        }
        std::printf("\n");
    }
    std::printf("    all hands: %.1f%%\n", 100 * weighted / hands);
    (void)state;
}

}  // namespace

int main(int argc, char** argv) {
    GameConfig game;
    std::string checkpoint, snapshot_path, out, menu_path = "menus/paper.menu", tables = "tables";
    bool chart_only = false, true_average = false;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--checkpoint") checkpoint = value;
        else if (flag == "--snapshots") snapshot_path = value;
        else if (flag == "--out") out = value;
        else if (flag == "--players") game.num_players = std::atoi(value.c_str());
        else if (flag == "--stack") game.starting_stack = std::atoi(value.c_str());
        else if (flag == "--bomb-ante") game.bomb_ante = std::atoi(value.c_str());
        else if (flag == "--menu") menu_path = value;
        else if (flag == "--tables") tables = value;
        else if (flag == "--chart-only") chart_only = value == "yes";
        else if (flag == "--true-average") true_average = value == "yes";
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    std::string error;
    const auto menu = BetMenu::load(menu_path, &error);
    if (!menu) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    const auto buckets = CardAbstraction::load(tables, &error);
    if (!buckets) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    const MccfrConfig algorithm = true_average ? true_average_schedule(1).algorithm : paper_schedule(1, 10000, first_round(game)).algorithm;
    BlueprintTrainer trainer(game, *menu, *buckets, algorithm, 1, 1);
    if (!trainer.load(checkpoint, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    std::optional<SnapshotAverage> snapshots;
    if (!snapshot_path.empty() && !chart_only) {
        snapshots = SnapshotAverage::load(trainer, snapshot_path, &error);
        if (!snapshots) return std::fprintf(stderr, "%s\n", error.c_str()), 2;
    }
    const BlueprintPolicy policy{&trainer, snapshots ? &*snapshots : nullptr};

    // Before the flop: the first player to act, then the next player facing each raise.
    const HandState start(game);
    std::vector<Action> actions;
    menu->actions(start, actions);
    std::printf("First to act before the flop (seat %d). Actions:", start.player_to_act());
    for (const Action a : actions) {
        std::printf(" %s", a.type == ActionType::Fold ? "fold" : a.type == ActionType::Call ? "call" : ("raise-to-" + std::to_string(a.raise_to)).c_str());
    }
    std::printf("\n");
    grid("Raise, percent of the time", policy, trainer.root(), start, *buckets, actions, 0);
    grid("Call (limp), percent of the time", policy, trainer.root(), start, *buckets, actions, 1);
    grid("Fold, percent of the time", policy, trainer.root(), start, *buckets, actions, 2);
    // Share of each raise size across all hands.
    for (size_t a = 0; a < actions.size(); ++a) {
        double weighted = 0;
        for (int x = 0; x < kNumCards; ++x) {
            for (int y = x + 1; y < kNumCards; ++y) {
                const Card hole[2] = {static_cast<Card>(x), static_cast<Card>(y)};
                double sigma[16];
                policy.strategy(BlueprintTrainer::as_decision(trainer.root()), buckets->bucket(0, hole, nullptr), sigma);
                weighted += sigma[a];
            }
        }
        std::printf("  %s %d: %.1f%% of hands\n", actions[a].type == ActionType::Fold ? "fold" : actions[a].type == ActionType::Call ? "call" : "raise to",
                    actions[a].raise_to, 100 * weighted / 1326);
    }
    for (size_t a = 0; a < actions.size(); ++a) {
        if (actions[a].type != ActionType::Raise || actions[a].raise_to >= game.starting_stack) continue;
        const Node* next = BlueprintTrainer::child(trainer.root(), static_cast<int>(a));
        if (!next || next->terminal) continue;
        HandState state = start;
        state.apply(actions[a]);
        std::vector<Action> replies;
        menu->actions(state, replies);
        const std::string title = "Facing a raise to " + std::to_string(actions[a].raise_to) + ": re-raise, percent of the time";
        grid(title.c_str(), policy, next, state, *buckets, replies, 0);
        const std::string fold_title = "Facing a raise to " + std::to_string(actions[a].raise_to) + ": fold, percent of the time";
        grid(fold_title.c_str(), policy, next, state, *buckets, replies, 2);
    }

    if (chart_only || out.empty()) return 0;
    if (!export_blueprint(policy, out, &error)) return std::fprintf(stderr, "%s\n", error.c_str()), 1;
    std::printf("\nwrote %s\n", out.c_str());
    return 0;
}
