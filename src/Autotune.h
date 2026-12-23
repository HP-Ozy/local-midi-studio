#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

// Pitch correction for one voice (sung or spoken, one note at a time). Works on the whole recording, off the audio thread:
// 1. YIN finds the pitch every 5 ms; 2. the pitch is pulled to the nearest note of the key; 3. the voice is rebuilt from
// its own periods, set closer together or further apart (TD-PSOLA), so length and timbre stay. Where there is no pitch
// (breath, consonants, silence) the samples come out untouched.
namespace Autotune
{
struct Fixed { double from, to; int note; }; // seconds of the recording, and the note chosen by hand for them

struct Settings
{
    int mode = 0; // index into modeNames
    int key = 0;  // 0: every semitone, 1..12: C..B major, 13..24: C..B minor
    std::vector<Fixed> fixed = {}; // by time, never overlapping; the rest goes to the nearest note of the key

    // [from, to) goes to `note` whatever the key; note < 0: back to automatic.
    void setNote (double from, double to, int note)
    {
        constexpr double tiny = 0.001; // times read back from a song file differ in the last digits: no slivers
        std::vector<Fixed> next;
        for (const auto& f : fixed) // what was chosen before stays outside [from, to)
        {
            if (f.from < from - tiny) next.push_back ({ f.from, juce::jmin (f.to, from), f.note });
            if (f.to > to + tiny) next.push_back ({ juce::jmax (f.from, to), f.to, f.note });
        }
        if (note >= 0) next.push_back ({ from, to, note });
        std::sort (next.begin(), next.end(), [] (const Fixed& a, const Fixed& b) { return a.from < b.from; });
        fixed = std::move (next);
    }
};

inline const juce::StringArray modeNames { "Off", "Natural", "Strong", "Robot" };
constexpr double glide[] { 0.0, 0.08, 0.025, 0.0 }; // seconds to reach the note, per mode: slow keeps vibrato and slides
constexpr double around[] { 0.0, 0.09, 0.05, 0.02 }; // the note is chosen on the average pitch this many seconds either side: a wide vibrato is one note
constexpr int keys = 25;

inline juce::String keyName (int key)
{
    return key <= 0 ? juce::String ("Any note") : juce::MidiMessage::getMidiNoteName (59 + key - (key > 12 ? 12 : 0), true, false, 3) + (key > 12 ? " minor" : " major");
}

inline bool inKey (int note, int key)
{
    if (key <= 0) return true;
    const int degree = ((note - (key - 1)) % 12 + 12) % 12; // key 1 and key 13 are both C
    return ((key > 12 ? 0b010110101101 : 0b101010110101) >> degree & 1) != 0; // bit n: n semitones above the root
}

inline int nearestNote (double pitch, int key)
{
    int best = 0;
    double dist = 1e9;
    for (int n = (int) std::floor (pitch) - 2; n <= (int) std::floor (pitch) + 3; ++n)
        if (inKey (n, key) && std::abs (n - pitch) < dist) { dist = std::abs (n - pitch); best = n; }
    return best;
}

inline double toHz (double pitch) { return 440.0 * std::exp2 ((pitch - 69.0) / 12.0); }

constexpr double hopSeconds = 0.005;

// Pitch as a MIDI note number (with decimals) every hopSeconds; 0 = no pitch there.
inline std::vector<double> findPitch (const std::vector<float>& x, double rate)
{
    constexpr double lowest = 70.0, highest = 1000.0; // Hz
    const int len = (int) x.size(), D = juce::jmax (1, (int) std::lround (rate / 12000.0)); // rough search at ~12 kHz, then refined at the full rate
    std::vector<float> low ((size_t) (len / D + 1), 0.0f);
    for (int i = 0; i < (int) low.size(); ++i)
        for (int k = 1 - D; k < D; ++k)
            if (const int p = i * D + k; p >= 0 && p < len) low[(size_t) i] += x[(size_t) p] * (float) (D - std::abs (k)) / (float) (D * D);

    const double lowRate = rate / D;
    const int minLag = (int) (lowRate / highest), maxLag = (int) (lowRate / lowest), W = (int) (0.025 * lowRate), fineW = (int) (0.02 * rate);
    std::vector<double> pitch ((size_t) (len / (hopSeconds * rate)) + 1, 0.0), d ((size_t) maxLag + 2), fine ((size_t) (2 * D + 3));
    for (size_t f = 0; f < pitch.size(); ++f)
    {
        const int centre = (int) ((double) f * hopSeconds * rate), c = centre / D;
        if (c - (W + maxLag) / 2 - 1 < 0 || c + (W + maxLag) / 2 + 2 >= (int) low.size()) continue;
        double energy = 0;
        for (int j = -W / 2; j < W / 2; ++j) energy += low[(size_t) (c + j)] * low[(size_t) (c + j)];
        if (energy < W * 1e-5) continue; // below -50 dB: room noise

        double sum = 0;
        d[0] = 1.0;
        for (int lag = 1; lag <= maxLag + 1; ++lag)
        {
            const float* a = low.data() + c - (W + lag) / 2;
            float s = 0;
            for (int j = 0; j < W; ++j) { const float e = a[j] - a[j + lag]; s += e * e; }
            sum += s;
            d[(size_t) lag] = sum > 0 ? s * lag / sum : 1.0;
        }
        int lag = 0;
        for (int l = juce::jmax (2, minLag); l <= maxLag && lag == 0; ++l) // the first clear dip: a later one is an octave too low
            if (d[(size_t) l] < 0.15 && d[(size_t) l] <= d[(size_t) l + 1]) lag = l;
        if (lag == 0) continue;

        const int first = lag * D - D - 1, start = centre - (fineW + lag * D) / 2;
        if (first < 1 || start < 0 || start + fineW + first + (int) fine.size() >= len) continue;
        size_t m = 0;
        for (size_t k = 0; k < fine.size(); ++k)
        {
            const float *a = x.data() + start, *b = a + first + k;
            float s = 0;
            for (int j = 0; j < fineW; ++j) { const float e = a[j] - b[j]; s += e * e; }
            fine[k] = s;
            if (fine[k] < fine[m]) m = k;
        }
        double exact = first + (double) m;
        if (m > 0 && m + 1 < fine.size())
            if (const double bend = fine[m - 1] - 2 * fine[m] + fine[m + 1]; bend > 0) exact += 0.5 * (fine[m - 1] - fine[m + 1]) / bend;
        pitch[f] = 69.0 + 12.0 * std::log2 (rate / exact / 440.0);
    }

    // One stray frame (an octave slip) is replaced by its neighbours; a pitch shorter than 30 ms is a noise, not a note
    const auto raw = pitch;
    for (size_t f = 2; f + 2 < raw.size(); ++f)
    {
        std::array<double, 5> w { raw[f - 2], raw[f - 1], raw[f], raw[f + 1], raw[f + 2] };
        if (*std::min_element (w.begin(), w.end()) <= 0.0) continue;
        std::nth_element (w.begin(), w.begin() + 2, w.end());
        if (std::abs (raw[f] - w[2]) > 1.0) pitch[f] = w[2];
    }
    for (size_t f = 0; f < pitch.size();)
    {
        size_t e = f;
        while (e < pitch.size() && pitch[e] > 0.0) ++e;
        if (e - f < 6) std::fill (pitch.begin() + (long) f, pitch.begin() + (long) e, 0.0);
        f = e + 1;
    }
    return pitch;
}

struct Target { int note = -1, fixed = -1; }; // -1: no pitch there; not chosen by hand (else index into Settings::fixed)

// The note each frame of `pitch` is pulled to.
inline std::vector<Target> targets (const std::vector<double>& pitch, const Settings& s)
{
    std::vector<Target> out (pitch.size());
    const int reach = (int) std::lround (around[s.mode] / hopSeconds);
    int note = -1;
    for (size_t f = 0; f < pitch.size(); ++f)
    {
        if (pitch[f] <= 0.0) { note = -1; continue; }
        double sum = pitch[f];
        int count = 1;
        for (const int dir : { -1, 1 })
            for (int k = 1; k <= reach; ++k, ++count)
            {
                const int g = (int) f + dir * k;
                if (g < 0 || g >= (int) pitch.size() || pitch[(size_t) g] <= 0.0) break; // only this breath's
                sum += pitch[(size_t) g];
            }
        const double mean = sum / count;
        const int closest = nearestNote (mean, s.key);
        if (note < 0 || std::abs (mean - closest) + 0.2 < std::abs (mean - note)) note = closest; // halfway between two notes: no flutter
        out[f].note = note;
    }
    for (size_t k = 0; k < s.fixed.size(); ++k)
        for (auto f = (size_t) std::ceil (s.fixed[k].from / hopSeconds - 1e-6); f < out.size() && (double) f * hopSeconds < s.fixed[k].to - 1e-6; ++f)
            if (out[f].note >= 0) out[f] = { s.fixed[k].note, (int) k };
    return out;
}

struct Block { double from, to; int note; bool fixed; }; // seconds of the recording: one note of the voice

inline std::vector<Block> blocks (const std::vector<Target>& t)
{
    std::vector<Block> out;
    for (size_t f = 0; f < t.size();)
    {
        size_t e = f + 1;
        while (e < t.size() && t[e].note == t[f].note && t[e].fixed == t[f].fixed) ++e;
        if (t[f].note >= 0) out.push_back ({ (double) f * hopSeconds, (double) e * hopSeconds, t[f].note, t[f].fixed >= 0 });
        f = e;
    }
    return out;
}

// Semitones to add at each frame of `pitch`.
inline std::vector<double> correction (const std::vector<double>& pitch, const Settings& s)
{
    std::vector<double> out (pitch.size(), 0.0);
    const auto to = targets (pitch, s);
    const double tau = glide[s.mode], step = tau > 0.0 ? 1.0 - std::exp (-hopSeconds / tau) : 1.0;
    double now = 0.0;
    for (size_t f = 0; f < pitch.size(); ++f)
    {
        now += ((to[f].note >= 0 ? to[f].note - pitch[f] : 0.0) - now) * step;
        if (to[f].note >= 0) out[f] = now;
    }
    return out;
}

inline std::vector<float> toMono (const juce::AudioBuffer<float>& in)
{
    std::vector<float> mono ((size_t) in.getNumSamples(), 0.0f);
    for (int c = 0; c < in.getNumChannels(); ++c)
        juce::FloatVectorOperations::addWithMultiply (mono.data(), in.getReadPointer (c), 1.0f / (float) in.getNumChannels(), in.getNumSamples());
    return mono;
}

// `in` tuned: same length and channels. Mode 0 gives an empty buffer. pitch: findPitch of `in`.
inline juce::AudioBuffer<float> process (const juce::AudioBuffer<float>& in, double rate, const Settings& s, const std::vector<double>& pitch)
{
    const int len = in.getNumSamples(), chans = in.getNumChannels();
    if (s.mode <= 0 || s.mode >= modeNames.size() || len == 0) return { chans, 0 };
    const auto mono = toMono (in);
    const auto shift = correction (pitch, s);
    const double hop = hopSeconds * rate;
    auto at = [&] (const std::vector<double>& v, double pos) // between two frames that both have a pitch: in between
    {
        const auto f = juce::jmin (pitch.size() - 1, (size_t) (pos / hop));
        const double u = pos / hop - (double) f;
        return pitch[f] > 0.0 && f + 1 < pitch.size() && pitch[f + 1] > 0.0 ? v[f] + u * (v[f + 1] - v[f]) : v[f];
    };

    struct Mark { double pos; bool voiced; }; // one per period of the voice; every 5 ms, on whole samples, elsewhere
    std::vector<Mark> marks;
    for (double pos = 0; pos < len;)
    {
        const double p = at (pitch, pos);
        const bool voiced = p > 0.0, before = ! marks.empty() && marks.back().voiced;
        if (voiced && ! before) // a note begins: on the peak of its first period
        {
            const int a = (int) pos, b = juce::jmin (len, a + (int) (rate / toHz (p)));
            pos = (double) (std::max_element (mono.begin() + a, mono.begin() + b, [] (float x, float y) { return std::abs (x) < std::abs (y); }) - mono.begin());
        }
        if (! voiced) pos = std::ceil (pos);
        marks.push_back ({ pos, voiced });
        pos += voiced ? rate / toHz (p) : std::floor (hop);
    }

    // The new marks: from[i] is heard at to. Between two of them, one period fades into the next;
    // set further apart than a period, each fades within its own: a longer fade would let the old pitch through.
    juce::AudioBuffer<float> out (chans, len);
    size_t from = 0;
    double to = marks[0].pos;
    if (to > 0.0) for (int c = 0; c < chans; ++c) out.copyFrom (c, 0, in, c, 0, juce::jmin (len, (int) std::ceil (to)));
    while (to < len)
    {
        size_t next = from + 1;
        double nextTo = next < marks.size() ? marks[next].pos : (double) len;
        if (marks[from].voiced)
        {
            const double src = marks[from].pos, gap = rate / toHz (at (pitch, src) + at (shift, src));
            nextTo = to + gap;
            next = from;
            while (next + 1 < marks.size() && std::abs (marks[next + 1].pos - nextTo) <= std::abs (marks[next].pos - nextTo)) ++next;
            if (! marks[next].voiced) // the note ends: back in step with the original
            {
                while (next > 0 && ! marks[next - 1].voiced && marks[next - 1].pos > to + gap * 0.5) --next;
                while (next < marks.size() && marks[next].pos <= to + gap * 0.5) ++next;
                nextTo = next < marks.size() ? marks[next].pos : (double) len;
            }
        }
        const double shiftA = marks[from].pos - to, shiftB = next < marks.size() ? marks[next].pos - nextTo : 0.0, width = nextTo - to;
        auto period = [&] (size_t m) { return m < marks.size() && marks[m].voiced ? juce::jmin (width, rate / toHz (at (pitch, marks[m].pos))) : width; };
        const double fadeA = period (from), fadeB = period (next);
        const int n0 = (int) std::ceil (to), n1 = juce::jmin (len, (int) std::ceil (nextTo));
        for (int c = 0; c < chans; ++c)
        {
            const float* x = in.getReadPointer (c);
            if (shiftA == 0.0 && shiftB == 0.0) { std::copy (x + n0, x + n1, out.getWritePointer (c) + n0); continue; }
            auto read = [&] (double p) // cubic between samples
            {
                const int i = (int) std::floor (p);
                const float u = (float) (p - i);
                auto v = [&] (int k) { return x[juce::jlimit (0, len - 1, k)]; };
                if (u == 0.0f) return v (i);
                const float a = v (i - 1), b = v (i), d = v (i + 1), e = v (i + 2);
                return b + 0.5f * u * (d - a + u * (2 * a - 5 * b + 4 * d - e + u * (3 * (b - d) + e - a)));
            };
            for (int n = n0; n < n1; ++n)
            {
                auto fade = [] (double u) { const float v = (float) juce::jlimit (0.0, 1.0, u); return v * v * (3 - 2 * v); };
                out.setSample (c, n, fade (1.0 - (n - to) / fadeA) * read (n + shiftA) + fade (1.0 - (nextTo - n) / fadeB) * read (n + shiftB));
            }
        }
        from = next;
        to = nextTo;
        if (from >= marks.size()) break;
    }
    return out;
}

inline juce::AudioBuffer<float> process (const juce::AudioBuffer<float>& in, double rate, const Settings& s)
{
    return process (in, rate, s, s.mode > 0 ? findPitch (toMono (in), rate) : std::vector<double>());
}
} // namespace Autotune
