#pragma once
#include "Notes.h"
#include "Song.h"

// Patterns: loops of `bars` bars with notes for any track, placed on a playlist of lanes and bars. The playlist
// compiles into each track's ordinary clip, so playback, export and the audio engine work as before.
// Pattern times are in beats (4 per bar): patterns follow the tempo. GUI-independent so it can be tested offline.
namespace Patterns
{
constexpr int lanes = 8, maxBars = 1024; // longest pattern and last playlist bar (~34 min at 120 BPM)

struct Pattern { juce::String name; int bars = 4; std::array<juce::MidiMessageSequence, Song::maxTracks> parts; };
struct Block { int pattern = 0, lane = 0, bar = 0; };
struct Set
{
    std::vector<Pattern> patterns;
    std::vector<Block> playlist;
    int current = 0;
    bool empty() const { return patterns.empty(); }
    Pattern* now() { return current >= 0 && current < (int) patterns.size() ? &patterns[(size_t) current] : nullptr; }
};

// `seq`'s events before `len` (a note still sounding there ends at `len`), moved by `start`, times multiplied by `scale`.
// shortcut: a sustain pedal held at `len` stays down into what follows; add a pedal-up at `len` if that is heard.
inline void place (const juce::MidiMessageSequence& seq, double len, double start, double scale,
                   std::vector<Notes::Note>& notes, juce::MidiMessageSequence& other)
{
    for (auto n : Notes::read (seq))
        if (n.start < len)
        {
            n.end = (juce::jmin (n.end, len) + start) * scale;
            n.start = (n.start + start) * scale;
            notes.push_back (n);
        }
    for (auto* e : seq)
        if (! e->message.isNoteOnOrOff() && e->message.getTimeStamp() < len)
            other.addEvent (e->message.withTimeStamp ((e->message.getTimeStamp() + start) * scale));
}

inline juce::MidiMessageSequence placed (const juce::MidiMessageSequence& seq, double len, double start, double scale)
{
    std::vector<Notes::Note> notes;
    juce::MidiMessageSequence other;
    place (seq, len, start, scale, notes, other);
    return Notes::write (notes, other);
}

// SONG: one track's clip for the whole playlist, in seconds.
inline juce::MidiMessageSequence compile (const Set& s, int track, double beatSeconds)
{
    std::vector<Notes::Note> notes;
    juce::MidiMessageSequence other;
    for (const auto& b : s.playlist)
        if (b.pattern >= 0 && b.pattern < (int) s.patterns.size())
        {
            const auto& p = s.patterns[(size_t) b.pattern];
            place (p.parts[(size_t) track], p.bars * 4.0, b.bar * 4.0, beatSeconds, notes, other);
        }
    return Notes::write (notes, other);
}

// PAT: the current pattern's part for one track, from 0, in seconds.
inline juce::MidiMessageSequence part (Set& s, int track, double beatSeconds)
{
    auto* p = s.now();
    return p == nullptr ? juce::MidiMessageSequence() : placed (p->parts[(size_t) track], p->bars * 4.0, 0.0, beatSeconds);
}

// PAT: a track's edited clip (seconds) back into the current pattern, cut at its length.
inline void store (Set& s, int track, const juce::MidiMessageSequence& clip, double beatSeconds)
{
    if (auto* p = s.now()) p->parts[(size_t) track] = placed (clip, p->bars * 4.0 * beatSeconds, 0.0, 1.0 / beatSeconds);
}

inline double length (const Set& s, double beatSeconds) // end of the last block, seconds
{
    double end = 0;
    for (const auto& b : s.playlist)
        if (b.pattern >= 0 && b.pattern < (int) s.patterns.size()) end = juce::jmax (end, (b.bar + s.patterns[(size_t) b.pattern].bars) * 4.0 * beatSeconds);
    return end;
}

// A song's clips as one pattern covering all its MIDI, so nothing is lost when a song starts using patterns.
// Returns false if the song is longer than maxBars.
inline bool fromSong (const Song& song, Pattern& p)
{
    double end = 0;
    for (int i = 0; i < song.count; ++i) end = juce::jmax (end, song.tracks[(size_t) i]->clip.getEndTime());
    const int bars = juce::jmax (1, (int) std::ceil (end / song.barSeconds() - 1e-9));
    if (bars > maxBars) return false;
    p.bars = bars;
    for (int i = 0; i < song.count; ++i) p.parts[(size_t) i] = placed (song.tracks[(size_t) i]->clip, bars * song.barSeconds(), 0.0, 1.0 / song.beatSeconds());
    return true;
}

inline void removeTrack (Set& s, int track) // a deleted track: later tracks move up, like Song::removeTrack
{
    for (auto& p : s.patterns)
    {
        std::rotate (p.parts.begin() + track, p.parts.begin() + track + 1, p.parts.end());
        p.parts.back().clear();
    }
}
} // namespace Patterns
