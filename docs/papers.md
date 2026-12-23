# Papers and data

| Reference | Used for |
|---|---|
| Brown and Sandholm, [Superhuman AI for multiplayer poker](https://www.science.org/doi/10.1126/science.aay2400), *Science* 365 (2019), and its [supplement](https://www.science.org/doi/suppl/10.1126/science.aay2400/suppl_file/aay2400-brown-sm.pdf) | The method: training, search, settings |
| Johanson, Burch, Valenzano, Bowling, [Evaluating State-Space Abstractions in Extensive-Form Games](https://webdocs.cs.ualberta.ca/~bowling/papers/13aamas-abstraction.pdf), AAMAS 2013 | Grouping hands |
| Ganzfried and Sandholm, [Potential-Aware Imperfect-Recall Abstraction with Earth Mover's Distance](https://www.cs.cmu.edu/~sandholm/potential-aware_imperfect-recall.aaai14.pdf), AAAI 2014 | Grouping hands |
| Brown, Ganzfried, Sandholm, [Hierarchical Abstraction, Distributed Equilibrium Computation, and Post-Processing](https://www.cs.cmu.edu/~sandholm/hierarchical.aamas15.pdf), AAMAS 2015 | Hand groups inside a search |
| Ganzfried and Sandholm, [Action Translation in Extensive-Form Games with Large Action Spaces](https://www.cs.cmu.edu/~sandholm/reverse%20mapping.ijcai13.pdf), IJCAI 2013 | Rounding a bet to a size the strategy knows |
| Waugh, [A Fast and Optimal Hand Isomorphism Algorithm](https://www.cs.cmu.edu/~kwaugh/publications/isomorphism13.pdf), 2013 | Numbering hands |

**The published Pluribus hands.** `make replay` replays all 10,000 through the
betting rules, and one test uses them when they are there. They are
[Data File S1](https://www.science.org/doi/suppl/10.1126/science.aay2400/suppl_file/aay2400_data_file_s1.zip)
of the *Science* paper; unpack them so that the logs are in `data/5H1AI_logs`.

**OpenSpiel** ([Lanctot et al. 2019](https://github.com/google-deepmind/open_spiel))
is the reference for the small games. `reference/openspiel_mccfr.csv` holds its
training curves and `scripts/openspiel_reference.py` made them.
