// Builds the card-bucket tables: computes the features of every hand on a
// round, clusters them, and writes tables/<round>.buckets plus a readable
// summary of each bucket.
//
//   build/build_buckets --round flop|turn|river [--buckets 200] [--restarts N] [--sample N]
//                       [--seed N] [--threads N] [--out tables]

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <thread>

#include "abstraction/buckets.h"
#include "abstraction/equity.h"
#include "abstraction/features.h"
#include "abstraction/kmeans.h"

namespace {

using namespace poker;
using Clock = std::chrono::steady_clock;

double seconds_since(Clock::time_point start) { return std::chrono::duration<double>(Clock::now() - start).count(); }

struct Options {
    std::string round = "flop";
    std::string out = "tables";
    KMeansOptions kmeans;
};

// Recomputes the features of random hands the slow, direct way and compares
// them with the rows the fast pipeline produced. Returns the mismatches.
template <class T>
int self_check(int round, const Features<T>& features, uint64_t seed) {
    const int board_cards = round + 2;
    const HandIndexer indexer({2, board_cards});
    Rng rng(seed, 99);
    int wrong = 0;
    for (int trial = 0; trial < 300; ++trial) {
        Card cards[7];
        uint64_t used = 0;
        for (int n = 0; n < 2 + board_cards;) {
            const auto c = static_cast<Card>(rng.below(kNumCards));
            if (used >> c & 1) continue;
            used |= 1ull << c;
            cards[n++] = c;
        }
        const T* row = &features.rows[indexer.index(cards) * static_cast<size_t>(features.dim)];
        if (round == 3) {
            const auto direct = cluster_hand_strength(cards, cards + 2);
            for (int c = 0; c < kOpponentClusters; ++c) wrong += row[c] != std::lround(static_cast<float>(direct[static_cast<size_t>(c)]) * 255);
        } else {
            const auto histogram = equity_histogram(cards, cards + 2, board_cards);
            int running = 0;
            for (int k = 0; k < kHistogramBins; ++k) wrong += row[k] != (running += histogram[static_cast<size_t>(k)]);
        }
    }
    return wrong;
}

template <class T>
int run(int round, Features<T> features, Metric metric, double cost_unit, const char* cost_name, Options options,
        double feature_seconds) {
    size_t unset = 0;
    double hands = 0;
    for (const uint8_t w : features.weight) unset += w == 0, hands += w;
    std::printf("%s: %zu distinct hands standing for %.0f real ones, features in %.1f s\n", kRoundNames[round],
                features.size(), hands, feature_seconds);
    if (unset) return std::fprintf(stderr, "%zu hands were never reached\n", unset), 1;
    if (const int wrong = self_check(round, features, options.kmeans.seed)) {
        return std::fprintf(stderr, "self-check failed: %d feature values differ from the direct calculation\n", wrong), 1;
    }
    std::printf("self-check: 300 random hands match the direct calculation\n");

    options.kmeans.metric = metric;
    const auto start = Clock::now();
    const KMeansResult result = kmeans(features.rows.data(), features.weight.data(), features.size(), features.dim, options.kmeans);
    std::printf("clustered into %d buckets in %.1f s (%d iterations on the best of %d runs)\n", options.kmeans.clusters,
                seconds_since(start), result.iterations, options.kmeans.restarts);
    std::printf("mean %s from a hand to its bucket center: %.5f\n", cost_name, result.cost / cost_unit);

    BucketTable table;
    table.round = round;
    table.num_buckets = options.kmeans.clusters;
    table.bucket = result.assignment;
    const std::string path = options.out + "/" + kRoundNames[round] + ".buckets";
    if (!table.save(path)) return std::fprintf(stderr, "cannot write %s\n", path.c_str()), 1;

    // Per bucket: share of all hands, and the first and last feature of its
    // center rescaled to 0..1.
    std::vector<double> mass(static_cast<size_t>(table.num_buckets), 0.0);
    for (size_t i = 0; i < features.size(); ++i) mass[result.assignment[i]] += features.weight[i];
    std::ofstream summary(options.out + "/" + kRoundNames[round] + ".summary.tsv");
    summary << "bucket\tshare_of_hands\tcenter\n";
    double smallest = 1, largest = 0;
    for (int b = 0; b < table.num_buckets; ++b) {
        const double share = mass[static_cast<size_t>(b)] / hands;
        smallest = std::min(smallest, share), largest = std::max(largest, share);
        summary << b << '\t' << share << '\t';
        for (int d = 0; d < features.dim; ++d) {
            summary << (d ? " " : "") << result.centers[static_cast<size_t>(b) * static_cast<size_t>(features.dim) + static_cast<size_t>(d)];
        }
        summary << '\n';
    }
    std::printf("bucket share of hands: smallest %.3f%%, largest %.3f%%\nwrote %s\n", 100 * smallest, 100 * largest, path.c_str());
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    options.kmeans.threads = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--round") options.round = value;
        else if (flag == "--out") options.out = value;
        else if (flag == "--buckets") options.kmeans.clusters = std::atoi(value.c_str());
        else if (flag == "--restarts") options.kmeans.restarts = std::atoi(value.c_str());
        else if (flag == "--sample") options.kmeans.training_sample = static_cast<size_t>(std::atoll(value.c_str()));
        else if (flag == "--seed") options.kmeans.seed = static_cast<uint64_t>(std::atoll(value.c_str()));
        else if (flag == "--threads") options.kmeans.threads = std::atoi(value.c_str());
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    const int threads = options.kmeans.threads;
    const auto start = Clock::now();
    // Earth mover's distance is reported in bins of width 0.02 per hand.
    if (options.round == "flop") {
        auto features = flop_features(threads);
        return run(1, std::move(features), Metric::kAbsolute, 1081.0, "earth mover's distance (bins)", options, seconds_since(start));
    }
    if (options.round == "turn") {
        auto features = turn_features(threads);
        return run(2, std::move(features), Metric::kAbsolute, 46.0, "earth mover's distance (bins)", options, seconds_since(start));
    }
    if (options.round == "river") {
        auto features = river_features(threads);
        return run(3, std::move(features), Metric::kSquaredEuclidean, 255.0 * 255.0, "squared distance", options, seconds_since(start));
    }
    return std::fprintf(stderr, "unknown round %s\n", options.round.c_str()), 2;
}
