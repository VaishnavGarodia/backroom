// Trains the toy games with the Algorithm 1 trainer and prints how far the
// average strategy is from equilibrium as training goes on, one CSV row per
// checkpoint. Used by `make toy-check` and scripts/openspiel_reference.py.
//
//   build/toy_convergence [--games kuhn2,kuhn3,leduc2,leduc3] [--config plain|paper]
//                         [--iterations N] [--seeds N] [--chip N] [--dump-policy DIR]
//
// With --check FILE it instead runs both configurations, compares them with
// the OpenSpiel curves in FILE (reference/openspiel_mccfr.csv), and exits
// non-zero if the check fails.

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "cfr/exact.h"
#include "cfr/mccfr.h"
#include "cfr/toy_settings.h"
#include "games/kuhn.h"
#include "games/leduc.h"

namespace {

using namespace poker;

struct Options {
    std::string games = "kuhn2,kuhn3,leduc2,leduc3";
    std::string config = "plain";
    int64_t iterations = 1000000;
    int seeds = 5;
    int chip = 100;
    std::string dump_dir;
    std::string check_file;
};

// Exploitability and first-player value per (game, config, iteration), one
// entry per seed.
struct Samples {
    std::vector<double> exploitability, value;
};
using Results = std::map<std::string, std::map<std::string, std::map<int64_t, Samples>>>;
Results results;

double geometric_mean(const std::vector<double>& values) {
    double log_sum = 0;
    for (const double v : values) log_sum += std::log(v);
    return std::exp(log_sum / static_cast<double>(values.size()));
}

double mean(const std::vector<double>& values) {
    double sum = 0;
    for (const double v : values) sum += v;
    return sum / static_cast<double>(values.size());
}

// Writes "<infoset label>\t<probabilities>" for every decision point.
template <class Game, class Policy>
void dump_policy(const Game& game, const Policy& policy, const std::string& path) {
    std::ofstream out(path);
    std::set<uint64_t> seen;
    auto walk = [&](auto&& self, const typename Game::State& s) -> void {
        if (game.is_terminal(s)) return;
        if (game.is_chance(s)) {
            for (int k = 0; k < game.num_chance_outcomes(s); ++k) self(self, game.apply_chance(s, k));
            return;
        }
        const int actions = game.num_actions(s);
        if (seen.insert(game.infoset_key(s)).second) {
            double probs[16];
            policy(s, actions, probs);
            out << game.infoset_label(s) << '\t';
            for (int a = 0; a < actions; ++a) out << (a ? " " : "") << probs[a];
            out << '\n';
        }
        for (int a = 0; a < actions; ++a) self(self, game.apply(s, a));
    };
    walk(walk, game.root());
}

template <class Game>
void run(const std::string& name, const Game& game, const Options& options) {
    for (int seed = 1; seed <= options.seeds; ++seed) {
        const MccfrConfig config =
            options.config == "paper" ? toy_paper_config(options.iterations, options.chip) : MccfrConfig::plain();
        MccfrTrainer<Game> trainer(game, config, static_cast<uint64_t>(seed));
        for (const int64_t checkpoint : toy_checkpoints(options.iterations)) {
            trainer.run(checkpoint - trainer.iterations());
            const auto policy = trainer.average_policy();
            const double exploit = exploitability(game, policy);
            const double value = expected_values(game, policy)[0] / game.chips_per_ante();
            Samples& samples = results[name][options.config][checkpoint];
            samples.exploitability.push_back(exploit);
            samples.value.push_back(value);
            if (!options.check_file.empty()) continue;
            std::printf("%s,%s,%d,%lld,%.6f,%.6f,%lld\n", name.c_str(), options.config.c_str(), seed,
                        static_cast<long long>(checkpoint), exploit, value,
                        static_cast<long long>(trainer.pruned_actions()));
            std::fflush(stdout);
        }
        if (!options.dump_dir.empty()) {
            dump_policy(game, trainer.average_policy(),
                        options.dump_dir + "/" + name + "_" + options.config + "_" + std::to_string(seed) + ".tsv");
        }
    }
}

void run_games(const Options& options) {
    const std::string list = "," + options.games + ",";
    if (list.find(",kuhn2,") != std::string::npos) run("kuhn2", Kuhn{2, options.chip}, options);
    if (list.find(",kuhn3,") != std::string::npos) run("kuhn3", Kuhn{3, options.chip}, options);
    if (list.find(",leduc2,") != std::string::npos) run("leduc2", Leduc{2, options.chip}, options);
    if (list.find(",leduc3,") != std::string::npos) run("leduc3", Leduc{3, options.chip}, options);
}

// The check. Passes when:
//  - two-player Kuhn ends within 0.001 of the known value of -1/18;
//  - from 10,000 iterations on, the plain trainer's exploitability is at
//    most twice OpenSpiel's at every checkpoint (lower is fine);
//  - with the paper's schedule (discounting, pruning, integer floor) the
//    final exploitability is also at most twice OpenSpiel's.
// Exploitability is the geometric mean over seeds, in antes.
int check(Options options) {
    std::ifstream in(options.check_file);
    if (!in) return std::fprintf(stderr, "cannot read %s\n", options.check_file.c_str()), 2;
    std::map<std::string, std::map<int64_t, std::vector<double>>> reference;
    std::string line;
    std::getline(in, line);  // header
    while (std::getline(in, line)) {
        std::stringstream fields(line);
        std::string game, config, seed, iteration, value;
        std::getline(fields, game, ','), std::getline(fields, config, ','), std::getline(fields, seed, ',');
        std::getline(fields, iteration, ','), std::getline(fields, value, ',');
        reference[game][std::atoll(iteration.c_str())].push_back(std::atof(value.c_str()));
    }

    for (const char* config : {"plain", "paper"}) {
        options.config = config;
        run_games(options);
    }

    bool ok = true;
    for (const auto& [game, configs] : results) {
        if (!reference[game].count(options.iterations)) {
            std::printf("\n%s: no reference at %lld iterations  <-- FAIL\n", game.c_str(),
                        static_cast<long long>(options.iterations));
            ok = false;
        }
        std::printf("\n%s  (exploitability in antes, geometric mean of %d seeds)\n", game.c_str(), options.seeds);
        std::printf("  %10s %12s %12s %7s %12s %7s\n", "iterations", "OpenSpiel", "plain", "ratio", "paper", "ratio");
        const auto& plain = configs.at("plain");
        const auto& paper = configs.at("paper");
        for (const auto& [iteration, samples] : plain) {
            const auto found = reference[game].find(iteration);
            if (found == reference[game].end()) continue;  // the reference has fewer checkpoints for leduc3
            const double theirs = geometric_mean(found->second);
            const double ours = geometric_mean(samples.exploitability);
            const double scheduled = geometric_mean(paper.at(iteration).exploitability);
            const bool last = iteration == options.iterations;
            const bool plain_ok = iteration < 10000 || ours / theirs < 2;
            const bool paper_ok = !last || scheduled / theirs < 2;
            std::printf("  %10lld %12.5f %12.5f %7.2f %12.5f %7.2f%s\n", static_cast<long long>(iteration), theirs,
                        ours, ours / theirs, scheduled, scheduled / theirs, plain_ok && paper_ok ? "" : "  <-- FAIL");
            ok = ok && plain_ok && paper_ok;
        }
    }

    std::printf("\nkuhn2 value for the first player (known answer %.5f)\n", -1.0 / 18);
    for (const char* config : {"plain", "paper"}) {
        const double value = mean(results["kuhn2"][config][options.iterations].value);
        const bool value_ok = std::fabs(value + 1.0 / 18) < 0.001;
        std::printf("  %-6s %.5f%s\n", config, value, value_ok ? "" : "  <-- FAIL");
        ok = ok && value_ok;
    }
    std::printf("\n%s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--games") options.games = value;
        else if (flag == "--config") options.config = value;
        else if (flag == "--iterations") options.iterations = std::atoll(value.c_str());
        else if (flag == "--seeds") options.seeds = std::atoi(value.c_str());
        else if (flag == "--chip") options.chip = std::atoi(value.c_str());
        else if (flag == "--dump-policy") options.dump_dir = value;
        else if (flag == "--check") options.check_file = value;
        else return std::fprintf(stderr, "unknown flag %s\n", flag.c_str()), 2;
    }
    if (!options.check_file.empty()) return check(options);
    std::printf("game,config,seed,iteration,exploitability,value_player0,pruned_actions\n");
    run_games(options);
    return 0;
}
