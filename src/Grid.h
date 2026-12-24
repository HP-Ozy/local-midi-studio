#pragma once
#include "Notes.h"

// The Note tab's grid: 16 cells per bar, a row per key or drum sound. A cell is on where a note of that row sounds.
// GUI-independent so it can be tested offline.
namespace Grid
{
constexpr int steps = 16; // per bar

inline bool covers (const Notes::Note& n, int note, int cell, double step, bool drums) // drums: only the cell where the hit starts
{
    if (n.note != note) return false;
    const int from = (int) std::lround (n.start / step), to = drums ? from + 1 : juce::jmax (from + 1, (int) std::lround (n.end / step));
    return cell >= from && cell < to;
}

// Turns a cell on (a note one step long; returns its index) or off (removes every note there; returns -1).
inline int toggle (std::vector<Notes::Note>& notes, int note, int cell, double step, bool drums)
{
    const auto before = notes.size();
    notes.erase (std::remove_if (notes.begin(), notes.end(), [&] (const Notes::Note& n) { return covers (n, note, cell, step, drums); }), notes.end());
    if (notes.size() != before) return -1;
    notes.push_back ({ cell * step, (cell + 1) * step, note, 100, drums ? 10 : 1 });
    return (int) notes.size() - 1;
}

// The notes starting in bar `bar` (0-based) copied to every later bar before `bars`, in place of what starts there.
inline void repeatBar (std::vector<Notes::Note>& notes, int bar, int bars, double barSeconds)
{
    auto barOf = [&] (const Notes::Note& n) { return (int) std::floor ((std::lround (n.start / barSeconds * steps) + 0.5) / steps); };
    std::vector<Notes::Note> one;
    for (auto& n : notes) if (barOf (n) == bar) one.push_back (n);
    notes.erase (std::remove_if (notes.begin(), notes.end(), [&] (const Notes::Note& n) { return barOf (n) > bar && barOf (n) < bars; }), notes.end());
    for (int b = bar + 1; b < bars; ++b)
        for (auto n : one) { n.start += (b - bar) * barSeconds; n.end += (b - bar) * barSeconds; notes.push_back (n); }
}

// Every event's time multiplied by `factor`: the notes keep their place in the bars when the tempo changes.
inline juce::MidiMessageSequence retimed (const juce::MidiMessageSequence& seq, double factor)
{
    juce::MidiMessageSequence out;
    for (auto* e : seq) out.addEvent (e->message.withTimeStamp (e->message.getTimeStamp() * factor));
    out.updateMatchedPairs();
    return out;
}
} // namespace Grid
