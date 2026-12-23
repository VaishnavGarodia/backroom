#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <memory>
#include <string_view>
#include <vector>

#include "abstraction/buckets.h"
#include "abstraction/equity.h"
#include "abstraction/features.h"
#include "abstraction/hand_index.h"
#include "abstraction/kmeans.h"
#include "core/rng.h"
#include "test.h"

using namespace poker;

namespace {

std::vector<Card> cards(std::string_view text) {
    std::vector<Card> out;
    for (size_t i = 0; i + 1 < text.size(); i += 3) out.push_back(*parse_card(text.substr(i, 2)));
    return out;
}

std::vector<Card> random_cards(Rng& rng, int n) {
    std::vector<Card> out;
    uint64_t used = 0;
    while (static_cast<int>(out.size()) < n) {
        const auto c = static_cast<Card>(rng.below(kNumCards));
        if (used >> c & 1) continue;
        used |= 1ull << c;
        out.push_back(c);
    }
    return out;
}

// The hand with its suits relabelled and the cards of each round shuffled.
std::vector<Card> relabel(Rng& rng, const std::vector<Card>& hand, const std::vector<int>& rounds) {
    std::array<int, 4> suit{0, 1, 2, 3};
    for (int i = 3; i > 0; --i) std::swap(suit[i], suit[rng.below(static_cast<uint32_t>(i + 1))]);
    std::vector<Card> out;
    for (const Card c : hand) out.push_back(make_card(rank_of(c), suit[suit_of(c)]));
    size_t begin = 0;
    for (const int n : rounds) {
        for (int i = n - 1; i > 0; --i) std::swap(out[begin + i], out[begin + rng.below(static_cast<uint32_t>(i + 1))]);
        begin += static_cast<size_t>(n);
    }
    return out;
}

// An independent canonical form: the smallest, over all 24 suit relabellings,
// of the hand written with each round sorted.
std::vector<Card> canonical(const std::vector<Card>& hand, const std::vector<int>& rounds) {
    std::array<int, 4> suit{0, 1, 2, 3};
    std::vector<Card> best;
    do {
        std::vector<Card> image;
        for (const Card c : hand) image.push_back(make_card(rank_of(c), suit[suit_of(c)]));
        auto begin = image.begin();
        for (const int n : rounds) {
            std::sort(begin, begin + n);
            begin += n;
        }
        if (best.empty() || image < best) best = image;
    } while (std::next_permutation(suit.begin(), suit.end()));
    return best;
}

}  // namespace

TEST(index_sizes_match_the_supplement) {
    CHECK(HandIndexer({2}).size() == 169);
    CHECK(HandIndexer({2, 3}).size() == 1286792);
    CHECK(HandIndexer({2, 3, 1}).size() == 55190538);
    CHECK(HandIndexer({2, 3, 1, 1}).size() == 2428287420ull);
    // The order-free shapes the bucket tables use.
    CHECK(HandIndexer({2, 4}).size() == 13960050);
    CHECK(HandIndexer({2, 5}).size() == 123156254);
}

TEST(index_preflop_is_the_169_starting_hands) {
    const HandIndexer indexer({2});
    std::map<uint64_t, std::array<int, 3>> seen;  // index -> high rank, low rank, suited
    for (int a = 0; a < kNumCards; ++a) {
        for (int b = a + 1; b < kNumCards; ++b) {
            const Card hand[2] = {static_cast<Card>(a), static_cast<Card>(b)};
            const std::array<int, 3> kind{rank_of(hand[1]), rank_of(hand[0]), suit_of(hand[0]) == suit_of(hand[1])};
            const auto [it, fresh] = seen.emplace(indexer.index(hand), kind);
            CHECK(it->second == kind);
        }
    }
    CHECK(seen.size() == 169 && seen.begin()->first == 0 && seen.rbegin()->first == 168);
}

TEST(index_ignores_suit_names_and_order_within_a_round) {
    Rng rng(11);
    for (const std::vector<int>& rounds : {std::vector<int>{2, 3}, {2, 4}, {2, 5}, {2, 3, 1}, {2, 3, 1, 1}}) {
        const HandIndexer indexer(rounds);
        int wrong = 0;
        for (int trial = 0; trial < 20000; ++trial) {
            const auto hand = random_cards(rng, indexer.num_cards());
            const uint64_t index = indexer.index(hand.data());
            wrong += index >= indexer.size();
            wrong += indexer.index(relabel(rng, hand, rounds).data()) != index;
        }
        CHECK(wrong == 0);
    }
}

TEST(index_tells_the_turn_card_from_the_flop_only_when_asked) {
    const auto a = cards("As Ks Qd 7c 2h 9s"), b = cards("As Ks Qd 7c 9s 2h");
    CHECK(HandIndexer({2, 3, 1}).index(a.data()) != HandIndexer({2, 3, 1}).index(b.data()));
    CHECK(HandIndexer({2, 4}).index(a.data()) == HandIndexer({2, 4}).index(b.data()));
}

TEST(index_is_one_to_one_on_every_flop_hand) {
    // Every index is used, and two hands share one exactly when they are the
    // same up to suits. Checked against the independent canonical form.
    const std::vector<int> rounds{2, 3};
    const HandIndexer indexer(rounds);
    std::vector<uint64_t> owner(indexer.size(), 0);
    long conflicts = 0;
    // Hole cards from a canonical preflop set keep this to a second or two;
    // tools/verify_hand_index.cpp does the full enumeration.
    std::vector<Card> hand(5);
    for (const auto& hole : canonical_boards(2)) {
        hand[0] = hole[0], hand[1] = hole[1];
        for (int c = 0; c < kNumCards; ++c)
        for (int d = c + 1; d < kNumCards; ++d)
        for (int e = d + 1; e < kNumCards; ++e) {
            if (c == hole[0] || c == hole[1] || d == hole[0] || d == hole[1] || e == hole[0] || e == hole[1]) continue;
            hand[2] = static_cast<Card>(c), hand[3] = static_cast<Card>(d), hand[4] = static_cast<Card>(e);
            uint64_t code = 1;
            for (const Card card : canonical(hand, rounds)) code = code * 53 + card;
            uint64_t& slot = owner[indexer.index(hand.data())];
            if (slot == 0) slot = code;
            conflicts += slot != code;
        }
    }
    CHECK(conflicts == 0);
    CHECK(std::count(owner.begin(), owner.end(), 0) == 0);
    std::sort(owner.begin(), owner.end());
    CHECK(std::adjacent_find(owner.begin(), owner.end()) == owner.end());
}

TEST(canonical_board_counts) {
    CHECK(canonical_boards(2).size() == 169);
    CHECK(canonical_boards(3).size() == 1755);
    CHECK(canonical_boards(4).size() == 16432);
}

TEST(opponent_clusters_follow_the_published_table) {
    auto cluster = [](std::string_view hand) {
        const auto c = cards(hand);
        return opponent_cluster(c[0], c[1]) + 1;
    };
    CHECK(cluster("As Ah") == 8 && cluster("8s 8h") == 8 && cluster("7s 7h") == 7 && cluster("2s 2h") == 4);
    CHECK(cluster("As Ks") == 7 && cluster("As Kh") == 7 && cluster("As 2s") == 6 && cluster("Ah 2s") == 6);
    CHECK(cluster("6s 5s") == 3 && cluster("6s 5h") == 1 && cluster("3s 2s") == 1 && cluster("Qs 6s") == 5);
    CHECK(cluster("Qs 6h") == 4 && cluster("Ts 9s") == 5 && cluster("9s 8h") == 3);
    // Every hand is in exactly one cluster, and the cluster sizes add up.
    int total[kOpponentClusters] = {};
    for (int a = 0; a < kNumCards; ++a) {
        for (int b = a + 1; b < kNumCards; ++b) ++total[opponent_cluster(static_cast<Card>(a), static_cast<Card>(b))];
    }
    int sum = 0;
    for (const int n : total) {
        CHECK(n > 0);
        sum += n;
    }
    CHECK(sum == 1326);
}

TEST(river_scores_match_the_direct_count) {
    Rng rng(5);
    auto table = std::make_unique<RiverTable>();
    static uint16_t score[kLiveCards][kLiveCards];
    static float clusters[kLiveCards][kLiveCards][kOpponentClusters];
    int wrong = 0;
    for (int trial = 0; trial < 20; ++trial) {
        const auto board = random_cards(rng, 5);
        fill_river_table(board.data(), *table);
        river_scores(*table, score);
        river_cluster_equity(*table, clusters);
        for (int sample = 0; sample < 40; ++sample) {
            int i = static_cast<int>(rng.below(kLiveCards)), j = static_cast<int>(rng.below(kLiveCards));
            if (i == j) continue;
            if (i > j) std::swap(i, j);
            const Card hole[2] = {table->card[i], table->card[j]};
            wrong += score[i][j] != hand_score(hole, board.data());
            const auto direct = cluster_hand_strength(hole, board.data());
            for (int c = 0; c < kOpponentClusters; ++c) wrong += std::fabs(clusters[i][j][c] - direct[c]) > 1e-5;
        }
    }
    CHECK(wrong == 0);
    // The nuts beat everything; a board that plays ties everything.
    const auto royal = cards("As Ks"), board = cards("Qs Js Ts 2d 3c");
    CHECK(hand_score(royal.data(), board.data()) == kMaxScore);
    const auto low = cards("2c 3d"), broadway = cards("As Kd Qh Jc Ts");
    CHECK(hand_score(low.data(), broadway.data()) == kMaxScore / 2);
}

TEST(equity_histogram_shapes) {
    // A made hand keeps its strength; a draw is either strong or weak.
    const auto set = cards("9s 9h"), dry = cards("9d 5c 2h");
    const auto draw = cards("Js Ts"), wet = cards("9s 8s 2d");
    const auto made = equity_histogram(set.data(), dry.data(), 3);
    const auto drawing = equity_histogram(draw.data(), wet.data(), 3);
    auto total = [](const std::vector<int>& h, int from, int to) {
        int sum = 0;
        for (int k = from; k < to; ++k) sum += h[static_cast<size_t>(k)];
        return sum;
    };
    CHECK(total(made, 0, 50) == 1081 && total(drawing, 0, 50) == 1081);
    CHECK(total(made, 45, 50) > 900 && total(made, 0, 30) == 0);      // nearly always above 90%, never weak
    CHECK(total(drawing, 0, 25) > 250 && total(drawing, 40, 50) > 400);  // split between weak and strong
}

TEST(kmeans_recovers_separated_groups) {
    // Three tight groups on a line, the middle one counted double.
    Rng rng(3);
    std::vector<uint8_t> rows, weight;
    for (int i = 0; i < 3000; ++i) {
        const int group = i % 3;
        rows.push_back(static_cast<uint8_t>(20 + 80 * group + rng.below(5)));
        rows.push_back(static_cast<uint8_t>(200 - 80 * group + rng.below(5)));
        weight.push_back(group == 1 ? 2 : 1);
    }
    for (const Metric metric : {Metric::kAbsolute, Metric::kSquaredEuclidean}) {
        KMeansOptions options;
        options.clusters = 3;
        options.metric = metric;
        options.restarts = 3;
        options.threads = 2;
        const auto result = kmeans(rows.data(), weight.data(), weight.size(), 2, options);
        int mixed = 0;
        for (size_t i = 3; i < weight.size(); ++i) mixed += result.assignment[i] != result.assignment[i % 3];
        CHECK(mixed == 0);
        CHECK(result.assignment[0] != result.assignment[1] && result.assignment[1] != result.assignment[2]);
        CHECK(result.cost < 4.5);
        // Training on a sample still labels every row.
        options.training_sample = 300;
        const auto sampled = kmeans(rows.data(), weight.data(), weight.size(), 2, options);
        mixed = 0;
        for (size_t i = 3; i < weight.size(); ++i) mixed += sampled.assignment[i] != sampled.assignment[i % 3];
        CHECK(mixed == 0);
    }
}

TEST(bucket_table_round_trips_through_a_file) {
    BucketTable table;
    table.round = 2;
    table.num_buckets = 7;
    table.bucket = {0, 6, 3, 3, 1};
    const std::string path = testing::scratch("test.buckets");
    CHECK(table.save(path));
    std::string error;
    const auto loaded = BucketTable::load(path, &error);
    CHECK(loaded && loaded->round == 2 && loaded->num_buckets == 7 && loaded->bucket == table.bucket);
    CHECK(!BucketTable::load(testing::scratch("missing.buckets"), &error) && !error.empty());
}
