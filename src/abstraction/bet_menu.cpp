#include "abstraction/bet_menu.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace poker {

namespace {

constexpr const char* kStreetNames[kNumStreets] = {"preflop", "flop", "turn", "river"};

bool fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
}

}  // namespace

std::optional<BetMenu> BetMenu::parse(const std::string& text, std::string* error) {
    BetMenu menu;
    std::istringstream lines(text);
    std::string line;
    for (int number = 1; std::getline(lines, line); ++number) {
        const std::string where = "line " + std::to_string(number) + ": ";
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        std::string street_name, raise_label, word;
        if (!(words >> street_name)) continue;
        const auto street = std::find(std::begin(kStreetNames), std::end(kStreetNames), street_name) - kStreetNames;
        if (street == kNumStreets) return fail(error, where + "unknown round '" + street_name + "'"), std::nullopt;
        // "1:" or "3+:"; rows for a round must be in order.
        if (!(words >> raise_label) || raise_label.back() != ':') return fail(error, where + "expected '<raise>:'"), std::nullopt;
        const int raise = std::atoi(raise_label.c_str());
        auto& rows = menu.streets_[static_cast<size_t>(street)];
        if (raise <= static_cast<int>(rows.size()) || (rows.empty() && raise != 1)) {
            return fail(error, where + "raise numbers must start at 1 and go up"), std::nullopt;
        }
        // "1+:" followed by "4+:" means the first row also covers raises 2 and 3.
        while (static_cast<int>(rows.size()) + 1 < raise) rows.push_back(rows.back());
        RaiseSizes sizes;
        while (words >> word) {
            if (word == "allin") {
                sizes.all_in = true;
                continue;
            }
            char* end = nullptr;
            double value = std::strtod(word.c_str(), &end);
            if (*end == '/') {  // a fraction such as 2/3
                const double denominator = std::strtod(end + 1, &end);
                value = denominator > 0 ? value / denominator : 0;
            }
            const bool multiple = *end == 'x' && end[1] == '\0';
            if ((!multiple && *end != '\0') || value <= 0 || (multiple && value <= 1)) {
                return fail(error, where + "bad size '" + word + "'"), std::nullopt;
            }
            (multiple ? sizes.wager_multiples : sizes.pot_fractions).push_back(value);
        }
        rows.push_back(std::move(sizes));
    }
    for (int street = 0; street < kNumStreets; ++street) {
        if (menu.streets_[static_cast<size_t>(street)].empty()) {
            return fail(error, std::string("no sizes given for the ") + kStreetNames[street]), std::nullopt;
        }
    }
    return menu;
}

std::optional<BetMenu> BetMenu::load(const std::string& path, std::string* error) {
    std::ifstream in(path);
    if (!in) return fail(error, "cannot read " + path), std::nullopt;
    std::stringstream text;
    text << in.rdbuf();
    return parse(text.str(), error);
}

const RaiseSizes& BetMenu::sizes(int street, int raises) const {
    const auto& rows = streets_[static_cast<size_t>(street)];
    return rows[std::min(static_cast<size_t>(raises), rows.size() - 1)];  // the last row covers every later raise
}

void BetMenu::actions(const HandState& state, std::vector<Action>& out) const {
    out.clear();
    if (state.is_terminal()) return;
    if (state.is_legal(Action::fold())) out.push_back(Action::fold());
    out.push_back(Action::call());

    const int all_in = state.max_raise_to();
    if (!state.can_raise()) return;
    const RaiseSizes& menu = sizes(state.street(), state.raises_this_street());
    const int pot_after_call = state.pot() + state.call_amount();
    const size_t first_raise = out.size();
    for (const double fraction : menu.pot_fractions) {
        int to = state.bet_to() + static_cast<int>(std::lround(fraction * pot_after_call));
        to = std::min(std::max(to, state.min_raise_to()), all_in);
        out.push_back(Action::raise(to));
    }
    for (const double multiple : menu.wager_multiples) {
        // With no bet yet this round there is no wager to multiply.
        if (state.wager() == 0) continue;
        int to = state.street_base() + static_cast<int>(std::lround(multiple * state.wager()));
        to = std::min(std::max(to, state.min_raise_to()), all_in);
        out.push_back(Action::raise(to));
    }
    if (menu.all_in) out.push_back(Action::raise(all_in));
    std::sort(out.begin() + static_cast<ptrdiff_t>(first_raise), out.end(),
              [](const Action& a, const Action& b) { return a.raise_to < b.raise_to; });
    out.erase(std::unique(out.begin() + static_cast<ptrdiff_t>(first_raise), out.end(),
                          [](const Action& a, const Action& b) { return a.raise_to == b.raise_to; }),
              out.end());
}

uint64_t BetMenu::fingerprint() const {
    uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](uint64_t value) { hash = (hash ^ value) * 1099511628211ull; };
    for (const auto& rows : streets_) {
        mix(rows.size());
        for (const auto& sizes : rows) {
            mix(sizes.all_in);
            for (const double f : sizes.pot_fractions) mix(static_cast<uint64_t>(std::llround(f * 1e6)));
        }
    }
    return hash;
}

int BetMenu::max_actions() const {
    size_t most = 0;
    for (const auto& rows : streets_) {
        for (const auto& sizes : rows) most = std::max(most, sizes.pot_fractions.size() + sizes.wager_multiples.size() + sizes.all_in);
    }
    return static_cast<int>(most) + 2;
}

}  // namespace poker
