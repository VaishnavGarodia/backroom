#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace poker {

// A card is rank * 4 + suit. Rank 0 is a deuce, rank 12 an ace.
using Card = uint8_t;

inline constexpr int kNumCards = 52;
inline constexpr int kNumRanks = 13;
inline constexpr int kNumSuits = 4;
inline constexpr std::string_view kRankChars = "23456789TJQKA";
inline constexpr std::string_view kSuitChars = "shdc";

constexpr int rank_of(Card c) { return c >> 2; }
constexpr int suit_of(Card c) { return c & 3; }
constexpr Card make_card(int rank, int suit) { return static_cast<Card>(rank * 4 + suit); }

// Parses two characters such as "Ah" or "Tc".
inline std::optional<Card> parse_card(std::string_view text) {
    if (text.size() != 2) return std::nullopt;
    const auto rank = kRankChars.find(text[0]);
    const auto suit = kSuitChars.find(text[1]);
    if (rank == std::string_view::npos || suit == std::string_view::npos) return std::nullopt;
    return make_card(static_cast<int>(rank), static_cast<int>(suit));
}

inline std::string card_to_string(Card c) {
    return {kRankChars[rank_of(c)], kSuitChars[suit_of(c)]};
}

}  // namespace poker
