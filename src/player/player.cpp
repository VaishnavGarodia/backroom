#include "player/player.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "cfr/regret_matching.h"

namespace poker {

namespace {

// A raise as a fraction of the pot after calling: the menu's own measure.
double pot_fraction(const HandState& state, int raise_to) {
    return static_cast<double>(raise_to - state.bet_to()) / static_cast<double>(state.pot() + state.call_amount());
}

bool same(Action a, Action b) { return a.type == b.type && (a.type != ActionType::Raise || a.raise_to == b.raise_to); }

}  // namespace

double pseudo_harmonic_down(double a, double x, double b) { return (b - x) * (1 + a) / ((b - a) * (1 + x)); }

BlueprintPlayer::Hand::Hand(const BlueprintPlayer& player) : player_(&player), real_(player.table_), abstract_(player.game_) { initialize_projection(); }

BlueprintPlayer::Hand::Hand(const BlueprintPlayer& player, const std::vector<int>& stacks)
    : player_(&player), real_(player.table_, stacks), abstract_(player.game_) { initialize_projection(); }

void BlueprintPlayer::Hand::initialize_projection() {
    const int actual = real_.num_players(), trained = abstract_.num_players();
    if (actual < 2 || trained < actual) throw std::invalid_argument("blueprint has fewer seats than the real hand");
    real_to_abstract_.resize(static_cast<size_t>(actual));
    abstract_to_real_.assign(static_cast<size_t>(trained), -1);
    for (int real = 0; real < actual; ++real) {
        // Multiway: preserve both blinds and the button, remove early seats.
        // Heads-up: the SB is the button and acts LAST postflop, unlike the
        // multiway SB. It must therefore map to the trained button, not SB.
        const int mapped = actual == trained ? real : actual == 2 ? (real == 0 ? trained - 1 : 1)
                                                                              : real < 2 ? real : real + trained - actual;
        real_to_abstract_[static_cast<size_t>(real)] = mapped;
        abstract_to_real_[static_cast<size_t>(mapped)] = real;
    }
    fold_absent_seats();
    check_alignment();
}

void BlueprintPlayer::Hand::fold_absent_seats() {
    while (decision_ >= 0 && !abstract_.is_terminal() && real_seat(abstract_.player_to_act()) < 0) {
        std::vector<Action> menu;
        player_->menu_.actions(abstract_, menu);
        const auto fold = std::find_if(menu.begin(), menu.end(), [](Action action) { return action.type == ActionType::Fold; });
        if (fold == menu.end()) { decision_ = -1; return; }
        const int index = static_cast<int>(fold - menu.begin());
        const int next = player_->blueprint_.decision(decision_).child[index];
        abstract_.apply(*fold);
        decision_ = next;
    }
}

void BlueprintPlayer::Hand::check_alignment() {
    if (!real_.is_terminal() && (abstract_.is_terminal() || abstract_.street() != real_.street() ||
                                 abstract_.player_to_act() != abstract_seat(real_.player_to_act()))) decision_ = -1;
}

// The abstract action (an index into the menu at the abstract hand) that
// stands for a real action.
int BlueprintPlayer::Hand::translate(Action action, double u) const {
    std::vector<Action> menu;
    player_->menu_.actions(abstract_, menu);
    int fold = -1, call = -1;
    std::vector<int> raises;
    for (int i = 0; i < static_cast<int>(menu.size()); ++i) {
        if (menu[static_cast<size_t>(i)].type == ActionType::Fold) fold = i;
        else if (menu[static_cast<size_t>(i)].type == ActionType::Call) call = i;
        else raises.push_back(i);
    }
    if (action.type == ActionType::Fold) return fold >= 0 ? fold : call;
    if (action.type == ActionType::Call || raises.empty()) return call;

    // An all-in is an all-in, whatever the pots are.
    if (action.raise_to >= real_.max_raise_to() && menu[static_cast<size_t>(raises.back())].raise_to >= abstract_.max_raise_to()) {
        return raises.back();
    }
    // A real raise that is not all-in is never rounded to an all-in, and a
    // raise is never rounded to a call: either would leave the two hands
    // disagreeing about who acts next.
    const bool real_all_in = action.raise_to >= real_.max_raise_to();
    std::vector<int> usable;
    for (const int i : raises) {
        if (real_all_in || menu[static_cast<size_t>(i)].raise_to < abstract_.max_raise_to()) usable.push_back(i);
    }
    if (usable.empty()) return raises.front();
    const double x = pot_fraction(real_, action.raise_to);
    int below = -1;
    double below_size = 0;
    for (const int i : usable) {
        const double size = pot_fraction(abstract_, menu[static_cast<size_t>(i)].raise_to);
        if (size >= x) {
            if (below < 0 || size - x < 1e-9) return i;
            return u < pseudo_harmonic_down(below_size, x, size) ? below : i;
        }
        below = i;
        below_size = size;
    }
    return usable.back();
}

int BlueprintPlayer::Hand::observe(Action action, Rng& rng) {
    int abstract_action = -1;
    if (pending_ && same(pending_->first, action)) {
        abstract_action = pending_->second;
    } else if (decision_ >= 0 && !abstract_.is_terminal()) {
        abstract_action = translate(action, rng.uniform());
    }
    return observe_as(action, abstract_action);
}

int BlueprintPlayer::Hand::observe_nearest(Action action) {
    const int abstract_action = decision_ >= 0 && !abstract_.is_terminal() ? translate(action, 0.5) : -1;
    return observe_as(action, abstract_action);
}

int BlueprintPlayer::Hand::observe_as(Action action, int abstract_action) {
    pending_.reset();
    real_.apply(action);
    if (abstract_action < 0) {
        decision_ = -1;
        return -1;
    }
    std::vector<Action> menu;
    player_->menu_.actions(abstract_, menu);
    abstract_.apply(menu[static_cast<size_t>(abstract_action)]);
    decision_ = player_->blueprint_.decision(decision_).child[abstract_action];
    // The two hands must still agree on where the hand stands; otherwise the
    // strategy has nothing to say about what follows.
    fold_absent_seats();
    check_alignment();
    return abstract_action;
}

Action BlueprintPlayer::Hand::decide(const Card* hole, const Card* board, Rng& rng) {
    std::vector<Action> real_menu;
    player_->menu_.actions(real_, real_menu);
    const auto find = [&](ActionType type) {
        for (const Action a : real_menu) {
            if (a.type == type) return std::optional<Action>(a);
        }
        return std::optional<Action>();
    };
    if (decision_ < 0) {
        // Off the tree: check when free, call a small price, otherwise fold.
        const bool cheap = real_.call_amount() * 4 <= real_.pot();
        pending_.reset();
        const Action selected = real_.call_amount() == 0 || cheap || !find(ActionType::Fold) ? Action::call() : Action::fold();
        last_policy_.set(PolicyTrace::point_mass("off_tree_fallback", selected));
        return selected;
    }

    const BlueprintFile::Decision& decision = player_->blueprint_.decision(decision_);
    double sigma[16];
    player_->blueprint_.strategy(decision, player_->buckets_.bucket(real_.street(), hole, board), sigma);
    const int chosen = sample_action(sigma, decision.num_actions, rng.uniform());
    std::vector<Action> menu;
    player_->menu_.actions(abstract_, menu);
    const auto to_real = [&](Action abstract_action) {
        Action real_action = Action::call();
        if (abstract_action.type == ActionType::Fold) {
            // Never fold when checking is free in the real hand.
            real_action = find(ActionType::Fold) ? Action::fold() : Action::call();
        } else if (abstract_action.type == ActionType::Raise) {
            // The real menu size closest to the chosen one, as a share of the pot.
            const bool all_in = abstract_action.raise_to >= abstract_.max_raise_to();
            const double want = pot_fraction(abstract_, abstract_action.raise_to);
            double best = 0;
            bool found = false;
            for (const Action a : real_menu) {
                if (a.type != ActionType::Raise) continue;
                const double gap = all_in ? static_cast<double>(real_.max_raise_to() - a.raise_to)
                                          : std::fabs(pot_fraction(real_, a.raise_to) - want);
                if (!found || gap < best) real_action = a, best = gap, found = true;
            }
        }
        return real_action;
    };
    const Action real_action = to_real(menu[static_cast<size_t>(chosen)]);
    // Capture the same distribution after translating every abstract choice,
    // without another lookup, policy evaluation, or RNG draw.
    std::vector<Action> mapped;
    mapped.reserve(menu.size());
    for (const Action abstract_action : menu) mapped.push_back(to_real(abstract_action));
    last_policy_.set(sampled_policy("blueprint", mapped, sigma, real_action));
    pending_ = std::make_pair(real_action, chosen);
    return real_action;
}

}  // namespace poker
