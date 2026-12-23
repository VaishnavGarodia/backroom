#pragma once

// A poker table: two to nine seats, a button that moves, stacks that carry
// from hand to hand (or reset), cards dealt, and a record of every hand.
// The betting rules themselves are HandState's (src/game).

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "core/rng.h"
#include "table/seat_player.h"

namespace poker {

struct TableConfig {
    int small_blind = 50;
    int big_blind = 100;
    int starting_stack = 10000;
    // Every hand a bomb pot with this ante (GameConfig::bomb_ante); 0 for ordinary hands.
    int bomb_ante = 0;
    // Stacks carry over between hands. A seat that runs out of chips buys
    // back in for the starting stack before the next hand. When false, every
    // seat starts every hand with the starting stack.
    bool carry_stacks = true;
};

struct RecordedAction {
    int position = 0;
    int street = 0;
    Action action;
    std::string kind;        // fold, check, call, bet, raise
    bool all_in = false;
    int added = 0;           // chips this action put in
    int street_total = 0;    // the seat's chips in on this betting round afterwards
    int pot = 0;             // the whole pot afterwards
    bool corrected = false;  // the player's answer was illegal and was replaced
    std::string engine;      // which engine answered, if any
};

// Everything needed to replay a hand.
struct HandRecord {
    uint64_t number = 0;
    int button_seat = 0;
    std::vector<int> seat_of_position;          // table seat for each position
    std::vector<int> stacks;                    // by position, at the start
    std::vector<std::array<Card, 2>> hole;      // by position
    std::array<Card, 5> board{};
    int board_cards_shown = 0;
    std::vector<RecordedAction> actions;
    std::vector<int> folded;                    // by position, 1 if folded
    std::vector<double> payoffs;                // net chips, by position
    bool showdown = false;
};

// Receives what happens at the table as it happens. All methods are optional.
class TableListener {
public:
    virtual ~TableListener() = default;
    virtual void hand_started(const HandRecord&, const HandState&) {}
    virtual void action_taken(const HandRecord&, const RecordedAction&, const HandState&) {}
    virtual void street_dealt(const HandRecord&, int /*street*/, const HandState&) {}
    virtual void hand_finished(const HandRecord&, const std::vector<int>& /*stacks by table seat*/) {}
};

class Table {
public:
    // One player per seat, two to nine of them. The players must outlive the table.
    Table(const TableConfig& config, std::vector<SeatPlayer*> players, uint64_t seed);

    int num_seats() const { return static_cast<int>(players_.size()); }
    const TableConfig& config() const { return config_; }
    int stack(int seat) const { return stacks_[static_cast<size_t>(seat)]; }
    int rebuys(int seat) const { return rebuys_[static_cast<size_t>(seat)]; }
    int button() const { return button_; }
    uint64_t hands_played() const { return hand_number_; }
    long corrections() const { return corrections_; }

    // Plays one hand to the end and moves the button.
    HandRecord play_hand(TableListener* listener = nullptr);

    // Replays a record through the rules. True when it is a legal hand that
    // ends with the recorded payoffs.
    static bool verify(const HandRecord& record, const TableConfig& config);

private:
    TableConfig config_;
    std::vector<SeatPlayer*> players_;
    std::vector<int> stacks_, rebuys_;
    Rng rng_;
    int button_ = 0;
    uint64_t hand_number_ = 0;
    long corrections_ = 0;
};

}  // namespace poker
