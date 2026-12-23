#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include "io/hand_log.h"
#include "test.h"

using namespace poker;

namespace {

bool replays_to_logged_payoffs(const std::string& line) {
    std::string error;
    const auto hand = parse_logged_hand(line, &error);
    if (!hand) return false;
    const auto payoffs = replay_logged_hand(*hand, GameConfig{}, &error);
    if (!payoffs) return false;
    for (size_t i = 0; i < payoffs->size(); ++i) {
        if (std::fabs((*payoffs)[i] - hand->payoffs[i]) > 1e-6) return false;
    }
    return true;
}

}  // namespace

TEST(log_parses_the_readme_example) {
    std::string error;
    const auto hand = parse_logged_hand(
        "STATE:7:fr225fffc/cr475c/cr1225c/cc:5hJc|Jd9h|6s5c|Ah7h|2s2d|3hTs/3sJh2h/Tc/Ks:"
        "-50|1275|0|-1225|0|0:Gogo|Budd|Eddie|Bill|Pluribus|MrWhite",
        &error);
    CHECK(hand.has_value());
    CHECK(hand->index == 7);
    CHECK(hand->hole.size() == 6 && hand->board.size() == 5);
    CHECK(hand->hole[0][0] == *parse_card("5h") && hand->hole[5][1] == *parse_card("Ts"));
    CHECK(hand->board[4] == *parse_card("Ks"));
    CHECK(hand->payoffs[1] == 1275 && hand->names[4] == "Pluribus");
}

TEST(log_replays_sample_hands) {
    // A showdown, a preflop walk-through, an all-in with empty later rounds,
    // and a split pot with half-chip payoffs.
    CHECK(replays_to_logged_payoffs(
        "STATE:7:fr225fffc/cr475c/cr1225c/cc:5hJc|Jd9h|6s5c|Ah7h|2s2d|3hTs/3sJh2h/Tc/Ks:"
        "-50|1275|0|-1225|0|0:Gogo|Budd|Eddie|Bill|Pluribus|MrWhite"));
    CHECK(replays_to_logged_payoffs(
        "STATE:5:r250fffff:2cAc|8h2s|KcJd|Js7s|6cAh|Ad5c:-50|-100|150|0|0|0:"
        "Pluribus|MrBlue|MrBlonde|MrWhite|MrPink|MrBrown"));
    CHECK(replays_to_logged_payoffs(
        "STATE:75:fffr225fr1100r2558r6655r10000c///:4s6d|KsKh|Jh5h|9dQc|4hJs|QsQh/5dKdTh/Ac/7d:"
        "-50|10050|0|0|0|-10000:MrPink|MrOrange|Pluribus|MrBlue|MrBlonde|MrWhite"));
    CHECK(replays_to_logged_payoffs(
        "STATE:0:ffr225fcc/ccc/ccc/ccr562cf:2cAc|9sTc|4c6s|Ks2d|6dAd|Jh5d/Qs9c4s/As/8d:"
        "112.5|-225|0|0|112.5|0:MrBlue|MrBlonde|MrWhite|MrPink|MrBrown|Pluribus"));
}

TEST(log_rejects_malformed_and_illegal_hands) {
    std::string error;
    CHECK(!parse_logged_hand("NOPE:1:f:AsKs:0:x", &error));
    CHECK(!parse_logged_hand("STATE:1:f:AsK|2c2d:0|0:a|b", &error));

    // A raise below the minimum must be refused by the engine.
    const auto hand = parse_logged_hand(
        "STATE:1:r150fffff:2cAc|8h2s|KcJd|Js7s|6cAh|Ad5c:-50|-100|150|0|0|0:a|b|c|d|e|f", &error);
    CHECK(hand.has_value());
    CHECK(!replay_logged_hand(*hand, GameConfig{}, &error));
}

TEST(log_replays_all_published_hands_when_present) {
    // The full archive is not in git (see docs/papers.md); skip when absent.
    const std::string dir = "data/5H1AI_logs";
    if (!std::filesystem::is_directory(dir)) {
        std::printf("    skipped: %s not found\n", dir.c_str());
        return;
    }
    long hands = 0, failures = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        if (entry.path().extension() != ".log") continue;
        std::ifstream in(entry.path());
        std::string line;
        while (std::getline(in, line)) {
            if (line.rfind("STATE", 0) != 0) continue;
            ++hands;
            failures += !replays_to_logged_payoffs(line);
        }
    }
    CHECK(hands == 10000);
    CHECK(failures == 0);
}
