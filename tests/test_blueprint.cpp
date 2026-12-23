#include <cmath>
#include <cstdio>
#include <string>

#include "abstract_holdem.h"
#include "abstraction/tree_size.h"
#include "blueprint/blueprint_file.h"
#include "blueprint/trainer.h"
#include "cfr/mccfr.h"
#include "test.h"

using namespace poker;

namespace {

BetMenu test_menu(const char* text) { return *BetMenu::parse(text, nullptr); }

const char* kSmallMenu = "preflop 1: 0.5 1\npreflop 2+: 1 allin\nflop 1: 0.5 1 allin\nflop 2+: 1 allin\n"
                         "turn 1: 0.5 1 allin\nturn 2+: 1 allin\nriver 1: 0.5 1 allin\nriver 2+: 1 allin\n";
const char* kAllIn = "preflop 1+: allin\nflop 1+: allin\nturn 1+: allin\nriver 1+: allin\n";

GameConfig small_game(int players, int stack) {
    GameConfig game;
    game.num_players = players;
    game.starting_stack = stack;
    return game;
}

// Every part of the paper's schedule switched on, at toy thresholds.
MccfrConfig busy_schedule() {
    MccfrConfig config;
    config.strategy_interval = 3;
    config.average_max_round = 0;
    config.prune_after = 150;
    config.prune_threshold = -400;
    config.regret_floor = -600;
    config.discount_interval = 40;
    config.discount_until = 250;
    return config;
}

// Compares every regret and average count in the full-scale trainer's tree
// with the reference trainer's table. Returns the number that differ.
long differences(const BlueprintTrainer& trainer, const MccfrTrainer<AbstractHoldem>& reference, long* compared) {
    long wrong = 0;
    std::vector<uint8_t> path;
    auto walk = [&](auto&& self, const DecisionNode* node) -> void {
        const int n = node->num_actions;
        for (int bucket = 0; bucket < trainer.buckets().num_buckets(node->street); ++bucket) {
            const auto* infoset = reference.find(path_key(path, bucket));
            for (int a = 0; a < n; ++a) {
                const size_t i = static_cast<size_t>(bucket * n + a);
                const int32_t regret = node->regret[i].load();
                const double average = node->average ? node->average[i].load() : 0.0;
                const int32_t expected_regret = infoset ? infoset->regret[static_cast<size_t>(a)] : 0;
                const double expected_average = infoset ? infoset->average[static_cast<size_t>(a)] : 0.0;
                wrong += regret != expected_regret;
                wrong += std::fabs(average - expected_average) > 1e-4 * (1 + expected_average);
                *compared += regret != 0;
            }
        }
        for (int a = 0; a < n; ++a) {
            const Node* next = BlueprintTrainer::child(node, a);
            if (!next || next->terminal) continue;
            path.push_back(static_cast<uint8_t>(a));
            self(self, BlueprintTrainer::as_decision(next));
            path.pop_back();
        }
    };
    walk(walk, trainer.root());
    return wrong;
}

}  // namespace

TEST(blueprint_matches_the_reference_trainer_exactly) {
    // With one thread, the full-scale trainer must make the same decisions in
    // the same order as the reference trainer checked on the toy games, so every
    // regret must be identical. Discounting, pruning, the floor and the
    // average strategy are all active.
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    for (const int players : {2, 3}) {
        const GameConfig game = small_game(players, players == 2 ? 1500 : 800);
        const MccfrConfig config = busy_schedule();
        const AbstractHoldem holdem{game, &menu, &buckets};
        MccfrTrainer<AbstractHoldem> reference(holdem, config, 42);
        BlueprintTrainer trainer(game, menu, buckets, config, 42, 1);
        for (const int64_t step : {37, 163, 300}) {
            reference.run(step);
            trainer.run(step);
            long compared = 0;
            CHECK(differences(trainer, reference, &compared) == 0);
            CHECK(compared > 500);
        }
        CHECK(trainer.iterations() == 500 && reference.iterations() == 500);
        CHECK(static_cast<int64_t>(trainer.pruned_actions()) == reference.pruned_actions());
        CHECK(trainer.pruned_actions() > 0);
    }
}

TEST(blueprint_matches_the_reference_trainer_exactly_in_a_bomb_pot) {
    // The same check for a hand that begins on the flop with the antes in.
    // The flop is the first round, so it is the one with an average strategy.
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    for (const int players : {2, 3, 5}) {
        GameConfig game = small_game(players, players == 5 ? 500 : 900);
        game.bomb_ante = 200;
        MccfrConfig config = busy_schedule();
        config.average_max_round = first_round(game);
        const AbstractHoldem holdem{game, &menu, &buckets};
        MccfrTrainer<AbstractHoldem> reference(holdem, config, 42);
        BlueprintTrainer trainer(game, menu, buckets, config, 42, 1);
        for (const int64_t step : {37, 163, 300}) {
            reference.run(step);
            trainer.run(step);
            long compared = 0;
            CHECK(differences(trainer, reference, &compared) == 0);
            CHECK(compared > 200);
        }
        CHECK(static_cast<int64_t>(trainer.pruned_actions()) == reference.pruned_actions());
        CHECK(trainer.root()->street == 1 && trainer.root()->average != nullptr);
        const TreeSize size = count_tree(game, menu);
        CHECK(size.decisions[0] == 0 && size.decisions[1] > 0);
    }
}

TEST(blueprint_tree_grows_to_the_counted_size) {
    // Heads-up with all-in as the only raise has 16 decisions and 18 ways
    // for the hand to end (tests/test_bet_menu.cpp). The traverser's own fold
    // never needs a node, so of the 18 only those an opponent's action leads
    // to are built; training must reach every decision.
    const BetMenu menu = test_menu(kAllIn);
    const TestBuckets buckets;
    const GameConfig game = small_game(2, 200);
    BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 7, 1);
    trainer.run(3000);
    const TreeSize size = count_tree(game, menu);
    CHECK(trainer.decisions_reached() == size.total_decisions());
    CHECK(trainer.hand_ends_reached() <= size.total_terminals() && trainer.hand_ends_reached() >= 10);
    long walked = 0;
    trainer.for_each_decision([&](const DecisionNode*) { ++walked; });
    CHECK(walked == 16);
}

TEST(blueprint_saves_and_resumes) {
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    const GameConfig game = small_game(3, 800);
    const MccfrConfig config = busy_schedule();
    BlueprintTrainer trainer(game, menu, buckets, config, 5, 1);
    trainer.run(400);
    std::string error;
    CHECK(trainer.save(testing::scratch("test.checkpoint"), &error));

    BlueprintTrainer loaded(game, menu, buckets, config, 5, 1);
    CHECK(loaded.load(testing::scratch("test.checkpoint"), &error));
    CHECK(loaded.iterations() == 400);
    CHECK(loaded.decisions_reached() == trainer.decisions_reached());
    CHECK(loaded.hand_ends_reached() == trainer.hand_ends_reached());
    // Same tree, same numbers.
    std::vector<const DecisionNode*> a, b;
    trainer.for_each_decision([&](const DecisionNode* node) { a.push_back(node); });
    loaded.for_each_decision([&](const DecisionNode* node) { b.push_back(node); });
    long wrong = a.size() != b.size();
    for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
        const size_t entries = static_cast<size_t>(buckets.num_buckets(a[i]->street)) * a[i]->num_actions;
        wrong += a[i]->num_actions != b[i]->num_actions || a[i]->player != b[i]->player;
        for (size_t k = 0; k < entries; ++k) {
            wrong += a[i]->regret[k].load() != b[i]->regret[k].load();
            if (a[i]->average) wrong += a[i]->average[k].load() != b[i]->average[k].load();
        }
    }
    CHECK(wrong == 0);
    // It keeps training from where it stopped.
    loaded.run(100);
    CHECK(loaded.iterations() == 500 && loaded.decisions_reached() >= trainer.decisions_reached());

    // A checkpoint from a different setup is refused.
    BlueprintTrainer other(small_game(2, 800), menu, buckets, config, 5, 1);
    CHECK(!other.load(testing::scratch("test.checkpoint"), &error) && error.find("different") != std::string::npos);
    CHECK(!other.load(testing::scratch("missing.checkpoint"), &error));
}

TEST(blueprint_runs_on_many_threads) {
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    const GameConfig game = small_game(3, 800);
    MccfrConfig config = busy_schedule();
    BlueprintTrainer trainer(game, menu, buckets, config, 9, 4);
    trainer.run(3000);
    CHECK(trainer.iterations() == 3000);
    int32_t lowest = 0, highest = 0;
    double counted = 0;
    trainer.for_each_decision([&](const DecisionNode* node) {
        const size_t entries = static_cast<size_t>(buckets.num_buckets(node->street)) * node->num_actions;
        for (size_t k = 0; k < entries; ++k) {
            lowest = std::min(lowest, node->regret[k].load());
            highest = std::max(highest, node->regret[k].load());
            if (node->average) counted += node->average[k].load();
        }
    });
    CHECK(lowest >= config.regret_floor && lowest < config.prune_threshold && highest > 0);
    CHECK(counted > 0);
    // Much the same tree as one thread builds.
    BlueprintTrainer single(game, menu, buckets, config, 9, 1);
    single.run(3000);
    const double ratio = static_cast<double>(trainer.decisions_reached()) / static_cast<double>(single.decisions_reached());
    CHECK(ratio > 0.8 && ratio < 1.25);
}

#include "blueprint/match.h"
#include "blueprint/schedule.h"
#include "blueprint/snapshot.h"

TEST(schedule_keeps_the_papers_proportions) {
    const Schedule s = paper_schedule(11520000);  // 1,000 iterations per paper minute
    CHECK(s.algorithm.discount_interval == 10000 && s.algorithm.discount_until == 400000);
    CHECK(s.algorithm.prune_after == 200000 && s.algorithm.strategy_interval == 10000);
    CHECK(s.snapshot_start == 800000 && s.snapshot_interval == 200000);
    CHECK(s.algorithm.prune_threshold == -300000000 && s.algorithm.regret_floor == -310000000);
    CHECK(s.algorithm.average_max_round == 0 && s.algorithm.explore_probability == 0.05);
}

TEST(snapshots_sum_the_current_strategy) {
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    const GameConfig game = small_game(2, 1000);
    BlueprintTrainer trainer(game, menu, buckets, busy_schedule(), 3, 1);
    const std::string path = testing::scratch("test_snapshots.sum");
    std::remove(path.c_str());
    std::string error;

    // Remember the strategy at the first snapshot, train on (the tree grows), snapshot again.
    trainer.run(200);
    CHECK(add_snapshot(trainer, path, &error));
    std::unordered_map<const DecisionNode*, std::vector<double>> first;
    trainer.for_each_decision([&](const DecisionNode* node) {
        auto& rows = first[node];
        for (int b = 0; b < buckets.num_buckets(node->street); ++b) {
            double sigma[16];
            trainer.current_strategy(node, b, sigma);
            rows.insert(rows.end(), sigma, sigma + node->num_actions);
        }
    });
    trainer.run(400);
    CHECK(add_snapshot(trainer, path, &error));
    CHECK(trainer.decisions_reached() > first.size());

    const auto average = SnapshotAverage::load(trainer, path, &error);
    CHECK(average.has_value() && average->snapshots() == 2);
    long wrong = 0, checked = 0;
    trainer.for_each_decision([&](const DecisionNode* node) {
        const int n = node->num_actions;
        for (int b = 0; b < buckets.num_buckets(node->street); ++b) {
            double now[16], got[16];
            trainer.current_strategy(node, b, now);
            if (!average->strategy(node, b, got)) {
                wrong += node->street > 0;
                continue;
            }
            wrong += node->street == 0;  // the first round is never in the file
            const auto found = first.find(node);
            for (int a = 0; a < n; ++a) {
                // A sequence that did not exist at the first snapshot was uniform then.
                const double before = found != first.end() ? found->second[static_cast<size_t>(b * n + a)] : 1.0 / n;
                wrong += std::fabs(got[a] - (before + now[a]) / 2) > 0.01;
                ++checked;
            }
        }
    });
    CHECK(wrong == 0 && checked > 1000);
    CHECK(!SnapshotAverage::load(trainer, testing::scratch("missing.sum"), &error));
}

TEST(match_is_even_against_itself_and_rewards_training) {
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    const GameConfig game = small_game(3, 1000);
    const MccfrConfig config = MccfrConfig::plain();
    BlueprintTrainer untrained(game, menu, buckets, config, 1, 1), trained(game, menu, buckets, config, 1, 2);
    trained.run(60000);
    const BlueprintPolicy novice{&untrained, nullptr}, expert{&trained, nullptr};

    // Same strategy in every seat: exactly zero, since every deal is played from every seating.
    const MatchResult self = play_match(expert, expert, 2000, 5, 2);
    CHECK(std::fabs(self.mbb_per_hand) < 1e-9 && self.hands == 2000 * 6);
    // The trained strategy beats one that plays at random, beyond any doubt.
    const MatchResult result = play_match(expert, novice, 20000, 5, 2);
    CHECK(result.mbb_per_hand > 5 * result.standard_error && result.mbb_per_hand > 100);
    // And the result is the mirror image from the other side.
    const MatchResult mirror = play_match(novice, expert, 20000, 5, 2);
    CHECK(mirror.mbb_per_hand < -5 * mirror.standard_error);
}

TEST(exported_blueprint_reads_back_the_same_strategy) {
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    const GameConfig game = small_game(2, 1000);
    BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 1, 2);
    trainer.run(20000);
    const BlueprintPolicy policy{&trainer, nullptr};
    std::string error;
    CHECK(export_blueprint(policy, testing::scratch("test.blueprint"), &error));
    const int counts[kNumStreets] = {buckets.num_buckets(0), buckets.num_buckets(1), buckets.num_buckets(2), buckets.num_buckets(3)};
    const auto file = BlueprintFile::open(testing::scratch("test.blueprint"), game, menu, counts, &error);
    CHECK(file.has_value());
    if (!file) return;
    CHECK(file->num_decisions() == count_tree(game, menu).total_decisions());

    // Walk both trees together and compare every probability.
    int wrong = 0, checked = 0;
    std::vector<Action> actions;
    auto walk = [&](auto&& self, const HandState& state, const Node* node, const BlueprintFile::Decision& decision) -> void {
        menu.actions(state, actions);
        const int n = static_cast<int>(actions.size());
        wrong += decision.num_actions != n || decision.street != state.street();
        for (int bucket = 0; bucket < buckets.num_buckets(state.street()); ++bucket) {
            double expected[16], got[16], sum = 0;
            if (node) policy.strategy(BlueprintTrainer::as_decision(node), bucket, expected);
            else std::fill(expected, expected + n, 1.0 / n);
            file->strategy(decision, bucket, got);
            for (int a = 0; a < n; ++a) {
                wrong += std::fabs(got[a] - expected[a]) > 0.012;
                sum += got[a];
                ++checked;
            }
            wrong += std::fabs(sum - 1) > 1e-9;
        }
        const std::vector<Action> here = actions;
        for (int a = 0; a < n; ++a) {
            HandState next = state;
            next.apply(here[static_cast<size_t>(a)]);
            wrong += next.is_terminal() != (decision.child[a] < 0);
            if (next.is_terminal()) continue;
            self(self, next, node ? BlueprintTrainer::child(BlueprintTrainer::as_decision(node), a) : nullptr,
                 file->decision(decision.child[a]));
        }
    };
    walk(walk, HandState(game), trainer.root(), file->root());
    CHECK(wrong == 0 && checked > 1000);

    // Preloading covers exactly the rounds asked for.
    size_t round_bytes[kNumStreets] = {};
    for (size_t i = 0; i < file->num_decisions(); ++i) {
        const BlueprintFile::Decision& d = file->decision(static_cast<int>(i));
        round_bytes[d.street] += static_cast<size_t>(buckets.num_buckets(d.street)) * d.num_actions;
    }
    CHECK(round_bytes[0] > 0 && round_bytes[1] > 0 && round_bytes[3] > 0);
    CHECK(file->preload(0, true) == round_bytes[0]);
    CHECK(file->preload(1, false) == round_bytes[0] + round_bytes[1]);
    CHECK(file->preload(kNumStreets - 1, true) == round_bytes[0] + round_bytes[1] + round_bytes[2] + round_bytes[3]);
    double after[16];
    file->strategy(file->root(), 0, after);
    double total = 0;
    for (int a = 0; a < file->root().num_actions; ++a) total += after[a];
    CHECK(std::fabs(total - 1) < 1e-9);

    // A file is refused with the wrong menu or bucket counts.
    const BetMenu other = test_menu(kAllIn);
    CHECK(!BlueprintFile::open(testing::scratch("test.blueprint"), game, other, counts, &error));
    const int fewer[kNumStreets] = {counts[0], counts[1] - 1, counts[2], counts[3]};
    CHECK(!BlueprintFile::open(testing::scratch("test.blueprint"), game, menu, fewer, &error));
}

TEST(blueprint_true_average_matches_the_reference_trainer) {
    // The same exactness with the average built as the other players act:
    // regrets identical, and the averages equal up to float rounding.
    const BetMenu menu = test_menu(kSmallMenu);
    const TestBuckets buckets;
    const GameConfig game = small_game(2, 1500);
    MccfrConfig config = busy_schedule();
    config.average_when_others_act = true;
    config.average_max_round = kNumStreets;
    const AbstractHoldem holdem{game, &menu, &buckets};
    MccfrTrainer<AbstractHoldem> reference(holdem, config, 42);
    BlueprintTrainer trainer(game, menu, buckets, config, 42, 1);
    reference.run(500);
    trainer.run(500);
    long compared = 0;
    CHECK(differences(trainer, reference, &compared) == 0);
    CHECK(compared > 500);
    // Averages exist after the first round and sum to something.
    double later_rounds = 0;
    trainer.for_each_decision([&](const DecisionNode* node) {
        if (node->street == 0 || !node->average) return;
        for (int i = 0; i < buckets.num_buckets(node->street) * node->num_actions; ++i) later_rounds += node->average[i].load();
    });
    CHECK(later_rounds > 100);
}
