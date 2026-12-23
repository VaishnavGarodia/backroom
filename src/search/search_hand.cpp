#include "search/search_hand.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>

#include "cfr/regret_matching.h"

namespace poker {

namespace {

constexpr int kBoardCards[kNumStreets] = {0, 3, 4, 5};

// Scales a range so its largest entry is 1. All-zero stays all-zero.
void normalize(Range& range) {
    const float top = *std::max_element(range.begin(), range.end());
    if (top <= 0) return;
    for (float& r : range) r /= top;
}

}  // namespace

SearchHand::SearchHand(const BlueprintPlayer& player, const Bucketer& buckets, const BlueprintFile& blueprint,
                       const SearchSettings& settings, const std::vector<int>& stacks)
    : player_(&player), buckets_(buckets), blueprint_(blueprint), settings_(settings), hand_(player.new_hand(stacks)), round_start_hand_(hand_),
      street_start_(hand_.real()) {
    range_.resize(static_cast<size_t>(hand_.real().num_players()));
    for (Range& range : range_) range.fill(1.0f);
    round_start_range_ = range_;
    blueprint_round_ = range_;
    blueprint_explains_.assign(range_.size(), 1);
}

// Two players left at the start of the turn or river: small enough to solve
// exactly, every hand against every hand, to the end.
bool SearchHand::exact() const {
    return settings_.exact_two_players && settings_.turn_menu && settings_.river_menu && street_start_.street() >= 2 &&
           street_start_.players_in_hand() == 2;
}

bool SearchHand::searching() const {
    const HandState& state = hand_.real();
    if (starved_ && state.street() == 0) return false;
    if (state.street() > settings_.last_street) return false;
    if (state.street() >= settings_.first_street) return exact() || settings_.multi_menu != nullptr;
    // A round that is not searched as a matter of course is searched once
    // somebody bets a size on it that the blueprint has nothing near.
    if (!off_tree_raise_) return false;
    if (state.street() == 0) return settings_.search_preflop && settings_.multi_menu && state.players_in_hand() <= settings_.preflop_max_players;
    return settings_.search_off_tree && (exact() || settings_.multi_menu != nullptr);
}

// Multiplies each player's range by the solved probability of what that
// player really did on this betting round, as far as the solution covers it.
void SearchHand::weigh_path(std::vector<Range>& out) const {
    out = round_start_range_;
    if (!solve_ && !multi_) return;
    out = root_range_;
    int node = 0;
    std::vector<float> sigma;
    for (size_t step = root_depth_; step < path_.size(); ++step) {
        const Action action = path_[step];
        if (node < 0) break;
        const int a = solve_ ? solve_->action_index(node, action) : multi_->action_index(node, action);
        if (a < 0) break;
        size_t n;
        int seat;
        if (solve_) {
            solve_->strategy(node, sigma);
            n = solve_->actions(node).size();
            seat = solve_->seat(solve_->player(node));
            node = solve_->child_decision(node, a);
        } else {
            multi_->average_strategy(node, sigma);
            n = multi_->actions(node).size();
            seat = multi_->player(node);
            node = multi_->child_decision(node, a);
        }
        Range& range = out[static_cast<size_t>(seat)];
        for (int h = 0; h < kNumHoleCardPairs; ++h) range[static_cast<size_t>(h)] *= sigma[static_cast<size_t>(h) * n + static_cast<size_t>(a)];
    }
    for (Range& range : out) normalize(range);
}

Range SearchHand::range(int position) const {
    std::vector<Range> now;
    if ((hand_.real().street() >= settings_.first_street && hand_.real().street() <= settings_.last_street) || multi_) weigh_path(now);
    else now = range_;
    return now[static_cast<size_t>(position)];
}

void SearchHand::observe(Action action, const Card* board, Rng& rng) {
    const HandState& state = hand_.real();
    const int position = state.player_to_act();
    const int street = state.street();
    const bool search_round = street >= settings_.first_street && street <= settings_.last_street;

    // Note a raise the blueprint has no size near. A size is measured as a
    // share of the pot after calling, in the real hand and in the blueprint's
    // own. An all-in and a bet that leaves chips behind are never the same
    // size, whatever the amounts: the blueprint player does not round one to
    // the other either. Before the flop the paper's line is one big blind;
    // later it is a quarter of the pot, and at least a big blind.
    if (action.type == ActionType::Raise && hand_.decision() >= 0 && (street == 0 ? settings_.search_preflop : settings_.search_off_tree)) {
        std::vector<Action> known;
        hand_.abstract_actions(known);
        const HandState& theirs = hand_.abstract();
        const auto share = [](const HandState& h, int to) { return static_cast<double>(to - h.bet_to()) / (h.pot() + h.call_amount()); };
        const bool all_in = action.raise_to >= state.max_raise_to();
        const double size = share(state, action.raise_to);
        double nearest = -1, smallest = -1, largest = -1;
        bool same_all_in = false;
        for (const Action a : known) {
            if (a.type != ActionType::Raise) continue;
            const bool known_all_in = a.raise_to >= theirs.max_raise_to();
            if (all_in && known_all_in) same_all_in = true;
            if (all_in != known_all_in) continue;
            const double known_size = share(theirs, a.raise_to);
            const double gap = std::fabs(known_size - size);
            if (nearest < 0 || gap < nearest) nearest = gap;
            if (smallest < 0 || known_size < smallest) smallest = known_size;
            largest = std::max(largest, known_size);
        }
        if (same_all_in && settings_.off_tree_all_in && settings_.off_tree_ratio > 0) {
            // Both are all-ins, but with uneven stacks the real one can be a
            // small bet where the blueprint's is every chip of an equal
            // stack. Far enough apart, they are not the same bet.
            if (size > settings_.off_tree_ratio * largest || size * settings_.off_tree_ratio < smallest) off_tree_raise_ = true;
        } else if (!same_all_in && settings_.off_tree_ratio > 0) {
            if (nearest < 0 || size > settings_.off_tree_ratio * largest || size * settings_.off_tree_ratio < smallest) off_tree_raise_ = true;
        } else if (!same_all_in) {
            const double pot = state.pot() + state.call_amount();
            const double big_blind = player_->game().big_blind;
            const double allowed = street == 0 ? big_blind : std::max(big_blind, 0.25 * pot);
            if (nearest < 0 || nearest * pot > allowed) off_tree_raise_ = true;
        }
    }

    // Follow the action in the solution, if there is one and it has it.
    if ((solve_ || multi_) && node_ >= 0) {
        const int a = solve_ ? solve_->action_index(node_, action) : multi_->action_index(node_, action);
        node_ = a < 0 ? -1 : solve_ ? solve_->child_decision(node_, a) : multi_->child_decision(node_, a);
    }
    path_.push_back(action);

    const int decision = hand_.decision();
    const int abstract_action = hand_.observe(action, rng);
    const bool shadow = search_round && settings_.blueprint_opponent_ranges;
    if (shadow && !(decision >= 0 && abstract_action >= 0)) blueprint_explains_[static_cast<size_t>(position)] = 0;
    if (keeps_ranges() && (!search_round || shadow) && decision >= 0 && abstract_action >= 0) {
        // A blueprint round: the action is explained by the blueprint, hand by hand.
        // (On a searched round this is kept to one side; see the settings.)
        Range& range = search_round ? blueprint_round_[static_cast<size_t>(position)] : range_[static_cast<size_t>(position)];
        const BlueprintFile::Decision& at = blueprint_.decision(decision);
        const auto& pairs = hole_pairs();
        uint64_t used = 0;
        for (int i = 0; i < kBoardCards[street]; ++i) used |= 1ull << board[i];
        double sigma[16];
        for (int h = 0; h < kNumHoleCardPairs; ++h) {
            const auto& pair = pairs[static_cast<size_t>(h)];
            if ((used >> pair[0] & 1) || (used >> pair[1] & 1)) {
                range[static_cast<size_t>(h)] = 0;
                continue;
            }
            blueprint_.strategy(at, buckets_.bucket(street, pair.data(), board), sigma);
            range[static_cast<size_t>(h)] *= static_cast<float>(sigma[abstract_action]);
        }
        normalize(range);
    }

    // A new betting round: carry the ranges forward through what was done on
    // the round just finished, and start afresh.
    if (hand_.real().is_terminal() || hand_.real().street() != street) {
        if (search_round || multi_ || solve_) {
            std::vector<Range> carried;
            weigh_path(carried);
            if (shadow) {
                for (size_t seat = 0; seat < carried.size(); ++seat) {
                    if (static_cast<int>(seat) != searcher_ && blueprint_explains_[seat]) carried[seat] = blueprint_round_[seat];
                }
            }
            range_ = carried;
        }
        round_start_range_ = range_;
        blueprint_round_ = range_;
        blueprint_explains_.assign(range_.size(), 1);
        path_.clear();
        solve_.reset();
        multi_.reset();
        round_buckets_.reset();
        root_depth_ = 0;
        off_tree_raise_ = false;
        starved_ = false;
        frozen_.clear();
        node_ = -1;
        street_start_ = hand_.real();
        round_start_hand_ = hand_;
    }
}

// A time-budgeted search, with whichever solver was just built.
void SearchHand::think(double seconds, int pair, int64_t min_passes) {
    using Clock = std::chrono::steady_clock;
    const auto began = Clock::now();
    const auto slice = [&](double length) {
        if (solve_) solve_->solve_for(length, 1);
        else multi_->solve_for(length, 1);
    };
    const int node = solve_ ? solve_->path_node() : multi_->path_node();
    // The average strategy of the hand held at this decision: what is
    // watched to see whether the search has settled. The sampled solvers
    // play the last pass's strategy, which jumps about from pass to pass by
    // its nature and would never look settled; the average moves only as
    // the solution does.
    const auto read = [&](std::vector<double>& out) {
        const size_t n = solve_ ? solve_->actions(node).size() : multi_->actions(node).size();
        out.assign(n, 0.0);
        std::vector<float> all;
        if (solve_) solve_->strategy(node, all);
        else multi_->average_strategy(node, all);
        for (size_t a = 0; a < n; ++a) out[a] = all[static_cast<size_t>(pair) * n + a];
    };
    // The same, as three numbers: how often the hand folds, calls, and
    // raises. This is what "settled" is judged on. Two bet sizes worth the
    // same keep trading probability long after the choice between folding,
    // calling and raising has stopped moving; waiting on them is waiting on
    // nothing.
    const auto read_kinds = [&](std::vector<double>& out) {
        std::vector<double> each;
        read(each);
        const std::vector<Action>& actions = solve_ ? solve_->actions(node) : multi_->actions(node);
        out.assign(3, 0.0);
        for (size_t a = 0; a < each.size(); ++a) out[static_cast<size_t>(actions[a].type)] += each[a];
    };
    if (settings_.trace && pair >= 0 && node >= 0) {
        std::vector<double> played, average;
        for (const double until : settings_.trace_times) {
            const double so_far = std::chrono::duration<double>(Clock::now() - began).count();
            if (until > so_far) slice(until - so_far);
            read(average);
            played = average;
            if (multi_) multi_->current_strategy(node, pair, played.data());
            const double exploitable = solve_ && street_start_.street() == 3 && solve_->path_node() == 0 ? solve_->exploitability() : -1;
            settings_.trace(std::chrono::duration<double>(Clock::now() - began).count(), played, average, exploitable);
        }
        last_think_.searched = true;
        last_think_.seconds += std::chrono::duration<double>(Clock::now() - began).count();
        return;
    }
    const double pot_bb = static_cast<double>(street_start_.pot()) / player_->game().big_blind;
    const bool big_pot = settings_.big_pot_bb > 0 && pot_bb >= settings_.big_pot_bb;
    last_think_.searched = true;
    const auto finish = [&] { last_think_.seconds += std::chrono::duration<double>(Clock::now() - began).count(); };

    if (solve_ && street_start_.street() == 3 && solve_->path_node() == 0 && settings_.exploitable_below > 0) {
        // Two players on the river and first to act: the solver can say
        // exactly how much a best-responding opponent would gain on its
        // solution, so that is the test, not the clock and not whether one
        // hand's strategy has stopped moving (a hand worth the same either
        // way never does). Solve in growing slices until the solution is
        // good enough or the time is up.
        //
        // Not once something has been bet this round. The hands on the path
        // really taken are then made to take it a share of the time (the
        // solver's trembles), the two players' gains no longer measure a
        // distance from any solution, and the figure stops falling at a
        // level that says nothing: such a decision is timed by the rule
        // below, like every other search.
        double most = settings_.adaptive_max_seconds > 0 ? settings_.adaptive_max_seconds : seconds * std::max(1.0, settings_.adaptive_stretch);
        if (budget_.given()) {
            const double gone = std::chrono::duration<double>(began - budget_.started).count() + settings_.budget_margin;
            most = std::max(0.05, budget_.usual - gone);
        }
        double done = 0, next = std::min(0.1, most);
        bool good = false;
        while (!good && done < most - 1e-9) {
            slice(next);
            done += next;
            good = solve_->exploitability() < settings_.exploitable_below;
            next = std::min(std::max(done * settings_.adaptive_growth, 0.05), most - done);
        }
        last_think_.settled = good;
        (good ? settled_ : timed_out_) += 1;
        return finish();
    }

    if (budget_.given()) {
        // The caller's limits. Whatever has gone already (reading the hand,
        // building the tree and the buckets) comes off them, and a margin is
        // kept back for what follows the solve.
        const double gone = std::chrono::duration<double>(began - budget_.started).count() + settings_.budget_margin;
        // A search that starts when its time has already gone (the strategy
        // was still on the disk, or the request waited behind another) still
        // runs for a third of the engine's own time for the decision, or for
        // the caller's whole limit if that is shorter: a few hundredths of a
        // second of search is not an answer.
        const double at_least = std::min(seconds / 3, budget_.usual);
        const double usual = std::max({0.05, budget_.usual - gone, at_least}), bank = std::max(usual, budget_.bank - gone);
        if (pair < 0 || node < 0) {
            slice(usual);
            return finish();
        }
        if (solve_ && street_start_.street() == 2) {
            // The exact solver from the turn takes the whole of the usual
            // limit. Its solution goes on improving long after the one hand
            // held looks settled: stopped on the hand, it left half as much
            // again for a best responder as running to the limit did
            // (docs/how-it-works.md). The last fifth
            // of the time says how far the hand is still moving, which is
            // what the time bank is for.
            std::vector<double> before, now;
            slice(0.8 * usual);
            read_kinds(before);
            slice(0.2 * usual);
            read_kinds(now);
            double moved = 0;
            for (size_t k = 0; k < now.size(); ++k) moved += std::fabs(now[k] - before[k]) / 2;
            bool settled = moved < settings_.stable_within;
            if (!settled && (moved > settings_.bank_if_moving || big_pot) && bank - usual > 0.2) {
                AdaptiveBudget more;
                more.stable_within = settings_.stable_within;
                more.stable_checks = settings_.stable_checks;
                more.growth = settings_.adaptive_growth;
                more.max_seconds = bank - usual;
                more.min_seconds = std::min(0.25 * usual, more.max_seconds);
                settled = adaptive_solve(more, slice, read_kinds).settled;
                last_think_.used_bank = true;
            }
            last_think_.settled = settled;
            (settled ? settled_ : timed_out_) += 1;
            return finish();
        }
        AdaptiveBudget budget;
        budget.stable_within = settings_.stable_within;
        budget.stable_checks = settings_.stable_checks;
        budget.growth = settings_.adaptive_growth;
        budget.max_seconds = usual;
        // Never less than the engine's own time for this kind of decision
        // (or the caller's usual limit, if that is shorter): a caller's
        // limits may buy more thought than the engine's settings, and never
        // less, so play with limits is never weaker than play without.
        budget.min_seconds = std::clamp(std::max(budget_.least - gone, seconds), 0.05, usual);
        // A sampled pass that is waiting on the disk cannot be stopped, so a
        // slice can take many times what it was asked to. Where a starved
        // search is watched for, count what the clock says: the search then
        // ends near its limit, not at a multiple of it (33 seconds for a
        // 4 second limit).
        const bool by_the_clock = multi_ && street_start_.street() == 0 && settings_.preflop_min_passes > 0;
        const auto clocked = [&](double length) {
            const auto from = Clock::now();
            slice(length);
            return by_the_clock ? std::chrono::duration<double>(Clock::now() - from).count() : length;
        };
        AdaptiveResult result = adaptive_solve(budget, clocked, read_kinds);
        // Past the usual limit only when it has to be: the answer was still
        // moving a great deal, or it had not settled and the pot is large.
        // Never for a search that could not run: the bank is for an answer
        // that is still moving, and more time on a busy disk buys a few
        // hundred passes more.
        const bool starved = by_the_clock && multi_->passes() < settings_.preflop_min_passes;
        const bool unsettled = !starved && !result.settled && (result.last_moved > settings_.bank_if_moving || big_pot);
        if (unsettled && bank - usual > 0.2) {
            AdaptiveBudget more = budget;
            more.max_seconds = bank - usual;
            more.min_seconds = std::min(0.25 * usual, more.max_seconds);
            result = adaptive_solve(more, clocked, read_kinds);
            last_think_.used_bank = true;
        }
        last_think_.settled = result.settled;
        (result.settled ? settled_ : timed_out_) += 1;
        return finish();
    }
    if (!settings_.adaptive || pair < 0 || node < 0) {
        if (solve_) solve_->solve_for(seconds);
        else multi_->solve_for(seconds, min_passes);
        return finish();
    }
    AdaptiveBudget budget;
    budget.stable_within = settings_.stable_within;
    budget.stable_checks = settings_.stable_checks;
    budget.growth = settings_.adaptive_growth;
    if (settings_.adaptive_max_seconds > 0) {
        budget.min_seconds = std::min(seconds, settings_.adaptive_max_seconds);
        budget.max_seconds = settings_.adaptive_max_seconds;
    } else if (settings_.adaptive_stretch > 1) {
        budget.min_seconds = seconds;
        budget.max_seconds = seconds * settings_.adaptive_stretch;
    } else {
        budget.max_seconds = seconds * (settings_.big_pot_bb > 0 ? 1 + std::min(1.0, pot_bb / settings_.big_pot_bb) : 1.0);
        budget.min_seconds = std::min(settings_.min_seconds, budget.max_seconds);
    }
    const AdaptiveResult result = adaptive_solve(budget, slice, read_kinds);
    last_think_.settled = result.settled;
    (result.settled ? settled_ : timed_out_) += 1;
    finish();
}

void SearchHand::ensure_solved(const Card* board, const Card* hole) {
    if ((solve_ || multi_) && node_ >= 0) return;
    const int street = street_start_.street();
    const bool debug = std::getenv("POKER_SEARCH_DEBUG") != nullptr;  // reports every solve: how far it got in its time
    solve_.reset();
    multi_.reset();
    ++solves_;
    root_depth_ = 0;
    root_range_ = round_start_range_;
    const auto started = std::chrono::steady_clock::now();
    if (!exact()) {
        const int players = street_start_.players_in_hand();
        SearchOptions options;
        options.threads = settings_.threads;
        options.hero = hand_.real().player_to_act();
        options.hero_pair = hole ? hole_pair_index(hole[0], hole[1]) : -1;
        const int sampled_threads = settings_.sampled_threads > 0 ? settings_.sampled_threads : settings_.threads;
        options.frozen = frozen_;
        options.seed = 0x5EA2C4ull * static_cast<uint64_t>(solves_) + static_cast<uint64_t>(street_start_.pot());
        const BetMenu& menu = players > 2 && settings_.many_menu ? *settings_.many_menu : *settings_.multi_menu;
        // The paper's depth limits (docs/settings.md).
        const bool limited = street == 0 || (street == 1 && players > 2 && settings_.flop_depth_limit);
        // Buckets of the search's own for the later rounds, where there are any.
        if (settings_.own_buckets > 0 && !limited && street >= 1 && street <= 2 && !round_buckets_) {
            round_buckets_ = std::make_shared<SubgameBuckets>(board, kBoardCards[street], round_start_range_, settings_.own_buckets, settings_.threads);
        }
        const SubgameBuckets* own = limited ? nullptr : round_buckets_.get();
        const char* kind = "whole ranges";
        // Whole ranges from the turn on. On the flop the board can finish
        // 1,176 ways and a whole-range pass sees one of them, so sampled
        // hands get further in the same time (docs/how-it-works.md).
        if (street == 0) {
            // Before the flop the subgame starts at the beginning of the
            // round, as the paper's does, so that the raise that brought the
            // search on is a move inside the solved game: the search works
            // out which hands make it, instead of taking the blueprint's
            // range for the smaller raise it would be rounded to. Every line
            // that was not taken is valued by the blueprint's continuation,
            // which keeps the tree small with any number of players.
            kind = "sampled hands, lines not taken valued by the blueprint";
            options.leaf_at_round_end = true;
            options.leaf_off_path = true;
            options.threads = sampled_threads;
            multi_ = std::make_shared<MultiSubgame>(street_start_, board, 0, menu, *player_, round_start_range_, path_, options,
                                                    &round_start_hand_);
            if (settings_.multi_passes > 0) multi_->solve(settings_.multi_passes);
            else think(settings_.multi_seconds, options.hero_pair, 100);
        } else if (limited || !settings_.whole_ranges || street < 2) {
            kind = "sampled hands";
            options.leaf_at_round_end = limited;
            options.leaf_after_raises = limited && street == 1 ? 2 : 0;
            options.threads = sampled_threads;
            multi_ = std::make_shared<MultiSubgame>(street_start_, board, kBoardCards[street], menu, *player_, round_start_range_, path_,
                                                    options, &round_start_hand_, own);
            if (settings_.multi_passes > 0) multi_->solve(settings_.multi_passes);
            else think(settings_.multi_seconds, options.hero_pair, 100);
        } else {
            multi_ = std::make_shared<VectorSubgame>(street_start_, board, kBoardCards[street], menu, buckets_, round_start_range_, path_, options, own);
            if (settings_.vector_passes > 0) multi_->solve(settings_.vector_passes);
            else think(settings_.vector_seconds, options.hero_pair, 20);
        }
        node_ = multi_->path_node();
        solve_seconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
        if (debug) {
            std::fprintf(stderr, "search %d players, round %d, %s: %d decisions, %d leaves, %zu actions on the path, %lld passes, %.0f MB, %.2f s\n",
                         players, street, kind, multi_->num_decisions(), multi_->num_leaves(), path_.size(),
                         static_cast<long long>(multi_->passes()), static_cast<double>(multi_->memory_bytes()) / 1e6,
                         std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count());
        }
        return;
    }
    const auto& pairs = hole_pairs();
    uint64_t used = 0;
    for (int i = 0; i < kBoardCards[street]; ++i) used |= 1ull << board[i];
    // The two players still in, in seat order, as the solver numbers them.
    int seats[2] = {0, 1}, found = 0;
    for (int seat = 0; seat < street_start_.num_players(); ++seat) {
        if (!street_start_.has_folded(seat) && found < 2) seats[found++] = seat;
    }
    // The blueprint's probabilities are rounded, so a hand it "never" plays
    // this way may simply be rare. Keep every possible hand slightly alive;
    // it also means the solution covers whatever hand is really held.
    Range reach[2];
    for (int p = 0; p < 2; ++p) {
        const Range& range = round_start_range_[static_cast<size_t>(seats[p])];
        const float top = *std::max_element(range.begin(), range.end());
        for (int h = 0; h < kNumHoleCardPairs; ++h) {
            const auto& pair = pairs[static_cast<size_t>(h)];
            const bool blocked = (used >> pair[0] & 1) || (used >> pair[1] & 1);
            reach[p][static_cast<size_t>(h)] = blocked ? 0.0f : top > 0 ? std::max(range[static_cast<size_t>(h)] / top, 0.002f) : 1.0f;
        }
    }
    // The whole betting round is solved from its start, with what has really
    // been done so far put into the tree.
    const BetMenu& menu = street == 2 ? *settings_.turn_menu : *settings_.river_menu;
    // The turn's solver works through the river cards side by side and
    // gains from threads; the river's has one board and does not.
    const int exact_threads = street == 2 && settings_.turn_threads > 0 ? settings_.turn_threads : settings_.threads;
    solve_ = std::make_shared<Subgame>(street_start_, board, kBoardCards[street], menu, reach, exact_threads, path_, debug);
    if (settings_.tremble >= 0) solve_->set_tremble(static_cast<float>(settings_.tremble));
    const int fixed = street == 2 ? settings_.turn_iterations : settings_.river_iterations;
    if (fixed > 0) solve_->solve(fixed);
    else think(street == 2 ? settings_.turn_seconds : settings_.river_seconds, hole ? hole_pair_index(hole[0], hole[1]) : -1, 20);
    node_ = solve_->path_node();
    solve_seconds_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    if (debug) {
        std::fprintf(stderr, "search %s: %d decisions, %zu actions on the path, %d iterations, exploitability %.2f%% of the pot\n",
                     street == 2 ? "turn" : "river", solve_->num_decisions(), path_.size(), solve_->iterations(), 100 * solve_->exploitability());
    }
}

// A search before the flop that could not run (settings: preflop_min_passes).
// What it has is dropped, and the blueprint plays the rest of the round: its
// own answer to the bet, rounded to a size it knows, which is what an engine
// without this search gives.
bool SearchHand::drop_starved_search() {
    if (!multi_ || street_start_.street() != 0 || settings_.preflop_min_passes <= 0 || multi_->passes() >= settings_.preflop_min_passes) return false;
    if (std::getenv("POKER_SEARCH_DEBUG") != nullptr) {
        std::fprintf(stderr, "search before the flop not played: %lld passes, and it takes %lld; the blueprint answers this round\n",
                     static_cast<long long>(multi_->passes()), static_cast<long long>(settings_.preflop_min_passes));
    }
    multi_.reset();
    node_ = -1;
    frozen_.clear();
    starved_ = true;
    ++starved_searches_;
    return true;
}

bool SearchHand::strategy(const Card* board, std::vector<Action>& actions, std::vector<float>& probability) {
    if (searching()) {
        ensure_solved(board, nullptr);
        if (!drop_starved_search()) {
            if (node_ < 0) return false;
            if (solve_) {
                actions = solve_->actions(node_);
                solve_->strategy(node_, probability);
            } else {
                actions = multi_->actions(node_);
                multi_->average_strategy(node_, probability);
            }
            return true;
        }
    }
    // A blueprint round: the stored strategy for every hand's bucket. The
    // actions are the blueprint's own, at its own pot.
    const int decision = hand_.decision();
    if (decision < 0) return false;
    hand_.abstract_actions(actions);
    const size_t n = actions.size();
    probability.assign(kNumHoleCardPairs * n, 1.0f / static_cast<float>(n));
    const BlueprintFile::Decision& at = blueprint_.decision(decision);
    const int street = hand_.real().street();
    const auto& pairs = hole_pairs();
    uint64_t used = 0;
    for (int i = 0; i < kBoardCards[street]; ++i) used |= 1ull << board[i];
    double sigma[16];
    for (int h = 0; h < kNumHoleCardPairs; ++h) {
        const auto& pair = pairs[static_cast<size_t>(h)];
        if ((used >> pair[0] & 1) || (used >> pair[1] & 1)) continue;
        blueprint_.strategy(at, buckets_.bucket(street, pair.data(), board), sigma);
        for (size_t a = 0; a < n; ++a) probability[static_cast<size_t>(h) * n + a] = static_cast<float>(sigma[a]);
    }
    return true;
}

Action SearchHand::decide(const Card* hole, const Card* board, Rng& rng) {
    last_think_ = ThinkReport();
    if (!searching()) {
        const Action selected = hand_.decide(hole, board, rng);
        last_policy_ = hand_.last_policy();
        budget_ = ThinkBudget();
        return selected;
    }
    searcher_ = hand_.real().player_to_act();
    ensure_solved(board, hole);
    budget_ = ThinkBudget();
    if (drop_starved_search()) {
        const Action selected = hand_.decide(hole, board, rng);
        last_policy_ = hand_.last_policy();
        last_policy_.source += "_search_starved";  // "blueprint_search_starved" in a decision log
        last_think_.settled = false;
        return selected;
    }
    if (node_ < 0) {
        last_policy_ = PolicyTrace::point_mass("search_node_fallback", Action::call());
        return Action::call();
    }
    const size_t h = static_cast<size_t>(hole_pair_index(hole[0], hole[1]));
    double sigma[16];
    if (solve_) {
        std::vector<float> probability;
        solve_->strategy(node_, probability);
        const std::vector<Action>& actions = solve_->actions(node_);
        const size_t n = actions.size();
        for (size_t a = 0; a < n; ++a) sigma[a] = probability[h * n + a];
        const Action selected = actions[static_cast<size_t>(sample_action(sigma, static_cast<int>(n), rng.uniform()))];
        last_policy_ = sampled_policy(hand_.real().street() == 2 ? "turn_search" : "river_search", actions, sigma, selected);
        return selected;
    }
    const std::vector<Action>& actions = multi_->actions(node_);
    const size_t n = actions.size();
    if (settings_.play_final) {
        multi_->current_strategy(node_, static_cast<int>(h), sigma);
    } else {
        std::vector<float> probability;
        multi_->average_strategy(node_, probability);
        for (size_t a = 0; a < n; ++a) sigma[a] = probability[h * n + a];
    }
    // If the round is solved again, this decision keeps these probabilities
    // for the hand really held (the paper's rule).
    MultiSubgame::Frozen frozen;
    frozen.depth = path_.size();
    for (size_t a = 0; a < n; ++a) frozen.played.emplace_back(actions[a], static_cast<float>(sigma[a]));
    frozen_.erase(std::remove_if(frozen_.begin(), frozen_.end(), [&](const MultiSubgame::Frozen& f) { return f.depth == frozen.depth; }), frozen_.end());
    frozen_.push_back(std::move(frozen));
    const Action selected = actions[static_cast<size_t>(sample_action(sigma, static_cast<int>(n), rng.uniform()))];
    last_policy_ = sampled_policy("multiway_search", actions, sigma, selected);
    return selected;
}

}  // namespace poker
