#include "core/rng.h"
#include "test.h"

using poker::Rng;

TEST(splitmix64_matches_reference_vector) {
    uint64_t state = 0;
    CHECK(poker::splitmix64(state) == 0xE220A8397B1DCDAFULL);
}

TEST(rng_same_seed_same_sequence) {
    Rng a(42), b(42);
    for (int i = 0; i < 1000; ++i) CHECK(a.next() == b.next());
}

TEST(rng_different_streams_differ) {
    Rng a(42, 0), b(42, 1);
    int same = 0;
    for (int i = 0; i < 1000; ++i) same += a.next() == b.next();
    CHECK(same == 0);
}

TEST(rng_below_stays_in_range_and_covers_it) {
    Rng r(7);
    int counts[52] = {};
    for (int i = 0; i < 520000; ++i) {
        const uint32_t v = r.below(52);
        CHECK(v < 52);
        ++counts[v];
    }
    // Each card expected 10,000 times; allow a generous 5% band.
    for (int c : counts) CHECK(c > 9500 && c < 10500);
}

TEST(rng_uniform_is_in_unit_interval) {
    Rng r(9);
    double sum = 0;
    for (int i = 0; i < 100000; ++i) {
        const double u = r.uniform();
        CHECK(u >= 0.0 && u < 1.0);
        sum += u;
    }
    CHECK(sum / 100000 > 0.49 && sum / 100000 < 0.51);
}
