// Core Sawayama Solitaire model and rules. Deliberately free of SDL so the
// logic can be reasoned about (and unit-tested) on its own.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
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

// Physical columns, even when the solver compares positions up to permutation.
// Only tableau endpoints use an index. A draw moves Stock to Waste with count 0.
struct Action {
    PileKind from;
    int col;    // -1 outside the tableau
    int count;  // length of the suffix to move
    PileKind to;
    int dest;   // -1 outside the tableau

    bool operator==(const Action&) const = default;
};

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

    // Random deals come exclusively from the pool of proven-winnable seeds.
    void dealWinnable();
    static bool inPool(uint32_t seed);
    static std::optional<uint32_t> parseSeed(const std::string& text);

    // Re-deal the exact opening produced by `s` (records it in seed/hasSeed).
    void dealSeeded(uint32_t s);

    // Draw up to three cards from the stock to the waste (single pass). Unlocks
    // the free cell once the stock is exhausted. Returns how many were drawn.
    int draw3();

    // Apply one legal action, leaving the board unchanged on rejection.
    // Animate the resulting chain one card at a time or settle it immediately.
    bool apply(Action action);
    bool advanceAuto();
    void settle();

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
    // Conservative auto-advance test: foundation-ready AND (Ace or Two OR no smaller
    // opposite-color card can still use this card to hold it).
    bool autoEligible(Card c) const;
    // Find the next card the conservative auto-mover should send up, if any.
    std::optional<AutoSource> findAutoMove() const;

    // --- save/restore ---
    std::string serialize() const;
    bool deserialize(const std::string& s);  // returns false on malformed input
};
