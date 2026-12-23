// Answers decision requests for the players and engines on this machine.
//
//   build/engine_server [--engines engines] [--player-files players] [--load PLAYER,PLAYER...]
//
// Reads one request per line on standard input and writes one answer per
// line on standard output (the format is in src/agents/remote.h). It is the
// far side of a `remote` player; web/engine_api.py puts it on the network.
// --load makes the named players ready before the first request, so that
// the first decision does not wait for a strategy file to be read.

#include <cstdio>
#include <iostream>
#include <sstream>
#include <string>

#include "agents/remote.h"

using namespace poker;

int main(int argc, char** argv) {
    std::string engines = "engines", players = "players", load;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string flag = argv[i], value = argv[i + 1];
        if (flag == "--engines") engines = value;
        else if (flag == "--player-files") players = value;
        else if (flag == "--load") load = value;
        else return std::fprintf(stderr, "unknown option %s\n", flag.c_str()), 2;
    }
    DecisionService service(engines, players);
    std::istringstream names(load);
    for (std::string name; std::getline(names, name, ',');) {
        // A first decision of a made-up hand: enough to read the player's engines in.
        const std::string warm = "{\"player\":\"" + name + "\",\"table\":\"warm\",\"hand\":0,\"seat\":0,\"position\":0,\"players\":2,\"small_blind\":50,"
                                 "\"big_blind\":100,\"stack\":10000,\"stacks\":\"10000 10000\",\"hole\":\"As Kd\",\"board\":\"\",\"history\":\"\"}";
        std::fprintf(stderr, "loaded %s: %s\n", name.c_str(), service.answer(warm).c_str());
    }
    std::fprintf(stderr, "ready\n");
    for (std::string line; std::getline(std::cin, line);) {
        if (line.empty()) continue;
        std::cout << service.answer(line) << '\n' << std::flush;
    }
    return 0;
}
