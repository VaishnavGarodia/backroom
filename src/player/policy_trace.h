#pragma once

// Decision telemetry captured from the probabilities actually sampled. It
// never calls a solver, advances the RNG, or chooses an action itself.
#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "game/hand_state.h"

namespace poker {

struct PolicyAction {
    Action action;
    double probability = 0;
};

struct PolicyTrace {
    std::string source;
    std::vector<PolicyAction> actions;
    Action selected = Action::call();

    static PolicyTrace point_mass(std::string source, Action selected) {
        return {std::move(source), {{selected, 1.0}}, selected};
    }
};

// Search copies hand states while building its tree. A past decision's trace
// is not game state: leave it out of those copies instead of allocating a
// redundant vector at every search node.
class PolicyCapture {
public:
    PolicyCapture() = default;
    PolicyCapture(const PolicyCapture&) {}
    PolicyCapture& operator=(const PolicyCapture&) { trace_ = {}; return *this; }
    PolicyCapture(PolicyCapture&&) = default;
    PolicyCapture& operator=(PolicyCapture&&) = default;
    void set(PolicyTrace trace) { trace_ = std::move(trace); }
    const PolicyTrace& get() const { return trace_; }
private:
    PolicyTrace trace_;
};

inline bool same_policy_action(Action a, Action b) {
    return a.type == b.type && (a.type != ActionType::Raise || a.raise_to == b.raise_to);
}

// `mapped` has one real action per sampled choice, in the original order.
// Several abstract bets can map to one real bet (or to a call when raising is
// closed). Sum those probabilities. sample_action gives the final choice the
// remaining interval; preserve that behavior instead of a second normalization.
inline PolicyTrace sampled_policy(std::string source, const std::vector<Action>& mapped,
                                  const double* sigma, Action selected) {
    PolicyTrace trace{std::move(source), {}, selected};
    double remaining = 1.0;
    for (size_t i = 0; i < mapped.size(); ++i) {
        if (!std::isfinite(sigma[i]) || sigma[i] < 0) return {}; // unavailable, never fabricated
        const double probability = i + 1 == mapped.size() ? remaining : std::clamp(sigma[i], 0.0, remaining);
        remaining -= probability;
        const auto found = std::find_if(trace.actions.begin(), trace.actions.end(), [&](const PolicyAction& option) {
            return same_policy_action(option.action, mapped[i]);
        });
        if (found == trace.actions.end()) trace.actions.push_back({mapped[i], probability});
        else found->probability += probability;
    }
    return trace;
}

} // namespace poker
