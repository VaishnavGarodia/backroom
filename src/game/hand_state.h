#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "core/card.h"

namespace poker {

// Table rules. The defaults are the game in docs/settings.md.
struct GameConfig {
    int num_players = 6;
    int starting_stack = 10000;
    int small_blind = 50;
    int big_blind = 100;
    // A bomb pot: above zero, every player puts this in, no blinds are
    // posted, there is no betting before the flop and the hand begins on the
    // flop. The big blind is still the smallest bet.
    int bomb_ante = 0;
};

enum class ActionType : uint8_t { Fold, Call, Raise };

// A check is a Call with nothing to call. For a Raise, raise_to is the total
// the player will have put into the pot this hand, across all betting rounds
// (the convention of the published hand logs).
struct Action {
    ActionType type = ActionType::Call;
    int raise_to = 0;

    static Action fold() { return {ActionType::Fold, 0}; }
    static Action call() { return {ActionType::Call, 0}; }
    static Action raise(int to) { return {ActionType::Raise, to}; }
};

inline constexpr int kNumStreets = 4;  // preflop, flop, turn, river

// The betting round a hand of this game begins on: the flop in a bomb pot.
inline int first_round(const GameConfig& game) { return game.bomb_ante > 0 ? 1 : 0; }
inline constexpr int kMaxSeats = 10;

// Net chips won or lost by `seat` at the end of a hand, given what every seat
// put in, which seats folded (one bit each) and, for a showdown, the strength
// of each remaining hand. Handles split pots and side pots.
double settle(const int* committed, uint32_t folded, const uint32_t* strength, int num_players, int seat);

// The betting state of one hand of no-limit hold'em for any number of players.
// It tracks chips and turn order only; cards are supplied when payoffs are
// computed.
//
// Seat 0 posts the small blind and seat 1 the big blind. With three or more
// players, seat 2 acts first before the flop and seat 0 first afterwards. With
// two players the small blind is the button: seat 0 acts first before the
// flop and seat 1 first afterwards.
//
// In a bomb pot (GameConfig::bomb_ante) the seats keep those places: the hand
// starts on the flop with the antes in, seat 0 first to act (seat 1 with two
// players).
class HandState {
public:
    explicit HandState(const GameConfig& config);
    HandState(const GameConfig& config, std::vector<int> stacks);

    int num_players() const { return static_cast<int>(stacks_.size()); }
    int street() const { return street_; }
    bool is_terminal() const { return terminal_; }
    // True when the hand ended with two or more players still in.
    bool is_showdown() const { return terminal_ && active_ > 1; }
    // The seat whose turn it is. Only meaningful while the hand is running.
    int player_to_act() const { return to_act_; }

    int committed(int seat) const { return committed_[seat]; }
    int chips_behind(int seat) const { return stacks_[seat] - committed_[seat]; }
    bool has_folded(int seat) const { return folded_[seat]; }
    int players_in_hand() const { return active_; }
    int pot() const;

    // The largest total any player has put in this hand.
    int bet_to() const { return bet_to_; }
    // Chips the acting player must add to call (capped by their stack).
    int call_amount() const;
    // Smallest and largest legal raise_to for the acting player. A raise to
    // max_raise_to (all-in) can be legal below min_raise_to, but only when
    // can_raise() is true: a short all-in does not bypass reopening rules.
    int min_raise_to() const { return bet_to_ + last_raise_; }
    int max_raise_to() const { return stacks_[to_act_]; }

    // What a player must have put in during the current betting round to stay
    // in: the size of the bet or raise being faced. Before the flop the big
    // blind counts, so this starts at one big blind.
    int wager() const { return bet_to_ - street_base_; }
    // The total each remaining player had put in when this round began.
    int street_base() const { return street_base_; }

    // Raises made so far in the current betting round. The blinds do not count.
    int raises_this_street() const { return raises_; }
    // True when some other player still in the hand has chips left to call a raise.
    bool raise_can_be_called() const;
    // A player who has acted can raise again only after facing a full bet or
    // raise increment. Multiple short all-ins accumulate separately for each
    // player; posting a blind is not an action.
    bool raise_is_reopened() const;
    bool can_raise() const;

    bool is_legal(Action action) const;
    void apply(Action action);

    // Net chips won or lost by each seat. For a showdown, hole holds two cards
    // per seat and board all five community cards; neither is read when the
    // hand ended by everyone else folding.
    std::vector<double> payoffs(std::span<const std::array<Card, 2>> hole, std::span<const Card> board) const;

    // One bit per seat that has folded.
    uint32_t folded_mask() const;

    // Appends everything that decides how the rest of the hand can go. Two
    // states with equal keys have identical futures.
    void append_key(std::vector<int>& key) const;

private:
    bool round_complete() const;
    int players_able_to_act() const;
    int next_to_act(int from) const;
    void start_street();

    GameConfig config_;
    std::vector<int> stacks_;
    std::vector<int> committed_;
    std::vector<uint8_t> folded_;
    std::vector<uint8_t> acted_;
    // Price after each player's last action on this street, or -1 if they
    // have not acted. Unlike acted_, a raise never clears this history.
    std::vector<int> last_action_bet_;
    int active_ = 0;
    int street_ = 0;
    int to_act_ = 0;
    int bet_to_ = 0;
    int last_raise_ = 0;
    int raises_ = 0;
    int street_base_ = 0;
    bool terminal_ = false;
};

}  // namespace poker
