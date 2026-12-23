#pragma once

// Players that live on another machine.
//
// A search engine wants many cores. So the engines can run on one big machine
// and a table anywhere can seat a player that asks that machine for each
// decision. Routing still belongs to the player: the far machine holds the
// same players/ and engines/ folders, and the request names a player there.
//
//   players/far-away.txt:
//       remote https://engines.example/decide six-100bb-river-search
//       fallback call
//
// The key for the far machine is read from the environment (POKER_ENGINE_KEY)
// and is never written in a file here.
//
// One request and one answer per decision, each a single line of flat JSON:
//
//   {"player":"six-100bb-river-search","table":"8f3a","hand":12,"seat":1,"position":5,
//    "players":6,"small_blind":50,"big_blind":100,"stack":10000,
//    "stacks":"10000 10000 10000 10000 10000 10000",
//    "hole":"As Kd","board":"Qs 9d 4c","history":"f f r250 c f f r600 f"}
//   {"action":"r1800","engine":"six-100bb-river-search","ms":2950}
//   {"error":"no player named ..."}
//
// Lists are text: cards and chips separated by spaces; in the history f is a
// fold, c a check or call, and rN a raise to a hand total of N. "table",
// "hand" and "seat" may be left out: a caller that is not one of our tables
// just sends the hand, and it is known by its contents. The request
// carries the whole hand so far, so the far machine needs no memory of the
// table to answer (it keeps one, to save work, and can lose it safely).

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "agents/engine.h"
#include "agents/players.h"
#include "table/seat_player.h"

namespace poker {

std::string action_to_text(Action action);
bool action_from_text(const std::string& text, Action& action);

// One decision request as a line of JSON.
std::string encode_request(const DecisionRequest& request, const std::string& player, const std::string& table);

// Sends a request line, fills in the answer line. False when the far machine
// could not be reached.
using Transport = std::function<bool(const std::string& request, std::string& answer)>;
// A transport that posts to `url` with curl, with the key from POKER_ENGINE_KEY.
Transport curl_transport(const std::string& url, double timeout_seconds);

// A seat whose decisions come from a player on another machine. When the far
// machine fails or answers with something illegal, `fallback` decides.
class RemotePlayer : public SeatPlayer {
public:
    RemotePlayer(std::string name, std::string remote_player, Transport transport, std::unique_ptr<SeatPlayer> fallback, uint64_t seed);
    std::string name() const override { return name_; }
    Action decide(const DecisionRequest& request) override;
    std::string last_engine() const override { return last_engine_; }
    long failures() const { return failures_; }
    const std::string& last_error() const { return last_error_; }

private:
    std::string name_, remote_player_, table_;
    Transport transport_;
    std::unique_ptr<SeatPlayer> fallback_;
    std::string last_engine_, last_error_;
    long failures_ = 0;
};

// The far side: answers request lines with the players and engines in its
// own folders. One decision at a time.
class DecisionService {
public:
    DecisionService(std::string engines_directory, std::string players_directory)
        : engines_(std::move(engines_directory)), players_directory_(std::move(players_directory)) {}
    // Always returns one line of JSON: an action or an error.
    std::string answer(const std::string& request_line);
    size_t tables() const { return seats_.size(); }

    static constexpr size_t kMaxRemembered = 512;  // seats remembered; the longest idle is forgotten first

private:
    struct Seat {
        std::unique_ptr<SeatPlayer> player;
        uint64_t table = 0;
        uint64_t last_used = 0;
    };
    EngineStore engines_;
    std::string players_directory_;
    std::map<std::string, Seat> seats_;  // by player, table and seat
    std::map<std::string, uint64_t> table_numbers_;
    uint64_t clock_ = 0, next_table_ = 1;
};

}  // namespace poker
