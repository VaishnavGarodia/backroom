#pragma once

// The players that can sit at a table.
//
// A player is described by a name. Built-in names need no engine:
//
//   call     always checks or calls
//   fold     checks when free, otherwise folds
//   random   folds, calls or raises a random legal amount
//   rules    a simple tight player: raises good hands, folds bad ones
//
// Any other name is read from players/<name>.txt, which says which engine
// answers which hands. Routing belongs to the player, so two players can use
// the same engines in different ways:
//
//   engine six-100bb           always this engine
//
//   route 6 six-100bb          this engine when six players are dealt in
//   route 3-5 four-100bb       this one for three to five
//
//   route 5 five-50bb stack -70       and by stack depth, in big blinds: under 70,
//   route 5 five-100bb stack 70-      70 and over (LOW-HIGH takes LOW, stops short of HIGH)
//
//   without_folded 6 stack 173-       six dealt in and this deep: once a seat has folded
//                                     with no chips in, the hand is played as five-handed
//
// A hand in which a seat other than the blinds folds before the flop without
// having put a chip in is, from there on, the same hand with that seat never
// dealt in: the same players in the same order, the same blinds and pot. So
// where there is no engine trained for this many players at this depth, the
// routes are asked about that smaller hand instead (the first such seat is
// left out; later folds stay in the history). A seat that put chips in and
// then folded, or a blind that folded, left money in the pot, and the hand
// is not reduced for it.
//
// The depth is what the seat can win or lose in the hand: its own stack at
// the start of the hand, or the largest other stack if that is smaller.
// Routes are tried in the order written and the first that fits answers.
// With `folded_fallback yes`, an exact-count engine is preferred; otherwise
// the nearest larger configured engine handles absent seats as folded in its
// abstraction. Stack bands still apply, ties keep configuration order.
//
//   fallback fold              what to do when no engine fits: call, fold or rules
//                              (or the name of another player file)

#include <memory>
#include <string>
#include <vector>

#include "agents/engine.h"
#include "core/rng.h"
#include "table/seat_player.h"

namespace poker {

std::unique_ptr<SeatPlayer> make_simple_player(const std::string& kind, uint64_t seed);

class RoutingPlayer : public SeatPlayer {
public:
    struct Route {
        int min_players = 0, max_players = 0;
        double min_stack = 0, max_stack = kAnyStack;  // in big blinds: at least min, less than max
        Engine* engine = nullptr;
        bool fits_depth(double depth) const { return depth >= min_stack && depth < max_stack; }
        bool fits(int players, double depth) const {
            return players >= min_players && players <= max_players && depth >= min_stack && depth < max_stack;
        }
    };
    static constexpr double kAnyStack = 1e18;
    // `without_folded`: a table size and depth at which the hand is played with a folded seat left out.
    struct Reduction {
        int players = 0;
        double min_stack = 0, max_stack = kAnyStack;
    };

    // What the seat can win or lose in this hand, in big blinds.
    static double stack_depth(const DecisionRequest& request);
    // Candidate eligibility, exposed independently of loading large models.
    static bool eligible(const Route& route, int trained_players, int actual_players, double depth, bool folded_fallback);
    // The same hand with the first seat left out that folded before the flop
    // with no chips in (never a blind). False when no seat has, or when two
    // players would be left: heads-up the small blind is the button, a
    // different game.
    static bool without_folded_seat(const DecisionRequest& request, DecisionRequest& reduced);
    // A zero denotes an ineligible route; equal counts retain written order.
    static int preferred_route(const std::vector<int>& eligible_counts, bool folded_fallback);

    RoutingPlayer(std::string name, std::vector<Route> routes, std::unique_ptr<SeatPlayer> fallback, bool folded_fallback = false,
                  std::vector<Reduction> reductions = {})
        : name_(std::move(name)), routes_(std::move(routes)), fallback_(std::move(fallback)), folded_fallback_(folded_fallback),
          reductions_(std::move(reductions)) {}

    std::string name() const override { return name_; }
    Action decide(const DecisionRequest& request) override;
    std::string last_engine() const override { return last_engine_; }
    long fallback_decisions() const { return fallback_decisions_; }
    int last_trained_players() const { return last_trained_players_; }
    int last_actual_players() const { return last_actual_players_; }
    bool last_on_tree() const { return last_on_tree_; }
    const ThinkReport& last_think() const { return last_think_; }
    const PolicyTrace& last_policy() const override { return last_policy_; }

private:
    std::string name_;
    std::vector<Route> routes_;
    std::unique_ptr<SeatPlayer> fallback_;
    std::string last_engine_;
    long fallback_decisions_ = 0;
    bool folded_fallback_ = false;
    std::vector<Reduction> reductions_;
    int last_trained_players_ = 0, last_actual_players_ = 0;
    bool last_on_tree_ = false;
    ThinkReport last_think_;
    PolicyTrace last_policy_;
};

// A built-in player, or one described in `players_directory`/<name>.txt.
std::unique_ptr<SeatPlayer> make_player(const std::string& name, EngineStore& engines, const std::string& players_directory,
                                        uint64_t seed, std::string* error);

}  // namespace poker
