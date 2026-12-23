#include <cmath>
#include <string>

#include "abstract_holdem.h"
#include "blueprint/blueprint_file.h"
#include "blueprint/trainer.h"
#include "player/player.h"
#include "test.h"

using namespace poker;

namespace {

const char* kMenu = "preflop 1+: 2x 3x 4x allin\nflop 1: 1/3 2/3 1 allin\nflop 2+: 2x 3x 4x allin\n"
                    "turn 1: 1/3 2/3 1 allin\nturn 2+: 2x 3x 4x allin\nriver 1: 1/3 2/3 1 allin\nriver 2+: 2x 3x 4x allin\n";

struct Fixture {
    GameConfig game;
    BetMenu menu = *BetMenu::parse(kMenu, nullptr);
    TestBuckets buckets;
    std::optional<BlueprintFile> file;
    Fixture() {
        game.num_players = 2;
        game.starting_stack = 2000;
        BlueprintTrainer trainer(game, menu, buckets, MccfrConfig::plain(), 1, 2);
        trainer.run(30000);
        std::string error;
        export_blueprint(BlueprintPolicy{&trainer, nullptr}, testing::scratch("player.blueprint"), &error);
        const int counts[kNumStreets] = {buckets.num_buckets(0), buckets.num_buckets(1), buckets.num_buckets(2), buckets.num_buckets(3)};
        if (auto opened = BlueprintFile::open(testing::scratch("player.blueprint"), game, menu, counts, &error)) file.emplace(std::move(*opened));
    }
};

Fixture& fixture() {
    static Fixture f;
    return f;
}

void deal(Rng& rng, Card hole[2][2], Card board[5]) {
    uint64_t used = 0;
    auto draw = [&] {
        for (;;) {
            const auto c = static_cast<Card>(rng.below(kNumCards));
            if (used >> c & 1) continue;
            used |= 1ull << c;
            return c;
        }
    };
    for (int p = 0; p < 2; ++p) hole[p][0] = draw(), hole[p][1] = draw();
    for (int i = 0; i < 5; ++i) board[i] = draw();
}

}  // namespace

TEST(pseudo_harmonic_rounding) {
    // At either end the bet is that size for certain; a bet of sqrt-ish middle is a coin flip.
    CHECK(std::fabs(pseudo_harmonic_down(0.5, 0.5, 1.0) - 1) < 1e-12);
    CHECK(std::fabs(pseudo_harmonic_down(0.5, 1.0, 1.0)) < 1e-12);
    // The published formula: (B - x)(1 + A) / ((B - A)(1 + x)).
    CHECK(std::fabs(pseudo_harmonic_down(0.5, 0.75, 1.0) - 0.25 * 1.5 / (0.5 * 1.75)) < 1e-12);
    CHECK(pseudo_harmonic_down(0, 0.2, 1) > 0.5 && pseudo_harmonic_down(0, 0.8, 1) < 0.5);
}

TEST(player_plays_itself_on_the_menu_without_leaving_the_tree) {
    Fixture& f = fixture();
    CHECK(f.file.has_value());
    const BlueprintPlayer player(f.game, f.menu, f.buckets, *f.file);
    Rng rng(3);
    int off_tree = 0, illegal = 0, hands = 0;
    for (int h = 0; h < 3000; ++h) {
        Card hole[2][2], board[5];
        deal(rng, hole, board);
        auto hand = player.new_hand();
        while (!hand.real().is_terminal()) {
            const Action action = hand.decide(hole[hand.real().player_to_act()], board, rng);
            illegal += !hand.real().is_legal(action);
            hand.observe(action, rng);
            off_tree += !hand.on_tree();
        }
        ++hands;
    }
    CHECK(hands == 3000 && off_tree == 0 && illegal == 0);
}

TEST(player_handles_any_legal_bet_from_an_opponent) {
    Fixture& f = fixture();
    const BlueprintPlayer player(f.game, f.menu, f.buckets, *f.file);
    Rng rng(4);
    int illegal = 0;
    long decisions = 0, on_tree = 0;
    for (int h = 0; h < 5000; ++h) {
        Card hole[2][2], board[5];
        deal(rng, hole, board);
        auto hand = player.new_hand();
        const int bot = h % 2;
        while (!hand.real().is_terminal()) {
            const HandState& state = hand.real();
            Action action;
            if (state.player_to_act() == bot) {
                action = hand.decide(hole[bot], board, rng);
                ++decisions;
                on_tree += hand.on_tree();
            } else {
                // An opponent who bets any legal amount at random.
                const uint32_t kind = rng.below(10);
                const int low = std::min(state.min_raise_to(), state.max_raise_to()), high = state.max_raise_to();
                if (kind < 2 && state.is_legal(Action::fold())) action = Action::fold();
                else if (kind < 6 || high <= state.bet_to() || !state.raise_can_be_called()) action = Action::call();
                else action = Action::raise(low + static_cast<int>(rng.below(static_cast<uint32_t>(high - low + 1))));
            }
            illegal += !state.is_legal(action);
            if (!state.is_legal(action)) break;
            hand.observe(action, rng);
        }
    }
    CHECK(illegal == 0);
    std::printf("    on the tree for %ld of %ld decisions\n", on_tree, decisions);
    // Rounding keeps the player on the tree for nearly every decision.
    CHECK(decisions > 5000 && on_tree > decisions * 0.9);
}

TEST(player_rounds_an_exact_menu_bet_to_itself) {
    Fixture& f = fixture();
    const BlueprintPlayer player(f.game, f.menu, f.buckets, *f.file);
    Rng rng(5);
    for (int trial = 0; trial < 200; ++trial) {
        auto hand = player.new_hand();
        hand.observe(Action::raise(300), rng);  // 3x, on the menu
        CHECK(hand.on_tree());
        hand.observe(Action::raise(900), rng);  // 3x again
        CHECK(hand.on_tree() && hand.real().bet_to() == 900);
    }
}
