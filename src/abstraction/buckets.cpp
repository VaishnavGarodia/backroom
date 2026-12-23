#include "abstraction/buckets.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace poker {

namespace {

// Version 1 files hold one byte per hand (at most 256 buckets); version 2
// holds two. Both are read; version 2 is written.
constexpr char kMagicV1[8] = {'P', 'K', 'B', 'U', 'C', 'K', '0', '1'};
constexpr char kMagic[8] = {'P', 'K', 'B', 'U', 'C', 'K', '0', '2'};

struct Header {
    char magic[8];
    uint32_t round;
    uint32_t num_buckets;
    uint64_t count;
};

}  // namespace

bool BucketTable::save(const std::string& path) const {
    std::ofstream out(path, std::ios::binary);
    Header header{};
    std::memcpy(header.magic, kMagic, sizeof kMagic);
    header.round = static_cast<uint32_t>(round);
    header.num_buckets = static_cast<uint32_t>(num_buckets);
    header.count = bucket.size();
    out.write(reinterpret_cast<const char*>(&header), sizeof header);
    out.write(reinterpret_cast<const char*>(bucket.data()), static_cast<std::streamsize>(bucket.size() * sizeof(uint16_t)));
    return static_cast<bool>(out);
}

std::optional<BucketTable> BucketTable::load(const std::string& path, std::string* error) {
    std::ifstream in(path, std::ios::binary);
    Header header{};
    const bool readable = static_cast<bool>(in.read(reinterpret_cast<char*>(&header), sizeof header));
    const bool v1 = readable && std::memcmp(header.magic, kMagicV1, sizeof kMagicV1) == 0;
    if (!readable || (!v1 && std::memcmp(header.magic, kMagic, sizeof kMagic) != 0)) {
        if (error) *error = "cannot read bucket table " + path;
        return std::nullopt;
    }
    BucketTable table;
    table.round = static_cast<int>(header.round);
    table.num_buckets = static_cast<int>(header.num_buckets);
    table.bucket.resize(header.count);
    bool complete;
    if (v1) {
        std::vector<uint8_t> bytes(header.count);
        complete = static_cast<bool>(in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(header.count)));
        std::copy(bytes.begin(), bytes.end(), table.bucket.begin());
    } else {
        complete = static_cast<bool>(in.read(reinterpret_cast<char*>(table.bucket.data()),
                                             static_cast<std::streamsize>(header.count * sizeof(uint16_t))));
    }
    if (!complete) {
        if (error) *error = "bucket table " + path + " is truncated";
        return std::nullopt;
    }
    return table;
}

CardAbstraction::CardAbstraction() {
    indexers_.emplace_back(std::vector<int>{2});
    for (const int board_cards : {3, 4, 5}) indexers_.emplace_back(std::vector<int>{2, board_cards});
}

std::optional<CardAbstraction> CardAbstraction::load(const std::string& directory, std::string* error) {
    CardAbstraction abstraction;
    for (int round = 1; round < kNumRounds; ++round) {
        const std::string path = directory + "/" + kRoundNames[round] + ".buckets";
        auto table = BucketTable::load(path, error);
        if (!table) return std::nullopt;
        if (table->round != round || table->bucket.size() != abstraction.indexers_[round].size()) {
            if (error) *error = path + " does not match the " + kRoundNames[round] + " round";
            return std::nullopt;
        }
        abstraction.tables_[round] = std::move(*table);
    }
    return abstraction;
}

int CardAbstraction::bucket(int round, const Card* hole, const Card* board) const {
    Card cards[7] = {hole[0], hole[1]};
    for (int i = 0; i < indexers_[round].num_cards() - 2; ++i) cards[2 + i] = board[i];
    const uint64_t index = indexers_[round].index(cards);
    return round == 0 ? static_cast<int>(index) : tables_[round].bucket[index];
}

}  // namespace poker
