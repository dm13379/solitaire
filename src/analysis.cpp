#include "analysis.hpp"

#include <algorithm>
#include <sstream>
#include <utility>

void History::reset(const Game& game) {
    current_ = game;
    current_.settle();
    moves_.clear();
}

// Cache the predecessor during play or load so a backward scan stays linear.
bool History::record(Action action) {
    Game next = current_;
    if (!next.apply(action)) return false;
    next.settle();
    moves_.push_back({action, std::move(current_)});
    current_ = std::move(next);
    return true;
}

Game History::position(size_t prefix) const {
    return prefix == size() ? current_ : moves_[prefix].before;
}

void History::truncate(size_t prefix) {
    if (prefix == size()) return;
    current_ = std::move(moves_[prefix].before);
    moves_.erase(moves_.begin() + prefix, moves_.end());
}

// Keep the v1 snapshot first. An older save can start a new log mid-game,
// so the log needs its own starting board even when the seed is known.
std::string History::serialize(const Game& current) const {
    if (moves_.empty()) return current.serialize();
    std::ostringstream out;
    out << current.serialize() << "History 1\n" << moves_.front().before.serialize() << "Moves\n";
    for (const auto& decision : moves_) {
        Action a = decision.action;
        out << int(a.from) << ' ' << a.col << ' ' << a.count << ' ' << int(a.to)
            << ' ' << a.dest << '\n';
    }
    return out.str();
}

bool History::deserialize(const std::string& blob, Game& current) {
    size_t log = blob.find("History 1\n");
    if (!current.deserialize(blob.substr(0, log))) return false;
    current.settle();
    reset(current);
    if (log == std::string::npos) return true;

    // A broken log must never implicate a player. Keep only the snapshot
    // unless every decision replays legally and reproduces that exact board.
    size_t actions = blob.find("Moves\n", log);
    if (actions == std::string::npos) return true;
    log += sizeof("History 1\n") - 1;
    History replay = *this;
    if (!replay.current_.deserialize(blob.substr(log, actions - log)) ||
        replay.current_.findAutoMove()) return true;
    std::istringstream input(blob.substr(actions + sizeof("Moves\n") - 1));
    while (!(input >> std::ws).eof()) {
        int from, col, count, to, dest;
        if (!(input >> from >> col >> count >> to >> dest)) return true;
        if (!replay.record({PileKind(from), col, count, PileKind(to), dest})) return true;
    }
    if (replay.current_.serialize() == current.serialize()) *this = std::move(replay);
    return true;
}

namespace {
std::string cardName(Card card) {
    constexpr const char* ranks[] = {"", "A", "2", "3", "4", "5", "6", "7",
                                     "8", "9", "10", "J", "Q", "K"};
    constexpr const char* suits[] = {"hearts", "diamonds", "spades", "clubs"};
    return std::string(ranks[card.rank]) + " of " + suits[int(card.suit)];
}

std::string pileName(PileKind kind, int col) {
    switch (kind) {
        case PileKind::Tableau: return "column " + std::to_string(col + 1);
        case PileKind::Waste: return "waste";
        case PileKind::Stock: return "stock";
        case PileKind::Foundation: return "foundation";
        case PileKind::FreeCell: return "free cell";
    }
    return {};
}

// Explain only a direct effect, without claiming it was the sole reason.
std::string consequence(const Game& before, Action action, const Game& after) {
    if (action.from == PileKind::Stock) {
        if (!before.waste.empty() && after.waste.size() > before.waste.size()) {
            Card top = before.waste.back();
            std::string effect = "The draw buried " + cardName(top);
            for (int col = 0; col < 7; ++col)
                if (before.canDropOnColumn(top, col))
                    return effect + ", playable on column " + std::to_string(col + 1) + ".";
            return effect + " on the waste.";
        }
        if (!after.waste.empty())
            return "The draw left " + cardName(after.waste.back()) + " on top of the waste.";
        return "There is no second pass through the stock.";
    }
    if (action.to == PileKind::Foundation)
        return "Cards sent up cannot return to support another card.";
    if (action.to == PileKind::FreeCell) return "This occupied the only free cell.";
    const auto& column = before.tableau[action.dest];
    if (column.empty()) return "This filled an empty column.";
    return "This covered " + cardName(column.back()) + ".";
}
}  // namespace

std::string describeAction(const Game& before, Action a) {
    if (a.from == PileKind::Stock)
        return "Draw " + std::to_string(std::min<size_t>(3, before.stock.size())) +
               " from stock to waste";
    Card first = a.from == PileKind::Waste ? before.waste.back()
                 : a.from == PileKind::FreeCell ? *before.freecell
                 : before.tableau[a.col][before.tableau[a.col].size() - a.count];
    std::string text = cardName(first);
    if (a.count > 1) text += " and " + std::to_string(a.count - 1) + " more";
    return text + " from " + pileName(a.from, a.col) + " to " + pileName(a.to, a.dest);
}

Analysis::Analysis(const Game& current, const History& history, Style style, size_t budget)
    : history_(history), style_(style), budget_(budget), probe_(history.size()), start_(current) {
    start_.settle();
    solver_.emplace(start_, style_, budget_);
}

bool Analysis::step(int milliseconds) {
    while (solver_) {
        if (!solver_->step(milliseconds)) return false;
        Outcome result = solver_->outcome();
        if (probe_ == history_.size()) outcome_ = result;
        if (result == Outcome::Undetermined) {
            inconclusive_ = true;
            message_ = outcome_ == Outcome::Unsolvable
                ? "No win remains. An earlier search hit its limit, so the first losing move is unknown."
                : "Search limit reached. This position may still be winnable.";
            break;
        }

        // Walk backward only over proven losses. The first verified win also
        // wins from every earlier board by following the recorded decisions.
        if (result == Outcome::Solved) {
            path_ = solver_->path();
            if (probe_ == history_.size()) {
                message_ = start_.stock.empty() ? "All cards are visible."
                                                : "This solution uses the hidden stock order.";
                break;
            }
            mistake_ = probe_;
            start_ = history_.position(probe_);
            Action action = history_.moves_[probe_].action;
            message_ = "Recorded move " + std::to_string(probe_ + 1) + ": " +
                       describeAction(start_, action) + ". " +
                       consequence(start_, action, history_.position(probe_ + 1)) +
                       (start_.stock.empty() ? " All cards were visible."
                                             : " The proof uses the stock order hidden at the time.");
            break;
        }
        if (probe_ == history_.size() && history_.current_.serialize() != start_.serialize()) {
            message_ = "No win remains. The recorded moves do not match this board.";
            break;
        }
        if (probe_ == 0) {
            Game opening = start_;
            if (opening.hasSeed) opening.dealSeeded(opening.seed);
            message_ = opening.hasSeed && opening.serialize() == history_.position(0).serialize()
                ? "This deal was unwinnable from the opening."
                : "No win was possible at the first saved position. Earlier moves are unavailable.";
            break;
        }
        --probe_;
        solver_.emplace(history_.moves_[probe_].before, style_, budget_);
        if (milliseconds > 0) return false;
    }
    solver_.reset();
    return true;
}
