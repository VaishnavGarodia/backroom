#include "agents/engine.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>

#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>

namespace poker {

namespace {

// Engines that play the same trained strategy in different ways (with and
// without search, say) share one opened copy of its file: opening it builds
// an index in memory that for six players is 26 GB.
std::shared_ptr<const BlueprintFile> shared_blueprint(const std::string& path, const GameConfig& game, const BetMenu& menu,
                                                      const int counts[kNumStreets], std::string* error) {
    static std::mutex mutex;
    static std::map<std::string, std::weak_ptr<const BlueprintFile>> opened;
    std::ostringstream key;
    key << path << '|' << game.num_players << '|' << game.starting_stack << '|' << game.small_blind << '|' << game.big_blind << '|' << game.bomb_ante << '|' << menu.fingerprint();
    for (int r = 0; r < kNumStreets; ++r) key << '|' << counts[r];
    std::lock_guard<std::mutex> lock(mutex);
    if (auto existing = opened[key.str()].lock()) return existing;
    auto blueprint = BlueprintFile::open(path, game, menu, counts, error);
    if (!blueprint) return nullptr;
    auto shared = std::make_shared<const BlueprintFile>(std::move(*blueprint));
    opened[key.str()] = shared;
    return shared;
}

// Holds the rounds an engine plays from its trained strategy in memory:
// reads them in now, on a thread of its own, and goes over them every 20
// seconds for as long as the program runs, so that the system does not drop
// them again while larger files are being read. After the machine starts
// nothing of a mapped file is in memory, and the first hands' ranges waited
// on the disk for most of a decision's time.
void keep_in_memory(std::shared_ptr<const BlueprintFile> blueprint, int last_street, std::string name) {
    std::thread([blueprint = std::move(blueprint), last_street, name = std::move(name)] {
        const auto start = std::chrono::steady_clock::now();
        const size_t bytes = blueprint->preload(last_street, true);
        std::fprintf(stderr, "%s: %zu MB of the trained strategy read into memory in %.1f s\n", name.c_str(), bytes >> 20,
                     std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        for (;;) {
            std::this_thread::sleep_for(std::chrono::seconds(20));
            blueprint->preload(last_street, false);
        }
    }).detach();
}

}  // namespace

std::unique_ptr<Engine> Engine::load(const std::string& engines_directory, const std::string& name, std::string* error) {
    const std::string path = engines_directory + "/" + name + "/engine.txt";
    std::ifstream in(path);
    if (!in) {
        if (error) *error = "no engine description at " + path;
        return nullptr;
    }
    std::unique_ptr<Engine> engine(new Engine());
    engine->name_ = name;
    std::string menu_path, tables, blueprint_path, turn_menu_path, river_menu_path, search_menu_path, many_menu_path, line;
    bool preload = false;
    while (std::getline(in, line)) {
        std::istringstream words(line.substr(0, line.find('#')));
        std::string key, value;
        if (!(words >> key >> value)) continue;
        if (key == "players") engine->game_.num_players = std::stoi(value);
        else if (key == "stack") engine->game_.starting_stack = std::stoi(value);
        else if (key == "small_blind") engine->game_.small_blind = std::stoi(value);
        else if (key == "big_blind") engine->game_.big_blind = std::stoi(value);
        else if (key == "bomb_ante") engine->game_.bomb_ante = std::stoi(value);
        else if (key == "menu") menu_path = value;
        else if (key == "tables") tables = value;
        else if (key == "blueprint") blueprint_path = value;
        else if (key == "preload") preload = value == "yes";
        else if (key == "search") engine->search_.first_street = value == "flop" ? 1 : value == "turn" ? 2 : value == "river" ? 3 : kNumStreets;
        else if (key == "search_menu") search_menu_path = value;
        else if (key == "search_many_menu") many_menu_path = value;
        else if (key == "search_adaptive") engine->search_.adaptive = value == "yes";
        else if (key == "search_adaptive_stretch") engine->search_.adaptive_stretch = std::stod(value);
        else if (key == "search_max_seconds") engine->search_.adaptive_max_seconds = std::stod(value);
        else if (key == "search_stable_checks") engine->search_.stable_checks = std::stoi(value);
        else if (key == "search_adaptive_growth") engine->search_.adaptive_growth = std::stod(value);
        else if (key == "search_exploitable_below") engine->search_.exploitable_below = std::stod(value);
        else if (key == "search_min_seconds") engine->search_.min_seconds = std::stod(value);
        else if (key == "search_stable_within") engine->search_.stable_within = std::stod(value);
        else if (key == "search_big_pot_bb") engine->search_.big_pot_bb = std::stod(value);
        else if (key == "search_sampled_threads") engine->search_.sampled_threads = std::stoi(value);
        else if (key == "search_turn_threads") engine->search_.turn_threads = std::stoi(value);
        else if (key == "search_ranges") engine->search_.blueprint_opponent_ranges = value == "blueprint";
        else if (key == "search_buckets") engine->search_.own_buckets = std::stoi(value);
        else if (key == "search_solver") engine->search_.whole_ranges = value != "sampled";
        else if (key == "search_flop_many") engine->search_.flop_depth_limit = value != "end";
        else if (key == "search_vector_seconds") engine->search_.vector_seconds = std::stod(value);
        else if (key == "search_vector_passes") engine->search_.vector_passes = std::stoll(value);
        else if (key == "search_seconds") engine->search_.multi_seconds = std::stod(value);
        else if (key == "search_passes") engine->search_.multi_passes = std::stoll(value);
        else if (key == "search_preflop") engine->search_.search_preflop = value == "yes";
        else if (key == "search_preflop_max_players") engine->search_.preflop_max_players = std::stoi(value);
        else if (key == "search_preflop_min_passes") engine->search_.preflop_min_passes = std::stoll(value);
        else if (key == "search_off_tree") engine->search_.search_off_tree = value == "yes";
        else if (key == "search_off_tree_ratio") engine->search_.off_tree_ratio = std::stod(value);
        else if (key == "search_off_tree_all_in") engine->search_.off_tree_all_in = value == "yes";
        else if (key == "search_play") engine->search_.play_final = value != "average";
        else if (key == "search_tremble") engine->search_.tremble = std::stod(value);
        else if (key == "search_exact_two_players") engine->search_.exact_two_players = value != "no";
        else if (key == "search_turn_menu") turn_menu_path = value;
        else if (key == "search_river_menu") river_menu_path = value;
        else if (key == "search_turn_seconds") engine->search_.turn_seconds = std::stod(value);
        else if (key == "search_river_seconds") engine->search_.river_seconds = std::stod(value);
        else if (key == "search_threads") engine->search_.threads = std::stoi(value);
        else if (key == "search_turn_iterations") engine->search_.turn_iterations = std::stoi(value);
        else if (key == "search_river_iterations") engine->search_.river_iterations = std::stoi(value);
        else {
            if (error) *error = path + ": unknown setting '" + key + "'";
            return nullptr;
        }
    }
    engine->menu_ = BetMenu::load(menu_path, error);
    if (!engine->menu_) return nullptr;
    engine->buckets_ = CardAbstraction::load(tables, error);
    if (!engine->buckets_) return nullptr;
    int counts[kNumStreets];
    for (int r = 0; r < kNumStreets; ++r) counts[r] = engine->buckets_->num_buckets(r);
    engine->blueprint_ = shared_blueprint(blueprint_path, engine->game_, *engine->menu_, counts, error);
    if (!engine->blueprint_) return nullptr;
    // The rounds played from the trained strategy are those before the
    // first one this engine always searches.
    if (preload) keep_in_memory(engine->blueprint_, std::min(engine->search_.first_street, kNumStreets) - 1, name);
    if (engine->searches()) {
        // The exact solver's menus (two players left, turn and river) and the
        // sampled solver's (everything else). An engine for more than two
        // players needs the second; either may be given alone for two.
        if (!turn_menu_path.empty() || !river_menu_path.empty()) {
            engine->turn_menu_ = BetMenu::load(turn_menu_path, error);
            if (!engine->turn_menu_) return nullptr;
            engine->river_menu_ = BetMenu::load(river_menu_path, error);
            if (!engine->river_menu_) return nullptr;
            engine->search_.turn_menu = &*engine->turn_menu_;
            engine->search_.river_menu = &*engine->river_menu_;
        }
        if (!search_menu_path.empty()) {
            engine->search_menu_ = BetMenu::load(search_menu_path, error);
            if (!engine->search_menu_) return nullptr;
            engine->search_.multi_menu = &*engine->search_menu_;
        }
        if (!many_menu_path.empty()) {
            engine->many_menu_ = BetMenu::load(many_menu_path, error);
            if (!engine->many_menu_) return nullptr;
            engine->search_.many_menu = &*engine->many_menu_;
        }
        if (!engine->search_.multi_menu && (engine->game_.num_players != 2 || !engine->search_.turn_menu || engine->search_.first_street < 2)) {
            if (error) *error = path + ": this search needs search_menu (only two players from the turn can do without)";
            return nullptr;
        }
    }
    return engine;
}

Action Engine::decide(const DecisionRequest& request) {
    const auto arrived = std::chrono::steady_clock::now();
    const auto key = std::make_pair(request.table, request.table_seat);
    if (sessions_.size() >= kMaxSessions && !sessions_.count(key)) {
        auto oldest = sessions_.begin();
        for (auto it = sessions_.begin(); it != sessions_.end(); ++it) {
            if (it->second.last_used < oldest->second.last_used) oldest = it;
        }
        sessions_.erase(oldest);
    }
    Session& session = sessions_[key];
    session.last_used = ++clock_;
    // The same hand further on: same number, stacks and cards, and everything
    // seen so far is how the request's history and board begin.
    const auto same = [](Action a, Action b) { return a.type == b.type && a.raise_to == b.raise_to; };
    const bool continues = session.hand && session.hand_number == request.hand_number && session.stacks == request.stacks &&
                           session.position == request.position && session.table.num_players == request.game.num_players &&
                           session.table.starting_stack == request.game.starting_stack &&
                           session.table.small_blind == request.game.small_blind && session.table.big_blind == request.game.big_blind &&
                           session.table.bomb_ante == request.game.bomb_ante &&
                           session.hole == request.hole && session.seen.size() <= request.history.size() &&
                           session.board.size() <= request.board.size() &&
                           std::equal(session.seen.begin(), session.seen.end(), request.history.begin(), same) &&
                           std::equal(session.board.begin(), session.board.end(), request.board.begin());
    if (!continues) {
        GameConfig table = request.game;
        session.player.emplace(game_, table, *menu_, *buckets_, *blueprint_);
        session.hand.emplace(*session.player, *buckets_, *blueprint_, search_, request.stacks);
        session.hand_number = request.hand_number;
        session.stacks = request.stacks;
        session.table = request.game;
        session.position = request.position;
        session.hole = request.hole;
        session.seen.clear();
        // Without a hand number, two hands with the same cards and stacks
        // would otherwise draw the same random numbers and always play alike.
        session.salt = request.numbered ? 0 : (static_cast<uint64_t>(std::random_device{}()) << 32) ^ std::random_device{}();
    }
    // The same choices are made again if a numbered hand is replayed from its start.
    Rng rng(seed_ ^ request.hand_number * 0x9E3779B97F4A7C15ull ^ request.table * 0xC2B2AE3D27D4EB4Full ^ session.salt,
            static_cast<uint64_t>(request.table_seat) * 1000 + request.history.size());
    session.board = request.board;
    while (session.seen.size() < request.history.size()) {
        const Action next = request.history[session.seen.size()];
        session.hand->observe(next, request.board.data(), rng);
        session.seen.push_back(next);
    }
    const int before = session.hand->solves();
    if (request.think_ms > 0) {
        ThinkBudget budget;
        budget.least = request.think_min_ms / 1000.0;
        budget.usual = request.think_ms / 1000.0;
        budget.bank = std::max(request.think_ms, request.think_bank_ms) / 1000.0;
        budget.started = arrived;
        session.hand->set_budget(budget);
    }
    // The action is drawn from a stream of its own. A client asks for a
    // decision again when the answer is slow, and the draw used to come from
    // the stream that reading the actions before it also draws from, which
    // happens only the first time a request brings them: the second request
    // then drew a different number and could play a different action.
    Rng draw(seed_ ^ request.hand_number * 0x9E3779B97F4A7C15ull ^ request.table * 0xC2B2AE3D27D4EB4Full ^ session.salt,
             (1ull << 40) + static_cast<uint64_t>(request.table_seat) * 1000 + request.history.size());
    const Action action = session.hand->decide(request.hole.data(), request.board.data(), draw);
    last_think_ = session.hand->last_think();
    solves_ += session.hand->solves() - before;
    last_on_tree_ = session.hand->on_tree();
    last_policy_ = session.hand->last_policy();
    return action;
}

SearchHand Engine::new_hand(const GameConfig& table, const std::vector<int>& stacks) {
    players_.push_back(std::make_unique<BlueprintPlayer>(game_, table, *menu_, *buckets_, *blueprint_));
    return SearchHand(*players_.back(), *buckets_, *blueprint_, search_, stacks);
}

Engine* EngineStore::get(const std::string& name, std::string* error) {
    auto found = engines_.find(name);
    if (found == engines_.end()) {
        auto engine = Engine::load(directory_, name, error);
        if (!engine) return nullptr;
        found = engines_.emplace(name, std::move(engine)).first;
    }
    return found->second.get();
}

}  // namespace poker
