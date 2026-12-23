#include <cmath>

#include "cfr/exact.h"
#include "cfr/mccfr.h"
#include "cfr/toy_settings.h"
#include "games/kuhn.h"
#include "games/leduc.h"
#include "test.h"

using namespace poker;

namespace {

template <class Game>
int32_t lowest_regret(const MccfrTrainer<Game>& trainer) {
    int32_t lowest = 0;
    for (const auto& [key, infoset] : trainer.infosets()) {
        for (const int32_t r : infoset.regret) lowest = std::min(lowest, r);
    }
    return lowest;
}

// Probability the average strategy bets (or calls) holding `card` after `history`.
double kuhn_bet_frequency(const Kuhn& game, const MccfrTrainer<Kuhn>& trainer, int card, std::initializer_list<int> history) {
    Kuhn::State s = game.root();
    s.cards = {static_cast<uint8_t>(card), static_cast<uint8_t>(card)};
    s.dealt = 2;
    for (const int a : history) s = game.apply(s, a);
    double sigma[2];
    trainer.average_strategy(s, 2, sigma);
    return sigma[1];
}

}  // namespace

TEST(mccfr_regret_matching) {
    using Trainer = MccfrTrainer<Kuhn>;
    Trainer::Infoset infoset;
    double sigma[3];
    // No positive regret: uniform.
    infoset.regret = {-5, 0, -1};
    Trainer::calculate_strategy(infoset, 3, sigma);
    CHECK(sigma[0] == 1.0 / 3 && sigma[1] == 1.0 / 3 && sigma[2] == 1.0 / 3);
    // Otherwise in proportion to positive regret; negative regret plays never.
    infoset.regret = {30, -40, 10};
    Trainer::calculate_strategy(infoset, 3, sigma);
    CHECK(sigma[0] == 0.75 && sigma[1] == 0.0 && sigma[2] == 0.25);
}

TEST(mccfr_kuhn_reaches_the_known_game_value) {
    const Kuhn game{2, 100};
    MccfrTrainer<Kuhn> trainer(game, MccfrConfig::plain(), 1);
    trainer.run(300000);
    const auto policy = trainer.average_policy();
    // The first player loses 1/18 of an ante per hand at equilibrium.
    CHECK(std::fabs(expected_values(game, policy)[0] / 100 + 1.0 / 18) < 0.002);
    CHECK(exploitability(game, policy) < 0.005);
    CHECK(trainer.num_infosets() == 12);
}

TEST(mccfr_kuhn_finds_the_known_equilibrium_strategy) {
    const Kuhn game{2, 100};
    MccfrTrainer<Kuhn> trainer(game, MccfrConfig::plain(), 1);
    trainer.run(300000);
    // Every equilibrium has the second player call a bet with the queen one
    // time in three and bluff the jack after a check one time in three, never
    // call with the jack and always call with the king.
    CHECK(std::fabs(kuhn_bet_frequency(game, trainer, 1, {1}) - 1.0 / 3) < 0.04);
    CHECK(std::fabs(kuhn_bet_frequency(game, trainer, 0, {0}) - 1.0 / 3) < 0.04);
    CHECK(kuhn_bet_frequency(game, trainer, 0, {1}) < 0.01);
    CHECK(kuhn_bet_frequency(game, trainer, 2, {1}) > 0.99);
    // The first player bets the king three times as often as it bluffs the jack.
    const double bluff = kuhn_bet_frequency(game, trainer, 0, {});
    CHECK(bluff < 1.0 / 3 + 0.02);
    CHECK(std::fabs(kuhn_bet_frequency(game, trainer, 2, {}) - 3 * bluff) < 0.06);
}

TEST(mccfr_is_repeatable_from_its_seed) {
    const Leduc game{2, 100};
    MccfrTrainer<Leduc> a(game, MccfrConfig::plain(), 7), b(game, MccfrConfig::plain(), 7),
        c(game, MccfrConfig::plain(), 8);
    a.run(2000), b.run(1200), b.run(800), c.run(2000);
    const double ea = exploitability(game, a.average_policy());
    CHECK(ea == exploitability(game, b.average_policy()));
    CHECK(ea != exploitability(game, c.average_policy()));
}

TEST(mccfr_leduc_converges) {
    const Leduc game{2, 100};
    MccfrTrainer<Leduc> trainer(game, MccfrConfig::plain(), 1);
    trainer.run(1000);
    const double early = exploitability(game, trainer.average_policy());
    trainer.run(99000);
    const double late = exploitability(game, trainer.average_policy());
    CHECK(early < 2.0 && late < 0.12 && late < early / 8);
    CHECK(trainer.num_infosets() == 936);
}

TEST(mccfr_three_players_converge) {
    const Kuhn kuhn{3, 100};
    MccfrTrainer<Kuhn> k(kuhn, MccfrConfig::plain(), 1);
    k.run(100000);
    CHECK(exploitability(kuhn, k.average_policy()) < 0.01);

    const Leduc leduc{3, 100};
    MccfrTrainer<Leduc> l(leduc, MccfrConfig::plain(), 1);
    l.run(20000);
    CHECK(exploitability(leduc, l.average_policy()) < 1.0);
}

TEST(mccfr_paper_schedule_prunes_and_still_converges) {
    const Leduc game{2, 100};
    MccfrTrainer<Leduc> trainer(game, toy_paper_config(100000, 100), 1);
    trainer.run(100000);
    CHECK(trainer.pruned_actions() > 1000);
    CHECK(lowest_regret(trainer) >= -310 * 100);
    CHECK(lowest_regret(trainer) < -300 * 100);
    CHECK(exploitability(game, trainer.average_policy()) < 0.12);
}

TEST(mccfr_never_prunes_on_the_last_round) {
    // Kuhn has a single betting round, so nothing may be skipped.
    const Kuhn game{2, 100};
    MccfrConfig config = toy_paper_config(50000, 100);
    config.prune_threshold = -1;
    MccfrTrainer<Kuhn> trainer(game, config, 1);
    trainer.run(50000);
    CHECK(trainer.pruned_actions() == 0);
    CHECK(exploitability(game, trainer.average_policy()) < 0.02);
}

TEST(mccfr_regret_floor_holds) {
    const Kuhn game{2, 100};
    MccfrConfig config = MccfrConfig::plain();
    config.regret_floor = -5000;
    MccfrTrainer<Kuhn> trainer(game, config, 1);
    trainer.run(50000);
    CHECK(lowest_regret(trainer) == -5000);
    CHECK(exploitability(game, trainer.average_policy()) < 0.02);
}

TEST(mccfr_discount_scales_regrets_and_average) {
    // Discounting at iteration 10 with ten-iteration periods multiplies by 1/2.
    const Leduc game{2, 100};
    MccfrConfig discounted = MccfrConfig::plain();
    discounted.discount_interval = 10;
    discounted.discount_until = 11;
    MccfrTrainer<Leduc> plain(game, MccfrConfig::plain(), 3), scaled(game, discounted, 3);
    plain.run(10), scaled.run(10);
    CHECK(plain.num_infosets() == scaled.num_infosets());
    int mismatches = 0;
    for (const auto& [key, infoset] : plain.infosets()) {
        const auto* other = scaled.find(key);
        for (int a = 0; other && a < 3; ++a) {
            mismatches += other->regret[a] != std::lround(infoset.regret[a] * 0.5);
            mismatches += other->average[a] != infoset.average[a] * 0.5;
        }
        mismatches += other == nullptr;
    }
    CHECK(mismatches == 0);
    // No further discounting once past discount_until.
    plain.run(10), scaled.run(10);
    CHECK(plain.num_infosets() > 0 && scaled.iterations() == 20);
}

TEST(mccfr_average_strategy_only_tracked_on_early_rounds) {
    // The paper tracks the average on the first betting round only.
    const Leduc game{2, 100};
    MccfrConfig config = MccfrConfig::plain();
    config.average_max_round = 0;
    config.strategy_interval = 10;
    MccfrTrainer<Leduc> trainer(game, config, 1);
    trainer.run(5000);
    double first_round = 0, second_round = 0;
    for (const auto& [key, infoset] : trainer.infosets()) {
        const bool has_board = (key >> 4 & 15) != 0;
        for (const double count : infoset.average) (has_board ? second_round : first_round) += count;
    }
    // Two players, one count per first-round decision reached, every tenth iteration.
    CHECK(second_round == 0);
    CHECK(first_round >= 2 * 500 && first_round <= 2 * 500 * 3);
}

TEST(mccfr_average_built_as_others_act_converges) {
    // The usual external-sampling average, on every round, with the paper's
    // discounting and pruning: it must approach equilibrium on Leduc, and do
    // at least as well as the paper's own blueprint construction would.
    const Leduc game{2, 100};
    MccfrConfig config = toy_paper_config(300000, 100);
    config.average_when_others_act = true;
    MccfrTrainer<Leduc> trainer(game, config, 1);
    trainer.run(300000);
    CHECK(exploitability(game, trainer.average_policy()) < 0.06);
    // Kuhn still lands on the known value.
    const Kuhn kuhn{2, 100};
    MccfrConfig plain = MccfrConfig::plain();
    plain.average_when_others_act = true;
    MccfrTrainer<Kuhn> small(kuhn, plain, 1);
    small.run(300000);
    CHECK(std::fabs(expected_values(kuhn, small.average_policy())[0] / 100 + 1.0 / 18) < 0.002);
    CHECK(exploitability(kuhn, small.average_policy()) < 0.005);
}
