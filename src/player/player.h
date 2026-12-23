#pragma once

// Plays real hands from a trained strategy file.
//
// The strategy only knows the bet sizes on its menu. Real opponents bet any
// amount, so the player keeps two views of a hand: the real one, and the
// nearest hand the strategy does know (the "abstract" hand). An opponent's
// off-menu bet is rounded to one of the two menu sizes around it with the
// pseudo-harmonic rule (Ganzfried & Sandholm 2013; docs/settings.md).
// The player's own bets are always sizes the menu offers at the real pot.

#include <optional>
#include <vector>

#include "abstraction/bet_menu.h"
#include "abstraction/bucketer.h"
#include "blueprint/blueprint_file.h"
#include "core/rng.h"
#include "player/policy_trace.h"

namespace poker {

// Probability of rounding a bet of size x down to a when it lies between
// menu sizes a < b, all as fractions of the pot.
double pseudo_harmonic_down(double a, double x, double b);

class BlueprintPlayer {
public:
    // The menu, buckets and blueprint must outlive the player. `game` is the
    // game the strategy was trained on; `table` is the game actually being
    // played, which may have different stacks or fewer players. Missing seats
    // fold only in the abstract hand. Heads-up maps button to button; the
    // trained tree's dead small blind is an approximation, never real money.
    // The further the two games are apart, the more the rounding costs.
    BlueprintPlayer(const GameConfig& game, const GameConfig& table, const BetMenu& menu, const Bucketer& buckets,
                    const BlueprintFile& blueprint)
        : game_(game), table_(table), menu_(menu), buckets_(buckets), blueprint_(blueprint) {}
    BlueprintPlayer(const GameConfig& game, const BetMenu& menu, const Bucketer& buckets, const BlueprintFile& blueprint)
        : BlueprintPlayer(game, game, menu, buckets, blueprint) {}

    class Hand {
    public:
        explicit Hand(const BlueprintPlayer& player);
        // A hand at a table where each seat has its own stack.
        Hand(const BlueprintPlayer& player, const std::vector<int>& stacks);

        const HandState& real() const { return real_; }
        const PolicyTrace& last_policy() const { return last_policy_.get(); }
        // False once the real hand has gone somewhere the strategy has no
        // counterpart for; the player then checks or folds, and calls only
        // when the price is small.
        bool on_tree() const { return decision_ >= 0 || (abstract_.is_terminal() && real_.is_terminal()); }

        // The action for the seat about to act, holding `hole`, with the
        // board cards dealt so far. Always legal in the real hand. Does not
        // apply it: pass it to observe() like any other action.
        Action decide(const Card* hole, const Card* board, Rng& rng);

        // Records an action taken at the table (by anyone, in order). It must
        // be legal in the real hand. Returns the action of the strategy's own
        // menu that it was taken to be, or -1 when the hand is off the tree.
        int observe(Action action, Rng& rng);

        // The same, with an off-menu bet always rounded to the menu size the
        // pseudo-harmonic rule favours, never at random. Search uses this to
        // place a point of its own tree in the strategy file (the paper maps
        // leaves this way; docs/settings.md).
        int observe_nearest(Action action);

        // The hand as the strategy sees it: its own stacks and menu sizes.
        const HandState& abstract() const { return abstract_; }
        // Real ledgers retain actual seats. Only the strategy's tree is padded.
        int abstract_seat(int real_seat) const { return real_to_abstract_[static_cast<size_t>(real_seat)]; }
        int real_seat(int abstract_seat) const { return abstract_to_real_[static_cast<size_t>(abstract_seat)]; }

        // Where the hand stands in the strategy file before the next action:
        // an index for BlueprintFile::decision, or -1 when off the tree.
        int decision() const { return decision_; }
        // The strategy's own menu at that point, in the order its probabilities are stored.
        void abstract_actions(std::vector<Action>& out) const { player_->menu_.actions(abstract_, out); }

    private:
        // `u` in [0, 1) decides between the two menu sizes around an off-menu bet.
        int translate(Action action, double u) const;
        int observe_as(Action action, int abstract_action);
        void initialize_projection();
        void fold_absent_seats();
        void check_alignment();

        const BlueprintPlayer* player_;
        HandState real_, abstract_;
        std::vector<int> real_to_abstract_, abstract_to_real_;
        PolicyCapture last_policy_;
        int decision_ = 0;            // index in the blueprint, or -1 when off the tree
        std::optional<std::pair<Action, int>> pending_;  // the last decide(): real action and its abstract action
    };

    const GameConfig& game() const { return game_; }
    const BetMenu& menu() const { return menu_; }
    const Bucketer& buckets() const { return buckets_; }
    const BlueprintFile& blueprint() const { return blueprint_; }

    Hand new_hand() const { return Hand(*this); }
    Hand new_hand(const std::vector<int>& stacks) const { return Hand(*this, stacks); }

private:
    GameConfig game_, table_;
    const BetMenu& menu_;
    const Bucketer& buckets_;
    const BlueprintFile& blueprint_;
};

}  // namespace poker
