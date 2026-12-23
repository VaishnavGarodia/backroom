#include <array>
#include <string_view>

#include "core/hand_eval.h"
#include "core/rng.h"
#include "reference_eval.h"
#include "test.h"

using namespace poker;

namespace {

HandValue eval(std::string_view text) {
    std::array<Card, 7> cards{};
    int n = 0;
    for (size_t i = 0; i + 1 < text.size(); i += 3) cards[n++] = *parse_card(text.substr(i, 2));
    return evaluate(cards.data(), n);
}

}  // namespace

TEST(card_round_trips_through_text) {
    for (int c = 0; c < kNumCards; ++c) {
        const auto parsed = parse_card(card_to_string(static_cast<Card>(c)));
        CHECK(parsed && *parsed == c);
    }
    CHECK(!parse_card("1h"));
    CHECK(!parse_card("Ax"));
    CHECK(!parse_card("A"));
}

TEST(eval_categories) {
    CHECK(category_of(eval("As Ks Qs Js Ts 2d 3c")) == kStraightFlush);
    CHECK(category_of(eval("9h 9s 9d 9c Kd 2s 3s")) == kQuads);
    CHECK(category_of(eval("9h 9s 9d Kc Kd 2s 3s")) == kFullHouse);
    CHECK(category_of(eval("Ah 9h 7h 4h 2h Kd Kc")) == kFlush);
    CHECK(category_of(eval("5h 6s 7d 8c 9d Kd Kc")) == kStraight);
    CHECK(category_of(eval("9h 9s 9d Kc Qd 2s 3s")) == kTrips);
    CHECK(category_of(eval("9h 9s Kd Kc Qd 2s 3s")) == kTwoPair);
    CHECK(category_of(eval("9h 9s Kd Jc Qd 2s 3s")) == kPair);
    CHECK(category_of(eval("9h 7s Kd Jc Qd 2s 3s")) == kHighCard);
}

TEST(eval_wheel_is_the_lowest_straight) {
    CHECK(category_of(eval("Ah 2s 3d 4c 5d Kd Kc")) == kStraight);
    CHECK(eval("Ah 2s 3d 4c 5d Kd Kc") < eval("2s 3d 4c 5d 6h Kd Kc"));
    CHECK(category_of(eval("Ah 2h 3h 4h 5h Kd Kc")) == kStraightFlush);
    CHECK(eval("Ah 2h 3h 4h 5h Kd Kc") < eval("2h 3h 4h 5h 6h Kd Kc"));
}

TEST(eval_tie_breakers) {
    // Kicker decides between equal pairs.
    CHECK(eval("Ah As Kd 7c 5d 3s 2c") > eval("Ad Ac Qd 7h 5s 3h 2d"));
    // Three pairs: the third pair's rank can be the kicker.
    CHECK(eval("Ah As Kd Kc Qd Qs 2c") == eval("Ad Ac Kh Ks Qh 7s 2d"));
    // Two sets of trips make a full house, higher trips on top.
    CHECK(eval("9h 9s 9d 4c 4d 4s Kc") > eval("8h 8s 8d Ac Ad Ks 2c"));
    // Board plays: identical best five cards tie regardless of hole cards.
    CHECK(eval("2h 3d As Ks Qs Js Ts") == eval("4c 5d As Ks Qs Js Ts"));
    // Flush beats a straight on the same cards.
    CHECK(eval("5h 6h 7h 8h Kh 9d 2c") > eval("5s 6d 7h 8h 9c Kd 2c"));
}

TEST(eval_matches_reference_on_random_hands) {
    Rng rng(2024);
    int mismatches = 0;
    for (int trial = 0; trial < 300000; ++trial) {
        std::array<Card, 7> cards{};
        uint64_t used = 0;
        for (int i = 0; i < 7;) {
            const auto c = static_cast<Card>(rng.below(kNumCards));
            if (used >> c & 1) continue;
            used |= 1ull << c;
            cards[i++] = c;
        }
        mismatches += evaluate(cards.data(), 7) != reference::evaluate7(cards);
    }
    CHECK(mismatches == 0);
}

TEST(eval_category_counts_over_all_seven_card_hands) {
    // Known frequencies of the best five-card hand among all C(52,7) deals.
    const long expected[kNumHandCategories] = {23294460, 58627800, 31433400, 6461620, 6180020,
                                               4047644,  3473184,  224848,   41584};
    long counts[kNumHandCategories] = {};
    std::array<Card, 7> c{};
    for (c[0] = 0; c[0] < 52; ++c[0])
    for (c[1] = c[0] + 1; c[1] < 52; ++c[1])
    for (c[2] = c[1] + 1; c[2] < 52; ++c[2])
    for (c[3] = c[2] + 1; c[3] < 52; ++c[3])
    for (c[4] = c[3] + 1; c[4] < 52; ++c[4])
    for (c[5] = c[4] + 1; c[5] < 52; ++c[5])
    for (c[6] = c[5] + 1; c[6] < 52; ++c[6]) ++counts[category_of(evaluate(c.data(), 7))];
    for (uint32_t i = 0; i < kNumHandCategories; ++i) CHECK(counts[i] == expected[i]);
}
