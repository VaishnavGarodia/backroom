#pragma once

// An engine: one trained strategy and everything needed to play it. Each
// lives in its own folder, engines/<name>/engine.txt, so several can exist
// side by side (one for each table size, say).
//
//   players 6
//   stack 10000
//   small_blind 50
//   big_blind 100
//   menu menus/paper.menu
//   tables tables
//   blueprint blueprints/six-100bb.blueprint
//
// Optional:
//
//   preload yes                       keep the rounds played from the trained strategy in memory from the
//                                     start (those before `search`'s round), so that the first hands after
//                                     the machine starts do not wait on the disk. For a strategy file that
//                                     fits in memory with everything else; not for the largest.
//
// Optional, for an engine that searches (src/search/, docs/how-it-works.md):
//
//   search turn                       re-solve from the turn on (or: flop, river)
//   search_threads 4
//
//   Two players left, on the turn and river (the exact solver):
//   search_turn_menu menus/search-turn.menu
//   search_river_menu menus/search-river.menu
//   search_turn_seconds 3             or search_turn_iterations 400
//   search_river_seconds 1            or search_river_iterations 300
//
//   Everything else (needed with more than two players):
//   search_menu menus/search-multi.menu
//   search_many_menu menus/search-many.menu   with more than two players in (the menu above when not given)
//   search_vector_seconds 5           subgames to the end of the hand; or search_vector_passes 300
//   search_seconds 5                  subgames with a depth limit; or search_passes 20000
//   search_buckets 500                card buckets for the later rounds, made for the board (0: the blueprint's)
//   search_sampled_threads 32         threads for the flop and before it, when more than search_threads
//   search_adaptive yes               the times above become the most a search may take; it stops
//                                     sooner once its answer has settled (src/search/adaptive.h)
//   search_adaptive_stretch 4         with search_adaptive: the times above are the least a search
//                                     takes and four times them the most
//   search_min_seconds 0.5            ... but never sooner than this
//   search_stable_within 0.03         settled: less than this much probability moved, twice running
//   search_big_pot_bb 40              a pot this size or more doubles the most it may take (0: off)
//   search_ranges search              how others' ranges pass through a searched round: the search's own
//                                     strategy (the paper), or: blueprint
//   search_solver vector              whole ranges where there is no depth limit (or: sampled)
//   search_flop_many leaves           the flop with more than two players: the paper's depth limit (or: end)
//   search_preflop yes                search before the flop after a raise the blueprint has no size near
//   search_play final                 play the last pass's strategy (the paper), or: average
//   search_tremble 0.1                the share of every hand assumed to take an action on the path
//   search_exact_two_players no       send two-player turns and rivers to the sampled solver too
//
// Paths are relative to the directory the program runs in.

#include <map>
#include <memory>
#include <optional>
#include <string>

#include "abstraction/bet_menu.h"
#include "abstraction/buckets.h"
#include "blueprint/blueprint_file.h"
#include "player/player.h"
#include "search/search_hand.h"
#include "table/seat_player.h"

namespace poker {

class Engine {
public:
    static std::unique_ptr<Engine> load(const std::string& engines_directory, const std::string& name, std::string* error);

    const std::string& name() const { return name_; }
    int num_players() const { return game_.num_players; }
    int trained_stack() const { return game_.starting_stack; }
    bool searches() const { return search_.first_street < kNumStreets || search_.search_preflop; }
    // The search settings, for a tool that wants to play the same strategy
    // with a different budget.
    SearchSettings& search_settings() { return search_; }
    // Subgames solved since the engine was loaded.
    long solves() const { return solves_; }
    bool last_on_tree() const { return last_on_tree_; }
    // What the last decide() took: whether it searched, and how the search ended.
    const ThinkReport& last_think() const { return last_think_; }
    const PolicyTrace& last_policy() const { return last_policy_; }

    // The engine's parts, for a tool that plays many hands at once on its
    // own threads (tools/evaluate_multi.cpp). They are only read.
    const GameConfig& game() const { return game_; }
    const BetMenu& menu() const { return *menu_; }
    const CardAbstraction& buckets() const { return *buckets_; }
    const BlueprintFile& blueprint() const { return *blueprint_; }

    // A hand of this engine's own, not tied to a table seat: for tools that
    // drive an engine directly (tools/evaluate.cpp).
    SearchHand new_hand(const GameConfig& table, const std::vector<int>& stacks);

    // Exact player count, or (when explicitly enabled) projection into a larger trained tree.
    bool can_play(const DecisionRequest& request, bool folded_fallback = false) const {
        return request.game.num_players == game_.num_players ||
               (folded_fallback && request.game.num_players >= 2 && request.game.num_players < game_.num_players);
    }

    // The engine's action. Only call after can_play(request, routing_mode) succeeds.
    Action decide(const DecisionRequest& request);

private:
    Engine() = default;

    // One hand in progress at one seat, so that each new decision only has
    // to be told the actions since the last one.
    struct Session {
        // What this session has been told about its hand. A request is only
        // answered from the session if it is the same hand further on; the
        // table and seat it is filed under are a way to find it, not proof.
        uint64_t hand_number = 0;
        GameConfig table;
        int position = -1;
        std::vector<int> stacks;
        std::array<Card, 2> hole{};
        std::vector<Card> board;
        std::vector<Action> seen;
        uint64_t last_used = 0;
        uint64_t salt = 0;  // for a hand that came without a number: drawn afresh for each hand
        std::optional<BlueprintPlayer> player;
        std::optional<SearchHand> hand;
    };

    std::string name_;
    GameConfig game_;
    std::optional<BetMenu> menu_;
    std::optional<CardAbstraction> buckets_;
    std::shared_ptr<const BlueprintFile> blueprint_;  // shared with other engines on the same strategy
    std::optional<BetMenu> turn_menu_, river_menu_, search_menu_, many_menu_;
    SearchSettings search_;
    std::map<std::pair<uint64_t, int>, Session> sessions_;  // by table and seat
    uint64_t clock_ = 0;
    static constexpr size_t kMaxSessions = 64;  // the longest idle is dropped first
    uint64_t seed_ = 1;
    long solves_ = 0;
    bool last_on_tree_ = false;
    ThinkReport last_think_;
    PolicyTrace last_policy_;
    std::vector<std::unique_ptr<BlueprintPlayer>> players_;  // kept alive for hands made by new_hand
};

// Loads engines on first use and keeps them: a strategy file is large and
// several players may share one engine.
class EngineStore {
public:
    explicit EngineStore(std::string directory = "engines") : directory_(std::move(directory)) {}
    Engine* get(const std::string& name, std::string* error);

private:
    std::string directory_;
    std::map<std::string, std::unique_ptr<Engine>> engines_;
};

}  // namespace poker
