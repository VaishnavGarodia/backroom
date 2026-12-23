#pragma once

// Weighted k-means over rows of small integers, with either squared Euclidean
// distance or the sum of absolute differences (which, on the running-total
// histograms of features.h, is the earth mover's distance). Centers are the
// weighted mean of their rows in both cases, as in Johanson et al. 2013.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

#include "abstraction/parallel.h"
#include "core/rng.h"

namespace poker {

enum class Metric { kSquaredEuclidean, kAbsolute };

struct KMeansOptions {
    int clusters = 200;
    Metric metric = Metric::kAbsolute;
    int max_iterations = 100;
    double tolerance = 1e-4;  // stop when the cost improves by less than this fraction
    int restarts = 1;         // keep the lowest-cost of this many runs
    size_t seeding_sample = 200000;  // rows the initial centers are picked from
    size_t training_sample = 0;      // cluster on this many random rows; 0 = all
    uint64_t seed = 1;
    int threads = 1;
};

struct KMeansResult {
    std::vector<float> centers;       // clusters * dim
    std::vector<uint16_t> assignment;  // one cluster per row (clusters <= 65,536)
    double cost = 0;                  // weighted mean distance to the assigned center, over all rows
    int iterations = 0;
};

namespace detail {

inline float distance(const float* a, const float* b, int dim, Metric metric) {
    float sum = 0;
    if (metric == Metric::kAbsolute) {
        for (int d = 0; d < dim; ++d) sum += std::fabs(a[d] - b[d]);
    } else {
        for (int d = 0; d < dim; ++d) sum += (a[d] - b[d]) * (a[d] - b[d]);
    }
    return sum;
}

// Assigns every listed row to its nearest center. Returns the weighted mean
// distance and, if `sums` is given, accumulates each cluster's weighted sum.
template <class T>
double assign(const T* rows, const uint8_t* weight, const std::vector<size_t>* subset, size_t n, int dim,
              const std::vector<float>& centers, int clusters, Metric metric, int threads, uint16_t* assignment,
              std::vector<double>* sums, std::vector<double>* mass) {
    struct Local {
        double cost = 0, weight = 0;
        std::vector<double> sums, mass;
    };
    std::vector<Local> locals(static_cast<size_t>(threads));
    for (auto& local : locals) {
        if (sums) local.sums.assign(static_cast<size_t>(clusters) * static_cast<size_t>(dim), 0.0);
        local.mass.assign(static_cast<size_t>(clusters), 0.0);
    }
    parallel_for(n, threads, 4096, [&](size_t begin, size_t end, int thread) {
        Local& local = locals[static_cast<size_t>(thread)];
        float row[64];
        for (size_t i = begin; i < end; ++i) {
            const size_t r = subset ? (*subset)[i] : i;
            for (int d = 0; d < dim; ++d) row[d] = static_cast<float>(rows[r * static_cast<size_t>(dim) + static_cast<size_t>(d)]);
            int best = 0;
            float best_distance = std::numeric_limits<float>::max();
            for (int c = 0; c < clusters; ++c) {
                const float dist = distance(row, &centers[static_cast<size_t>(c) * static_cast<size_t>(dim)], dim, metric);
                if (dist < best_distance) best = c, best_distance = dist;
            }
            if (assignment) assignment[i] = static_cast<uint16_t>(best);
            const double w = weight[r];
            local.cost += w * best_distance;
            local.weight += w;
            local.mass[static_cast<size_t>(best)] += w;
            if (sums) {
                double* sum = &local.sums[static_cast<size_t>(best) * static_cast<size_t>(dim)];
                for (int d = 0; d < dim; ++d) sum[d] += w * row[d];
            }
        }
    });
    double cost = 0, total = 0;
    if (sums) sums->assign(static_cast<size_t>(clusters) * static_cast<size_t>(dim), 0.0);
    if (mass) mass->assign(static_cast<size_t>(clusters), 0.0);
    for (const auto& local : locals) {
        cost += local.cost;
        total += local.weight;
        if (sums) for (size_t i = 0; i < sums->size(); ++i) (*sums)[i] += local.sums[i];
        if (mass) for (size_t i = 0; i < mass->size(); ++i) (*mass)[i] += local.mass[i];
    }
    return cost / total;
}

}  // namespace detail

// `rows` holds n rows of `dim` values; `weight[i]` is how much row i counts.
template <class T>
KMeansResult kmeans(const T* rows, const uint8_t* weight, size_t n, int dim, const KMeansOptions& options) {
    const int k = options.clusters;
    const auto at = [&](size_t r, float* out) {
        for (int d = 0; d < dim; ++d) out[d] = static_cast<float>(rows[r * static_cast<size_t>(dim) + static_cast<size_t>(d)]);
    };
    KMeansResult best;
    best.cost = std::numeric_limits<double>::max();

    for (int restart = 0; restart < options.restarts; ++restart) {
        Rng rng(options.seed, static_cast<uint64_t>(restart));
        const auto random_row = [&] { return static_cast<size_t>(rng.next() % n); };

        // The rows this run is trained on.
        std::vector<size_t> training;
        const bool sampled = options.training_sample > 0 && options.training_sample < n;
        if (sampled) {
            training.resize(options.training_sample);
            for (auto& r : training) r = random_row();
        }
        const size_t training_size = sampled ? training.size() : n;

        // k-means++ on a random sample: each new center is a row picked with
        // probability proportional to its weight times its squared distance
        // from the centers chosen so far.
        const size_t seeds = std::min(options.seeding_sample, training_size);
        std::vector<size_t> sample(seeds);
        for (auto& r : sample) r = sampled ? training[rng.next() % training.size()] : random_row();
        std::vector<float> centers(static_cast<size_t>(k) * static_cast<size_t>(dim));
        std::vector<double> nearest(seeds, std::numeric_limits<double>::max());
        float row[64];
        at(sample[rng.next() % seeds], centers.data());
        for (int c = 1; c < k; ++c) {
            const float* latest = &centers[static_cast<size_t>(c - 1) * static_cast<size_t>(dim)];
            double total = 0;
            for (size_t i = 0; i < seeds; ++i) {
                at(sample[i], row);
                const double dist = detail::distance(row, latest, dim, options.metric);
                nearest[i] = std::min(nearest[i], options.metric == Metric::kAbsolute ? dist * dist : dist);
                total += weight[sample[i]] * nearest[i];
            }
            double pick = rng.uniform() * total;
            size_t chosen = seeds - 1;
            for (size_t i = 0; i < seeds; ++i) {
                if ((pick -= weight[sample[i]] * nearest[i]) < 0) {
                    chosen = i;
                    break;
                }
            }
            at(sample[chosen], &centers[static_cast<size_t>(c) * static_cast<size_t>(dim)]);
        }

        // Lloyd's iterations. With absolute distance the mean is not the
        // exact minimizer, and an emptied cluster is restarted from a random
        // row, so the cost can rise now and then. Keep the best centers seen
        // and stop once three iterations in a row fail to improve on them.
        std::vector<double> sums, mass;
        std::vector<float> best_centers = centers;
        double best_cost = std::numeric_limits<double>::max();
        int iteration = 0, stale = 0;
        while (iteration < options.max_iterations && stale < 3) {
            ++iteration;
            // `cost` is that of the centers going into this iteration.
            const double cost = detail::assign(rows, weight, sampled ? &training : nullptr, training_size, dim, centers,
                                               k, options.metric, options.threads, nullptr, &sums, &mass);
            if (best_cost - cost > options.tolerance * cost) {
                stale = 0;
            } else {
                ++stale;
            }
            if (cost < best_cost) {
                best_cost = cost;
                best_centers = centers;
            }
            for (int c = 0; c < k; ++c) {
                float* center = &centers[static_cast<size_t>(c) * static_cast<size_t>(dim)];
                if (mass[static_cast<size_t>(c)] > 0) {
                    for (int d = 0; d < dim; ++d) {
                        center[d] = static_cast<float>(sums[static_cast<size_t>(c) * static_cast<size_t>(dim) + static_cast<size_t>(d)] / mass[static_cast<size_t>(c)]);
                    }
                } else {
                    at(sampled ? training[rng.next() % training.size()] : random_row(), center);
                }
            }
        }
        centers = std::move(best_centers);

        KMeansResult result;
        result.assignment.resize(n);
        result.cost = detail::assign<T>(rows, weight, nullptr, n, dim, centers, k, options.metric, options.threads,
                                        result.assignment.data(), nullptr, nullptr);
        result.centers = std::move(centers);
        result.iterations = iteration;
        if (result.cost < best.cost) best = std::move(result);
    }
    return best;
}

}  // namespace poker
