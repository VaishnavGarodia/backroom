#include "blueprint/blueprint_file.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace poker {

namespace {

constexpr char kMagic[8] = {'P', 'K', 'B', 'L', 'U', 'E', '0', '1'};

struct Header {
    char magic[8];
    uint32_t players, stack, small_blind, big_blind;
    uint32_t buckets[kNumStreets];
    uint64_t decisions;
    uint64_t data_bytes;
};

// What the header's small-blind field holds. A bomb pot posts no blinds, so
// for one the field carries the ante with the top bit set; files of ordinary
// games read as before.
uint32_t blind_field(const GameConfig& game) {
    return game.bomb_ante > 0 ? 0x80000000u | static_cast<uint32_t>(game.bomb_ante) : static_cast<uint32_t>(game.small_blind);
}

// Probabilities as bytes that sum to exactly 255, so they can be read back
// without renormalizing surprises.
void quantize(const double* sigma, int n, uint8_t* out) {
    int total = 0, largest = 0;
    for (int a = 0; a < n; ++a) {
        out[a] = static_cast<uint8_t>(std::lround(sigma[a] * 255));
        total += out[a];
        if (sigma[a] > sigma[largest]) largest = a;
    }
    out[largest] = static_cast<uint8_t>(out[largest] + 255 - total);
}

}  // namespace

bool export_blueprint(const BlueprintPolicy& policy, const std::string& path, std::string* error) {
    const BlueprintTrainer& trainer = *policy.trainer;
    std::FILE* out = std::fopen(path.c_str(), "wb");
    if (!out) {
        if (error) *error = "cannot write " + path;
        return false;
    }
    Header header{};
    std::memcpy(header.magic, kMagic, sizeof kMagic);
    header.players = static_cast<uint32_t>(trainer.game().num_players);
    header.stack = static_cast<uint32_t>(trainer.game().starting_stack);
    header.small_blind = blind_field(trainer.game());
    header.big_blind = static_cast<uint32_t>(trainer.game().big_blind);
    for (int r = 0; r < kNumStreets; ++r) header.buckets[r] = static_cast<uint32_t>(trainer.buckets().num_buckets(r));
    bool ok = std::fwrite(&header, sizeof header, 1, out) == 1;

    std::vector<uint8_t> block;
    std::vector<Action> actions;
    // Walks the menu's tree; `node` is the trainer's node for the same
    // sequence, or null where training never went.
    auto walk = [&](auto&& self, const HandState& state, const Node* node) -> void {
        trainer.menu().actions(state, actions);
        const int n = static_cast<int>(actions.size());
        const int buckets = trainer.buckets().num_buckets(state.street());
        block.resize(static_cast<size_t>(buckets) * static_cast<size_t>(n));
        double sigma[16];
        for (int bucket = 0; bucket < buckets; ++bucket) {
            if (node) {
                policy.strategy(BlueprintTrainer::as_decision(node), bucket, sigma);
            } else {
                std::fill(sigma, sigma + n, 1.0 / n);
            }
            quantize(sigma, n, &block[static_cast<size_t>(bucket) * static_cast<size_t>(n)]);
        }
        ok = ok && std::fwrite(block.data(), 1, block.size(), out) == block.size();
        ++header.decisions;
        header.data_bytes += block.size();
        const std::vector<Action> here = actions;
        for (int a = 0; ok && a < n; ++a) {
            HandState next = state;
            next.apply(here[static_cast<size_t>(a)]);
            if (next.is_terminal()) continue;
            self(self, next, node ? BlueprintTrainer::child(BlueprintTrainer::as_decision(node), a) : nullptr);
        }
    };
    walk(walk, HandState(trainer.game()), trainer.root());
    ok = ok && std::fseek(out, 0, SEEK_SET) == 0 && std::fwrite(&header, sizeof header, 1, out) == 1;
    ok = std::fclose(out) == 0 && ok;
    if (!ok && error) *error = "failed while writing " + path;
    return ok;
}

std::optional<BlueprintFile> BlueprintFile::open(const std::string& path, const GameConfig& game, const BetMenu& menu,
                                                 const int bucket_counts[kNumStreets], std::string* error) {
    const auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return std::nullopt;
    };
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return fail("cannot read " + path);
    struct stat info {};
    Header header{};
    if (fstat(fd, &info) != 0 || ::read(fd, &header, sizeof header) != static_cast<ssize_t>(sizeof header) ||
        std::memcmp(header.magic, kMagic, sizeof kMagic) != 0) {
        ::close(fd);
        return fail(path + " is not a blueprint file");
    }
    bool same = header.players == static_cast<uint32_t>(game.num_players) && header.stack == static_cast<uint32_t>(game.starting_stack) &&
                header.small_blind == blind_field(game) && header.big_blind == static_cast<uint32_t>(game.big_blind);
    for (int r = 0; r < kNumStreets; ++r) same = same && header.buckets[r] == static_cast<uint32_t>(bucket_counts[r]);
    if (!same || static_cast<uint64_t>(info.st_size) != sizeof header + header.data_bytes) {
        ::close(fd);
        return fail(path + " was made for a different game or bucket tables");
    }

    BlueprintFile file;
    for (int r = 0; r < kNumStreets; ++r) file.buckets_[r] = static_cast<uint32_t>(bucket_counts[r]);
    // The file says how many decisions there are: take the memory once.
    // Growing to 329 million entries by doubling peaks at twice the size.
    if (header.decisions < (uint64_t{1} << 31)) file.decisions_.reserve(header.decisions);
    std::vector<Action> actions;
    uint64_t offset = 0;
    auto walk = [&](auto&& self, const HandState& state) -> int {
        menu.actions(state, actions);
        const int index = static_cast<int>(file.decisions_.size());
        file.decisions_.emplace_back();
        {
            Decision& d = file.decisions_.back();
            d.offset = offset;
            d.street = static_cast<uint8_t>(state.street());
            d.num_actions = static_cast<uint8_t>(actions.size());
            offset += static_cast<uint64_t>(bucket_counts[state.street()]) * actions.size();
        }
        const std::vector<Action> here = actions;
        for (size_t a = 0; a < here.size(); ++a) {
            HandState next = state;
            next.apply(here[a]);
            const int child = next.is_terminal() ? -1 : self(self, next);
            file.decisions_[static_cast<size_t>(index)].child[a] = child;
        }
        return index;
    };
    walk(walk, HandState(game));
    if (file.decisions_.size() != header.decisions || offset != header.data_bytes) {
        ::close(fd);
        return fail(path + " does not match this bet menu");
    }
    file.mapped_bytes_ = static_cast<size_t>(info.st_size);
    file.mapping_ = mmap(nullptr, file.mapped_bytes_, PROT_READ, MAP_SHARED, fd, 0);
    ::close(fd);
    if (file.mapping_ == MAP_FAILED) return fail("cannot map " + path);
    file.data_ = static_cast<const uint8_t*>(file.mapping_) + sizeof header;
    return file;
}

BlueprintFile::BlueprintFile(BlueprintFile&& other) noexcept
    : decisions_(std::move(other.decisions_)), data_(other.data_), mapped_bytes_(other.mapped_bytes_), mapping_(other.mapping_) {
    std::copy(other.buckets_, other.buckets_ + kNumStreets, buckets_);
    other.mapping_ = nullptr;
}

BlueprintFile::~BlueprintFile() {
    if (mapping_) munmap(mapping_, mapped_bytes_);
}

void BlueprintFile::strategy(const Decision& decision, int bucket, double* sigma) const {
    const uint8_t* row = data_ + decision.offset + static_cast<uint64_t>(bucket) * decision.num_actions;
    for (int a = 0; a < decision.num_actions; ++a) sigma[a] = row[a] / 255.0;
}

size_t BlueprintFile::preload(int last_street, bool ask_ahead) const {
    const uintptr_t page = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    // The pages each wanted block lies on. The first page starts at or
    // before the block and inside the mapping, which begins on a boundary.
    const auto each_block = [&](auto&& visit) {
        size_t bytes = 0;
        for (const Decision& d : decisions_) {
            if (d.street > last_street) continue;
            const size_t length = static_cast<size_t>(buckets_[d.street]) * d.num_actions;
            if (length == 0) continue;
            const uintptr_t begin = reinterpret_cast<uintptr_t>(data_ + d.offset);
            visit(begin & ~(page - 1), begin + length);
            bytes += length;
        }
        return bytes;
    };
    // Ask for every block before waiting for any, so that the reads are
    // all under way together. A disk busy with other reading answers one
    // small request at a time in a tenth of a second or more; waiting block
    // by block, tens of thousands of blocks would take over an hour.
    if (ask_ahead) each_block([](uintptr_t first, uintptr_t end) { madvise(reinterpret_cast<void*>(first), end - first, MADV_WILLNEED); });
    // Reading a byte of each page waits until the page is in, and marks it
    // as in use so that it is the last kind to be dropped.
    unsigned seen = 0;
    const size_t bytes = each_block([&](uintptr_t first, uintptr_t end) {
        for (uintptr_t at = first; at < end; at += page) seen += *reinterpret_cast<const volatile uint8_t*>(at);
    });
    (void)seen;
    return bytes;
}

}  // namespace poker
