// Core Sawayama Solitaire model and rules. Deliberately free of SDL so the
// logic can be reasoned about (and unit-tested) on its own.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "rng.hpp"

enum class Suit : int { Hearts = 0, Diamonds = 1, Spades = 2, Clubs = 3 };

inline bool isRed(Suit s) { return s == Suit::Hearts || s == Suit::Diamonds; }

struct Card {
    Suit suit;
    int rank;  // 1 = Ace ... 13 = King
};

// Which physical pile a card lives in (used for moves and animations).
enum class PileKind { Tableau, Waste, Stock, Foundation, FreeCell };

struct Pile {
    PileKind kind;
    int col = -1;  // only for tableau columns
    bool operator==(const Pile&) const = default;
};

struct Move {
    Pile from, to;
    int count = 1;  // length of the moving run, or one draw of up to three
    static constexpr Move draw() { return {{PileKind::Stock}, {PileKind::Waste}}; }
    bool operator==(const Move&) const = default;
};

std::optional<uint32_t> parseSeed(std::string_view text);

// Description of a card the auto-mover (or a forced double-click) wants to send
// to its foundation, including where it currently sits.
struct AutoSource {
    PileKind kind;  // Tableau, Waste, or FreeCell
    int col;        // tableau column when kind == Tableau, else unused
    Card card;
};

struct Game {
    std::array<std::vector<Card>, 7> tableau;
    std::vector<Card> stock;
    std::vector<Card> waste;
    std::array<int, 4> foundation{};  // top rank present per suit, 0 = empty
    std::optional<Card> freecell;
    bool freecellUnlocked = false;

    Xoshiro256ss rng;

    // Seed of the current deal, when it came from the winnable pool (or from an
    // explicit dealSeeded()). Lets the game be restarted from its own opening.
    uint32_t seed = 0;
    bool hasSeed = false;

    Game();

    // Shuffle and deal a fresh game, filtering out openings that expose an Ace.
    // Deterministic in the current RNG state: seeding `rng` then calling deal()
    // reproduces an identical deal everywhere (this is what the solver relies on).
    void deal();

    // Deal a fresh game drawn from the embedded pool of proven-winnable seeds, so
    // the player only ever sees winnable openings. Picks a random pool seed using
    // its own entropy source (the chosen seed is then reproduced deterministically).
    void dealWinnable();
    static bool inPool(uint32_t seed);

    // Re-deal the exact opening produced by `s` (records it in seed/hasSeed).
    void dealSeeded(uint32_t s);

    // Draw up to three cards from the stock to the waste (single pass). Unlocks
    // the free cell once the stock is exhausted. Returns how many were drawn.
    int draw3();

    // The ordered run available for pickup, empty for an invalid source.
    // The view lasts until the board changes.
    std::span<const Card> movable(Pile from, int count = 1) const;

    // Apply one action, leaving the board intact on rejection. The card's
    // suit determines the foundation. Automatic follow-ups are separate.
    bool apply(Move move);
    std::optional<Move> nextAuto() const;

    bool won() const;

    // --- tableau move queries ---
    static bool canStackOn(Card moving, Card onto);
    // Is the suffix [idx, end) of column `col` a valid descending/alt-color run?
    bool grabbable(int col, int idx) const;
    // May `first` (the bottom card of a moving run) land on tableau column `col`?
    bool canDropOnColumn(Card first, int col) const;

    // --- foundation / auto-mover ---
    bool foundationReady(Card c) const;  // foundation[suit] == rank - 1
    // Smallest opposite-color rank still in play (not yet on a foundation), or
    // INT_MAX if no opposite-color card remains.
    int minOppositeColorInPlay(Suit s) const;
    // Conservative auto-advance test: foundation-ready AND (Ace OR no smaller
    // opposite-color card can still use this card to hold it).
    bool autoEligible(Card c) const;
    // Find the next card the conservative auto-mover should send up, if any.
    std::optional<AutoSource> findAutoMove() const;

    // --- save/restore ---
    std::string serialize() const;
    bool deserialize(const std::string& s);  // returns false on malformed input
};
