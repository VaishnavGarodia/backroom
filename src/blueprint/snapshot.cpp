#include "blueprint/snapshot.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace poker {

namespace {

constexpr char kMagic[8] = {'P', 'K', 'S', 'N', 'A', 'P', '0', '1'};

struct Header {
    char magic[8];
    uint32_t snapshots;
    uint32_t reserved;
};

size_t entries_of(const BlueprintTrainer& trainer, const DecisionNode* node) {
    return static_cast<size_t>(trainer.buckets().num_buckets(node->street)) * node->num_actions;
}

int kind_of(const Node* node) { return !node ? 0 : node->terminal ? 2 : 1; }

}  // namespace

bool add_snapshot(const BlueprintTrainer& trainer, const std::string& path, std::string* error) {
    std::FILE* in = std::fopen(path.c_str(), "rb");
    Header header{};
    if (in && (std::fread(&header, sizeof header, 1, in) != 1 || std::memcmp(header.magic, kMagic, sizeof kMagic) != 0)) {
        std::fclose(in);
        if (error) *error = path + " is not a snapshot file";
        return false;
    }
    const uint32_t before = in ? header.snapshots : 0;
    const std::string temporary = path + ".tmp";
    std::FILE* out = std::fopen(temporary.c_str(), "wb");
    if (!out) {
        if (in) std::fclose(in);
        if (error) *error = "cannot write " + temporary;
        return false;
    }
    std::memcpy(header.magic, kMagic, sizeof kMagic);
    header.snapshots = before + 1;
    bool ok = std::fwrite(&header, sizeof header, 1, out) == 1;

    std::vector<uint16_t> sums;
    double sigma[16];
    // Walks the live tree and the old file together. `in_file` says whether
    // the old file has this node.
    auto merge = [&](auto&& self, const DecisionNode* node, bool in_file) -> void {
        const int n = node->num_actions;
        if (!node->average) {  // a round with no average strategy of its own
            const size_t entries = entries_of(trainer, node);
            sums.resize(entries);
            if (in_file) {
                ok = ok && std::fread(sums.data(), sizeof(uint16_t), entries, in) == entries;
            } else {
                std::fill(sums.begin(), sums.end(), static_cast<uint16_t>(before * std::lround(255.0 / n)));
            }
            for (int bucket = 0; bucket < trainer.buckets().num_buckets(node->street); ++bucket) {
                trainer.current_strategy(node, bucket, sigma);
                for (int a = 0; a < n; ++a) {
                    sums[static_cast<size_t>(bucket * n + a)] += static_cast<uint16_t>(std::lround(sigma[a] * 255));
                }
            }
            ok = ok && std::fwrite(sums.data(), sizeof(uint16_t), entries, out) == entries;
        }
        for (int a = 0; ok && a < n; ++a) {
            const int old_kind = in_file ? std::fgetc(in) : 0;
            const Node* next = BlueprintTrainer::child(node, a);
            // The tree only grows, so anything in the old file must still be here.
            if (old_kind == EOF || (old_kind != 0 && old_kind != kind_of(next))) {
                ok = false;
                return;
            }
            std::fputc(kind_of(next), out);
            if (kind_of(next) == 1) self(self, BlueprintTrainer::as_decision(next), old_kind == 1);
        }
    };
    merge(merge, trainer.root(), in != nullptr);
    if (in) std::fclose(in);
    ok = std::fclose(out) == 0 && ok;
    ok = ok && std::rename(temporary.c_str(), path.c_str()) == 0;
    if (!ok && error) *error = "failed while adding a snapshot to " + path;
    return ok;
}

std::optional<SnapshotAverage> SnapshotAverage::load(const BlueprintTrainer& trainer, const std::string& path, std::string* error) {
    std::FILE* in = std::fopen(path.c_str(), "rb");
    Header header{};
    if (!in || std::fread(&header, sizeof header, 1, in) != 1 || std::memcmp(header.magic, kMagic, sizeof kMagic) != 0) {
        if (in) std::fclose(in);
        if (error) *error = "cannot read snapshot file " + path;
        return std::nullopt;
    }
    SnapshotAverage average;
    average.count_ = static_cast<int>(header.snapshots);
    bool ok = true;
    auto read = [&](auto&& self, const DecisionNode* node) -> void {
        if (!node->average) {  // a round with no average strategy of its own
            std::vector<uint16_t>& sums = average.sums_[node];
            sums.resize(entries_of(trainer, node));
            ok = ok && std::fread(sums.data(), sizeof(uint16_t), sums.size(), in) == sums.size();
        }
        for (int a = 0; ok && a < node->num_actions; ++a) {
            const int kind = std::fgetc(in);
            const Node* next = BlueprintTrainer::child(node, a);
            if (kind == EOF || (kind != 0 && kind != kind_of(next))) {
                ok = false;
                return;
            }
            if (kind == 1) self(self, BlueprintTrainer::as_decision(next));
        }
    };
    read(read, trainer.root());
    std::fclose(in);
    if (!ok) {
        if (error) *error = path + " does not match this checkpoint (it must come from the same run, no later than the checkpoint)";
        return std::nullopt;
    }
    return average;
}

bool SnapshotAverage::strategy(const DecisionNode* node, int bucket, double* sigma) const {
    const auto found = sums_.find(node);
    if (found == sums_.end()) return false;
    const uint16_t* row = found->second.data() + static_cast<size_t>(bucket) * node->num_actions;
    double sum = 0;
    for (int a = 0; a < node->num_actions; ++a) sum += row[a];
    if (sum <= 0) return false;
    for (int a = 0; a < node->num_actions; ++a) sigma[a] = row[a] / sum;
    return true;
}

}  // namespace poker
