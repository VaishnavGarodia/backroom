"""Reference numbers from OpenSpiel for the toy games.

Analysis only; nothing here is part of training. Needs `pip install open_spiel`.

  python scripts/openspiel_reference.py uniform
      Exact values of the uniform-random strategy (hard-coded in tests/test_toy_games.cpp).

  python scripts/openspiel_reference.py curves [--iterations N] [--seeds N] [--games a,b] > reference/openspiel_mccfr.csv
      Exploitability of OpenSpiel's own external-sampling MCCFR at the same
      checkpoints build/toy_convergence uses. The committed file used
      --decades-only for leduc3, where OpenSpiel takes minutes per checkpoint.

  python scripts/openspiel_reference.py check <policy.tsv> <game>
      Loads a strategy written by `build/toy_convergence --dump-policy` and
      has OpenSpiel compute its exploitability.
"""

import argparse
import sys

import pyspiel

GAMES = {
    "kuhn2": ("kuhn_poker", 2),
    "kuhn3": ("kuhn_poker", 3),
    "leduc2": ("leduc_poker", 2),
    "leduc3": ("leduc_poker", 3),
}


def load(name):
    game, players = GAMES[name]
    return pyspiel.load_game(game, {"players": players})


def exploitability(game, policy):
    return pyspiel.nash_conv(game, policy) / game.num_players()


def checkpoints(iterations):
    out, decade = [], 100
    while decade <= iterations:
        out += [decade * s for s in (1, 2, 5) if decade * s <= iterations]
        decade *= 10
    if not out or out[-1] != iterations:
        out.append(iterations)
    return out


def uniform():
    for name in GAMES:
        game = load(name)
        policy = pyspiel.UniformRandomPolicy(game)
        values = pyspiel.expected_returns(game.new_initial_state(), policy, -1, True)
        print(name, "nash_conv", repr(pyspiel.nash_conv(game, policy)), "values", values)


def decision_points(game):
    """One state for every distinct information state in the game."""
    found = {}

    def walk(state):
        if state.is_terminal():
            return
        if not state.is_chance_node():
            found.setdefault(state.information_state_string(), state)
        for action in state.legal_actions():
            walk(state.child(action))

    walk(game.new_initial_state())
    return found


def tabular(solver_policy, points):
    """The solver's average strategy as a full table. The solver has no entry
    for decision points it never reached; those are played uniformly, as our
    trainer does."""
    rows = {}
    for info, state in points.items():
        try:
            probs = solver_policy.action_probabilities(state)
        except pyspiel.SpielError:
            probs = {}
        legal = state.legal_actions()
        rows[info] = [(a, probs[a] if probs else 1.0 / len(legal)) for a in legal]
    return pyspiel.TabularPolicy(rows)


def curves(iterations, seeds, games, header=True, decades_only=False):
    if header:
        print("game,config,seed,iteration,exploitability")
    for name in games:
        game = load(name)
        points = decision_points(game)
        for seed in seeds:
            solver = pyspiel.ExternalSamplingMCCFRSolver(game, seed, pyspiel.MCCFRAverageType.SIMPLE)
            done = 0
            for checkpoint in checkpoints(iterations):
                if decades_only and str(checkpoint)[0] != "1":
                    continue
                for _ in range(checkpoint - done):
                    solver.run_iteration()
                done = checkpoint
                print(f"{name},openspiel,{seed},{checkpoint},{exploitability(game, tabular(solver.average_policy(), points)):.6f}")
                sys.stdout.flush()


def label(name, state, players):
    """The infoset label src/games/*.h writes, rebuilt from an OpenSpiel state."""
    history = state.history()
    hole = history[state.current_player()]
    if name.startswith("kuhn"):
        return f"{hole} " + "".join("pb"[a] for a in history[players:])
    # Leduc: replay the betting to find where the public card was dealt.
    board, moves = -1, ""
    replay = state.get_game().new_initial_state()
    for action in history:
        if replay.is_chance_node():
            if len(replay.history()) >= players:
                board, moves = action, moves + "/"
        else:
            moves += "fcr"[action]
        replay.apply_action(action)
    return f"{hole} {board} {moves}"


def check(path, name):
    game = load(name)
    players = game.num_players()
    table = {}
    with open(path) as handle:
        for line in handle:
            key, probs = line.rstrip("\n").split("\t")
            table[key] = [float(p) for p in probs.split()]

    rows = {}
    seen = set()

    def walk(state):
        if state.is_terminal():
            return
        if not state.is_chance_node():
            info = state.information_state_string()
            if info not in seen:
                seen.add(info)
                probs = table[label(name, state, players)]
                legal = state.legal_actions()
                assert len(probs) == len(legal), (info, probs, legal)
                rows[info] = list(zip(legal, probs))
        for action in state.legal_actions():
            walk(state.child(action))

    walk(game.new_initial_state())
    assert len(seen) == len(table), (len(seen), len(table))
    print(f"{name}: {len(seen)} decision points, OpenSpiel exploitability "
          f"{exploitability(game, pyspiel.TabularPolicy(rows)):.6f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("command", choices=["uniform", "curves", "check"])
    parser.add_argument("args", nargs="*")
    parser.add_argument("--iterations", type=int, default=1000000)
    parser.add_argument("--seeds", type=int, default=5)
    parser.add_argument("--only-seed", type=int, help="run one seed, without the header (to run seeds in parallel)")
    parser.add_argument("--decades-only", action="store_true",
                        help="only checkpoints 100, 1000, ...; OpenSpiel's exploitability is slow on leduc3")
    parser.add_argument("--games", default=",".join(GAMES))
    options = parser.parse_args()
    if options.command == "uniform":
        uniform()
    elif options.command == "curves":
        seeds = [options.only_seed] if options.only_seed else range(1, options.seeds + 1)
        curves(options.iterations, seeds, options.games.split(","), header=not options.only_seed,
               decades_only=options.decades_only)
    else:
        check(*options.args)
