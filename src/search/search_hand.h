#pragma once

// One hand in progress, played from a blueprint with search on the later
// betting rounds, for any number of players.
//
// Throughout, it keeps a range for each player: how likely every hand is,
// given how that player has acted so far. An action is weighed by the
// strategy that explains it best: the last solved subgame when the action is
// in it, otherwise the blueprint.
//
// At a decision on a searched round it solves the hand from the start of that
// betting round, with the real pot and stacks and with everything really done
// on the round so far put into the tree, and plays the solution. Solving
// from the start of the round, and not from the current decision, is what
// makes the answer to an opponent's bet a balanced one: the bet is a move
// inside the solved game, not a fixed guess about which hands make it. It
// solves again whenever an opponent does something the last solution did not
// contain.
//
// Which solver (docs/how-it-works.md):
//   - two players left at the start of the turn or the river: the exact one
//     (subgame.h), to the end of the hand;
//   - before the flop, and on the flop with more than two players: the
//     sampled one (multi_subgame.h) with the paper's depth limits, to the end
//     of the round or, on the flop, the second raise if that comes first.
//     Before the flop the subgame starts at the decision in hand;
//   - anything else: the one that carries whole ranges (vector_subgame.h),
//     to the end of the hand.

#include <chrono>
#include <functional>
#include <memory>
#include <vector>

#include "player/player.h"
#include "search/adaptive.h"
#include "search/multi_subgame.h"
#include "search/vector_subgame.h"
#include "search/subgame.h"

namespace poker {

struct SearchSettings {
    int first_street = kNumStreets;      // 1: search from the flop; 2: from the turn; 3: river only; 4: never
    int last_street = kNumStreets - 1;   // rounds after this one are played from the blueprint again (for measuring one round's search)
    const BetMenu* turn_menu = nullptr;  // bet sizes for the exact solver, from the turn
    const BetMenu* river_menu = nullptr;
    double turn_seconds = 4;
    double river_seconds = 1;
    // When above zero, a solve runs exactly this many iterations whatever
    // time it takes. For evaluation on a busy machine: the quality of play
    // then does not depend on how many matches run side by side.
    int turn_iterations = 0;
    int river_iterations = 0;
    int threads = 1;
    // Threads for the sampled solver, when that should differ: its passes
    // are independent, so it can use more cores than the exact solver, which
    // is held back by how fast memory moves. Zero: the same as above.
    int sampled_threads = 0;
    // Threads for the exact solver on the turn (two players); 0: the same as `threads`.
    int turn_threads = 0;

    // With `adaptive`, the times in this struct are the most a search may
    // take, and it stops sooner when its answer has settled (adaptive.h). It
    // never stops before `min_seconds`. A pot of `big_pot_bb` big blinds or
    // more at the start of the round doubles the most it may take, smaller
    // pots in proportion; zero turns that off. Searches given a fixed amount
    // of work (passes, iterations) are not affected.
    bool adaptive = false;
    // With `adaptive` and this above one, the times in this struct are the
    // least a search takes and this many times them the most: an engine set
    // this way never thinks less than it would with fixed times, and thinks
    // longer while its answer is still moving. (At one or below, the older
    // meaning holds: the times are the most, `min_seconds` the least.)
    double adaptive_stretch = 0;
    // With `adaptive` and this above zero: the most any search may take, in
    // seconds, whatever its kind; the times in this struct are then the
    // least. Takes the place of the stretch.
    double adaptive_max_seconds = 0;
    // How the adaptive rule judges "settled" (adaptive.h): this many slices
    // running in which less than `stable_within` of the probability moved,
    // each slice this share of everything before it.
    int stable_checks = 2;
    double adaptive_growth = 0.25;
    // Two players on the river: stop as soon as a best-responding opponent
    // would gain less than this share of the pot on the solution (0: use the
    // rule above instead). The time limits still bound it.
    double exploitable_below = 0;
    // For tools that study how a search converges: when set, a search runs
    // to each of these times in turn (seconds from its start) and reports
    // the strategy for the hand held after each: the one that would be
    // played, and the average.
    std::vector<double> trace_times;
    // `exploitable` is how much a best-responding opponent gains on the
    // whole solution, as a share of the pot, where the solver can say (two
    // players on the river); otherwise -1.
    std::function<void(double seconds, const std::vector<double>& played, const std::vector<double>& average, double exploitable)> trace;
    double min_seconds = 0.5;
    double stable_within = 0.03;
    double big_pot_bb = 40;
    // With a caller's budget: the time bank is used only when the answer was
    // still moving by this much probability at the usual limit, or the pot
    // is big and it had not settled.
    double bank_if_moving = 0.10;
    // Kept back from a caller's limits for everything that is not solving.
    double budget_margin = 0.15;

    // Everything the exact solver does not take. Without a menu none of it is
    // searched, and only hands with two players are searched at all.
    const BetMenu* multi_menu = nullptr;
    const BetMenu* many_menu = nullptr;  // with more than two players in; the menu above when not given
    // From the turn on, subgames with more than two players carry whole
    // ranges (vector_subgame.h). Set false to deal sampled hands there too.
    bool whole_ranges = true;
    double vector_seconds = 5;
    int64_t vector_passes = 0;           // above zero: exactly this many passes
    // Card buckets for the later rounds of a subgame, made for its own board
    // (subgame_buckets.h). The paper uses 500. Zero: the blueprint's buckets.
    int own_buckets = 0;
    // On the flop with more than two players the paper stops at a depth
    // limit, which only the sampled solver can do. Set false to solve those
    // to the end as well.
    bool flop_depth_limit = true;
    // The sampled solver (multi_subgame.h).
    double multi_seconds = 5;
    int64_t multi_passes = 0;            // above zero: exactly this many passes
    // Before the flop the blueprint is played, unless a raise is further than
    // one big blind from every size the blueprint knows and at most four
    // players are left (the paper's rule).
    bool search_preflop = false;
    // The paper searches before the flop only with at most four players
    // left, for the size of the subgame. Ours stays small with any number
    // (lines not taken are valued by the blueprint), so the default is no
    // limit.
    int preflop_max_players = kMaxSeats;
    // A search before the flop values every line that was not taken by
    // playing hands out with the blueprint, which reads all of its rounds.
    // When those reads wait on the disk (the first minutes after the engine
    // machine starts) a search gets a few hundred passes where it gets
    // millions, and what it has then is noise. Under this many passes the
    // search is not played: the blueprint answers the rest of the round, as
    // it does when nothing is searched. With it, the search's time is also
    // counted by the clock, so that it ends near its limit. Zero: whatever a
    // search has is played.
    int64_t preflop_min_passes = 0;
    // The same rule on the later rounds, for an engine that does not search
    // them all: search a round once somebody makes a bet on it the blueprint
    // has no size near (further than a quarter of the pot from every size on
    // its menu, or an all-in where its menu has none). Without this such a
    // bet is rounded to a size the blueprint knows and answered as that.
    bool search_off_tree = false;
    // How far off the menu a bet must be to bring a search on. Zero: the
    // rule above (one big blind before the flop, a quarter of the pot
    // after). Above zero: only a bet more than this many times the largest
    // size the blueprint knows there, or less than the smallest divided by
    // this, or an all-in where its menu has none; sizes in between are left
    // to the blueprint's rounding, which is what rounding is for.
    double off_tree_ratio = 0;
    // With the ratio rule: an all-in is also off the menu when it is that
    // many times smaller or larger, as a share of the pot, than the all-in
    // the blueprint knows there. Equal stacks never differ; a short stack
    // moving in for a fraction of the pot among deep ones does, and without
    // this is answered as if it had bet a full stack.
    bool off_tree_all_in = false;
    // How the other players' ranges are carried through a searched round.
    // The paper weighs their actions by the search's own average strategy.
    // Set true to weigh them by the blueprint instead wherever the blueprint
    // can place the action: right when the others play like the blueprint,
    // which a table of these engines does and people do not.
    bool blueprint_opponent_ranges = false;
    // The paper plays the last pass's strategy, not the average.
    bool play_final = true;
    // In the exact solver two players left use it from the turn. Set false
    // to send every searched spot to the sampled solver.
    bool exact_two_players = true;
    // How often every hand is assumed to take an
    // action on the path (Subgame::kTremble when negative).
    double tremble = -1;
};

// What the caller allows for one decision (seconds; see DecisionRequest).
struct ThinkBudget {
    double least = 0, usual = 0, bank = 0;
    std::chrono::steady_clock::time_point started{};  // when the decision reached the engine
    bool given() const { return usual > 0; }
};

// What a decision took.
struct ThinkReport {
    bool searched = false;
    bool settled = false;    // the search stopped because its answer had stopped moving
    bool used_bank = false;  // it went past the usual limit
    double seconds = 0;      // solving
};

class SearchHand {
public:
    SearchHand(const BlueprintPlayer& player, const Bucketer& buckets, const BlueprintFile& blueprint,
               const SearchSettings& settings, const std::vector<int>& stacks);

    const HandState& real() const { return hand_.real(); }
    bool on_tree() const { return hand_.on_tree(); }
    const PolicyTrace& last_policy() const { return last_policy_; }
    // How likely each hand is for a player right now. All ones when the
    // settings never search: ranges are then not kept.
    Range range(int position) const;
    // Keeps the ranges even though the settings never search, for a tool
    // that wants them. Call before the first action of the hand.
    void keep_ranges() { ranges_wanted_ = true; }
    // How many subgames this hand has solved, and the iterations of the last.
    int solves() const { return solves_; }
    int last_iterations() const { return solve_ ? solve_->iterations() : multi_ ? static_cast<int>(multi_->passes()) : 0; }
    // Seconds spent solving, in all.
    double solve_seconds() const { return solve_seconds_; }
    // How many adaptive searches stopped because their answer had settled, and how many ran out of time.
    int settled() const { return settled_; }
    int timed_out() const { return timed_out_; }
    // How many searches before the flop were not played for want of passes (settings: preflop_min_passes).
    int starved() const { return starved_searches_; }

    // The sampled solution behind the last searched decision and where the
    // hand stands in it, for tools that measure the solver. Null when the
    // decision was not searched that way.
    const SearchSolution* sampled_solution() const { return multi_.get(); }
    // The actions at the last searched decision, in the order its strategies list them.
    std::vector<Action> solution_actions() const {
        if (node_ < 0) return {};
        return solve_ ? solve_->actions(node_) : multi_ ? multi_->actions(node_) : std::vector<Action>();
    }
    int solution_node() const { return node_; }

    // Records an action taken at the table. `board` holds the board cards
    // dealt so far.
    void observe(Action action, const Card* board, Rng& rng);

    // The action for the seat about to act, holding `hole`.
    Action decide(const Card* hole, const Card* board, Rng& rng);

    // A caller's own limits for the next decide(). The search runs at least
    // as long as the engine's own setting for that kind of decision (or
    // `usual`, if that is shorter) and at least `least`; then for as long as
    // its answer is still moving, up to `usual`; and beyond that, up to
    // `bank`, only when the answer is still moving a great deal or the pot
    // is large. So limits can buy more thought than the engine's settings
    // and never less. Time already gone since `started` comes off them.
    void set_budget(const ThinkBudget& budget) { budget_ = budget; }
    const ThinkReport& last_think() const { return last_think_; }

    // The same decision for every hand at once: the actions on offer and
    // probability[hand * actions.size() + action]. False where the blueprint
    // has nothing to say (off its tree on a round that is not searched).
    bool strategy(const Card* board, std::vector<Action>& actions, std::vector<float>& probability);

private:
    bool keeps_ranges() const { return ranges_wanted_ || settings_.first_street < kNumStreets || settings_.search_preflop || settings_.search_off_tree; }
    bool searching() const;
    bool exact() const;
    void ensure_solved(const Card* board, const Card* hole);
    bool drop_starved_search();
    void weigh_path(std::vector<Range>& out) const;

    const BlueprintPlayer* player_;
    const Bucketer& buckets_;
    const BlueprintFile& blueprint_;
    SearchSettings settings_;
    BlueprintPlayer::Hand hand_;
    BlueprintPlayer::Hand round_start_hand_;  // the same, as it stood when the current betting round began
    HandState street_start_;                  // the real hand at that moment
    std::vector<Action> path_;                // what has been done on the round so far
    bool ranges_wanted_ = false;
    std::vector<Range> range_;                // per seat. As of the start of a searched round; running on a blueprint round
    std::vector<Range> round_start_range_;
    std::vector<Range> blueprint_round_;      // on a searched round: the ranges as the blueprint would carry them
    std::vector<uint8_t> blueprint_explains_; // per seat: the blueprint has placed every action of its on this round
    int searcher_ = -1;                       // the seat this hand last searched for
    std::shared_ptr<Subgame> solve_;          // shared so that a copy of the hand can keep using it
    std::shared_ptr<SearchSolution> multi_;
    std::shared_ptr<SubgameBuckets> round_buckets_;  // made once per betting round, kept across re-solves
    int node_ = -1;                           // where the hand stands in the solution, or -1
    size_t root_depth_ = 0;                   // how many of the round's actions came before the solution's first
    std::vector<Range> root_range_;           // the ranges the solution started from
    std::vector<MultiSubgame::Frozen> frozen_;  // what the searching seat has played on this round
    bool off_tree_raise_ = false;             // on this round: a raise the blueprint has no size near
    bool starved_ = false;                    // on this round: a search before the flop got too few passes to be played
    int starved_searches_ = 0;
    // Runs a search that is budgeted by time: for `seconds`, or adaptively up to it.
    void think(double seconds, int pair, int64_t min_passes);
    int solves_ = 0;
    double solve_seconds_ = 0;
    int settled_ = 0, timed_out_ = 0;
    ThinkBudget budget_;
    ThinkReport last_think_;
    PolicyTrace last_policy_;
};

}  // namespace poker
