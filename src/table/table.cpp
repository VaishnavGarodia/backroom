#include "table/table.h"

#include <algorithm>
#include <cassert>
#include <cmath>

namespace poker {

namespace {

constexpr int kBoardCards[kNumStreets] = {0, 3, 4, 5};

GameConfig game_for(const TableConfig& config, int players) {
    GameConfig game;
    game.num_players = players;
    game.small_blind = config.small_blind;
    game.big_blind = config.big_blind;
    game.starting_stack = config.starting_stack;
    game.bomb_ante = config.bomb_ante;
    return game;
}

// The nearest legal action to an illegal one: a raise is pulled into the
// legal range, or becomes a call when no raise is possible; a fold with
// nothing to call becomes a check.
Action nearest_legal(const HandState& hand, Action action) {
    if (hand.is_legal(action)) return action;
    if (action.type == ActionType::Raise && hand.max_raise_to() > hand.bet_to()) {
        const int low = std::min(hand.min_raise_to(), hand.max_raise_to());
        const Action clamped = Action::raise(std::clamp(action.raise_to, low, hand.max_raise_to()));
        if (hand.is_legal(clamped)) return clamped;
    }
    return Action::call();
}

}  // namespace

Table::Table(const TableConfig& config, std::vector<SeatPlayer*> players, uint64_t seed)
    : config_(config), players_(std::move(players)), stacks_(players_.size(), config.starting_stack),
      rebuys_(players_.size(), 0), rng_(seed, 7) {
    assert(players_.size() >= 2 && players_.size() <= 9);
}

HandRecord Table::play_hand(TableListener* listener) {
    const int n = num_seats();
    HandRecord record;
    record.number = ++hand_number_;
    record.button_seat = button_;

    // Position 0 is the small blind: the seat after the button, or the button
    // itself when only two play.
    const int first = n == 2 ? button_ : (button_ + 1) % n;
    for (int p = 0; p < n; ++p) record.seat_of_position.push_back((first + p) % n);
    for (int seat = 0; seat < n; ++seat) {
        int& stack = stacks_[static_cast<size_t>(seat)];
        if (!config_.carry_stacks) stack = config_.starting_stack;
        else if (stack <= 0) stack = config_.starting_stack, ++rebuys_[static_cast<size_t>(seat)];
    }
    for (int p = 0; p < n; ++p) record.stacks.push_back(stacks_[static_cast<size_t>(record.seat_of_position[static_cast<size_t>(p)])]);

    // Deal from a shuffled deck.
    std::array<Card, kNumCards> deck;
    for (int c = 0; c < kNumCards; ++c) deck[static_cast<size_t>(c)] = static_cast<Card>(c);
    for (int i = kNumCards - 1; i > 0; --i) std::swap(deck[static_cast<size_t>(i)], deck[rng_.below(static_cast<uint32_t>(i + 1))]);
    size_t next_card = 0;
    record.hole.resize(static_cast<size_t>(n));
    for (auto& hole : record.hole) hole = {deck[next_card], deck[next_card + 1]}, next_card += 2;
    for (Card& c : record.board) c = deck[next_card++];

    const GameConfig game = game_for(config_, n);
    HandState hand(game, record.stacks);
    if (listener) listener->hand_started(record, hand);
    // The blinds can finish the betting before any player has a decision
    // (for example HU against a two-chip big blind). Still reveal the entire
    // showdown board and notify the table, just as after an all-in action.
    if (hand.is_terminal() && hand.is_showdown()) {
        for (int street = 1; street < kNumStreets; ++street) {
            record.board_cards_shown = kBoardCards[street];
            if (listener) listener->street_dealt(record, street, hand);
        }
    }

    std::vector<Action> history;
    int street = 0;
    // A bomb pot begins with the flop already dealt.
    if (!hand.is_terminal() && hand.street() != street) {
        street = hand.street();
        record.board_cards_shown = kBoardCards[street];
        if (listener) listener->street_dealt(record, street, hand);
    }
    while (!hand.is_terminal()) {
        const int position = hand.player_to_act();
        const int seat = record.seat_of_position[static_cast<size_t>(position)];
        DecisionRequest request;
        request.hand_number = record.number;
        request.table_seat = seat;
        request.position = position;
        request.game = game;
        request.stacks = record.stacks;
        request.hole = record.hole[static_cast<size_t>(position)];
        request.board.assign(record.board.begin(), record.board.begin() + kBoardCards[hand.street()]);
        request.history = history;
        request.state = &hand;
        SeatPlayer& player = *players_[static_cast<size_t>(seat)];
        const Action asked = player.decide(request);
        const Action action = nearest_legal(hand, asked);

        RecordedAction taken;
        taken.position = position;
        taken.street = hand.street();
        taken.action = action;
        taken.corrected = !(asked.type == action.type && (action.type != ActionType::Raise || asked.raise_to == action.raise_to));
        corrections_ += taken.corrected;
        taken.engine = player.last_engine();
        const int before = hand.committed(position), base = hand.street_base();
        taken.kind = action.type == ActionType::Fold ? "fold"
                     : action.type == ActionType::Call ? (hand.call_amount() == 0 ? "check" : "call")
                     : (hand.wager() == 0 ? "bet" : "raise");
        hand.apply(action);
        history.push_back(action);
        taken.added = hand.committed(position) - before;
        taken.street_total = hand.committed(position) - base;
        taken.pot = hand.pot();
        taken.all_in = action.type != ActionType::Fold && hand.chips_behind(position) == 0;
        record.actions.push_back(taken);
        record.board_cards_shown = kBoardCards[taken.street];
        if (listener) listener->action_taken(record, taken, hand);

        // New board cards: the next round, or the rest of the board when the
        // betting is over and the hand goes to a showdown.
        if (!hand.is_terminal() && hand.street() != street) {
            street = hand.street();
            record.board_cards_shown = kBoardCards[street];
            if (listener) listener->street_dealt(record, street, hand);
        } else if (hand.is_terminal() && hand.is_showdown()) {
            for (int s = taken.street + 1; s < kNumStreets; ++s) {
                record.board_cards_shown = kBoardCards[s];
                if (listener) listener->street_dealt(record, s, hand);
            }
        }
    }

    record.showdown = hand.is_showdown();
    for (int p = 0; p < n; ++p) record.folded.push_back(hand.has_folded(p));
    record.payoffs = hand.payoffs({record.hole.data(), record.hole.size()}, record.board);
    // Chips are whole. A split pot can leave odd chips: round everyone down
    // and hand the leftover chips out one at a time, from the small blind round.
    int leftover = 0;
    std::vector<int> whole(static_cast<size_t>(n));
    for (int p = 0; p < n; ++p) {
        whole[static_cast<size_t>(p)] = static_cast<int>(std::floor(record.payoffs[static_cast<size_t>(p)] + 1e-9));
        leftover -= whole[static_cast<size_t>(p)];
    }
    for (int p = 0; leftover > 0 && p < n; ++p) {
        if (record.payoffs[static_cast<size_t>(p)] - whole[static_cast<size_t>(p)] > 1e-9) ++whole[static_cast<size_t>(p)], --leftover;
    }
    for (int p = 0; p < n; ++p) stacks_[static_cast<size_t>(record.seat_of_position[static_cast<size_t>(p)])] += whole[static_cast<size_t>(p)];
    button_ = (button_ + 1) % n;
    if (listener) listener->hand_finished(record, stacks_);
    return record;
}

bool Table::verify(const HandRecord& record, const TableConfig& config) {
    const int n = static_cast<int>(record.stacks.size());
    HandState hand(game_for(config, n), record.stacks);
    for (const RecordedAction& taken : record.actions) {
        if (hand.is_terminal() || hand.player_to_act() != taken.position || !hand.is_legal(taken.action)) return false;
        hand.apply(taken.action);
    }
    if (!hand.is_terminal()) return false;
    const auto payoffs = hand.payoffs({record.hole.data(), record.hole.size()}, record.board);
    double sum = 0;
    for (int p = 0; p < n; ++p) {
        if (std::fabs(payoffs[static_cast<size_t>(p)] - record.payoffs[static_cast<size_t>(p)]) > 1e-9) return false;
        sum += payoffs[static_cast<size_t>(p)];
    }
    return std::fabs(sum) < 1e-6;
}

}  // namespace poker
