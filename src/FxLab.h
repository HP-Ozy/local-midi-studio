#pragma once
#include "Song.h"
#include <random>
#include <set>
#include <thread>

// The effects' laboratory: measures a sound, says what could be better, tries chains, compares them at the same perceived loudness
// and remembers. No AI model in here: any agent, or the button in the window, uses the same functions and the same files.
// Memory (Documents\LocalMIDIStudio\Memoria effetti, text, only ever added to):
//   esperimenti.jsonl  what was MEASURED: sound, chain, numbers before and after, better or worse than leaving it alone
//   ipotesi.jsonl      why a chain was tried: a technical guess, never presented as a result
//   preferenze.jsonl   what the user said after listening
//   profili\*.json     how a reference sound measures, to aim at
namespace FxLab
{
constexpr int version = 1;
constexpr double edges[] { 60, 150, 300, 600, 1200, 2500, 5000, 8000, 15000 };
constexpr size_t bandCount = 8;
using Audio = juce::AudioBuffer<float>;

using Fx::operator""_fx;

inline double db (double power) { return 10.0 * std::log10 (juce::jmax (power, 1e-12)); }

struct Features
{
    double lufs = -120, truePeak = -120, crest = 0, range = 0, width = -120, correlation = 1, monoLoss = 0, noise = -120, dc = 0, voiced = 0, cents = 0; // cents: mean distance from the nearest semitone
    std::array<double, bandCount> bands {}; // dB of each band against the whole
    int key = -1; // 0..11, +12 minor; -1: none found
    juce::var toVar() const
    {
        auto* o = new juce::DynamicObject();
        auto r = [] (double x) { return std::round (x * 100) / 100; };
        o->setProperty ("lufs", r (lufs)); o->setProperty ("truePeakDb", r (truePeak)); o->setProperty ("crestDb", r (crest)); o->setProperty ("rangeDb", r (range));
        o->setProperty ("widthDb", r (width)); o->setProperty ("correlation", r (correlation)); o->setProperty ("monoLossDb", r (monoLoss)); o->setProperty ("noiseDb", r (noise));
        o->setProperty ("voiced", r (voiced)); o->setProperty ("centsOff", r (cents)); o->setProperty ("key", key);
        juce::Array<juce::var> b;
        for (auto x : bands) b.add (r (x));
        o->setProperty ("bandsDb", b);
        return juce::var (o);
    }
    static Features fromVar (const juce::var& v)
    {
        Features f;
        f.lufs = v.getProperty ("lufs", -120.0); f.crest = v.getProperty ("crestDb", 0.0); f.range = v.getProperty ("rangeDb", 0.0); f.width = v.getProperty ("widthDb", -120.0);
        f.voiced = v.getProperty ("voiced", 0.0); f.cents = v.getProperty ("centsOff", 0.0); f.key = v.getProperty ("key", -1);
        if (const auto* b = v["bandsDb"].getArray()) for (size_t k = 0; k < bandCount && (int) k < b->size(); ++k) f.bands[k] = (*b)[(int) k];
        return f;
    }
};

inline Audio stereo (const Audio& in)
{
    Audio out (2, in.getNumSamples());
    for (int c = 0; c < 2; ++c) out.copyFrom (c, 0, in, juce::jmin (c, in.getNumChannels() - 1), 0, in.getNumSamples());
    return out;
}

inline double loudness (const Audio& in, double rate) // integrated LUFS, ITU-R BS.1770-4, gated
{
    Fx::KWeight k;
    k.prepare (rate);
    const int hop = (int) (0.1 * rate), chans = in.getNumChannels(), n = in.getNumSamples();
    std::vector<double> tenth ((size_t) (n / hop), 0.0);
    for (size_t b = 0; b < tenth.size(); ++b)
        for (int i = 0; i < hop; ++i)
            for (int c = 0; c < 2; ++c) { const double y = k.run (c, in.getSample (juce::jmin (c, chans - 1), (int) b * hop + i)); tenth[b] += y * y / hop; }
    std::vector<double> z;
    for (size_t b = 0; b + 4 <= tenth.size(); ++b) z.push_back ((tenth[b] + tenth[b + 1] + tenth[b + 2] + tenth[b + 3]) / 4);
    auto mean = [&] (double gate) { double s = 0; int c = 0; for (auto x : z) if (-0.691 + db (x) > gate) { s += x; ++c; } return c > 0 ? -0.691 + db (s / c) : -120.0; };
    const double first = mean (-70.0);
    return first <= -120 ? first : mean (first - 10.0);
}

inline std::vector<double> spectrum (const Audio& in) // mean power of 4096-sample windows (mid channel), bin 0..2048
{
    constexpr int order = 12, size = 1 << order;
    juce::dsp::FFT fft (order);
    std::vector<float> x ((size_t) size * 2);
    std::vector<double> p ((size_t) size / 2 + 1, 0.0);
    const int chans = in.getNumChannels();
    for (int at = 0; at == 0 || at + size <= in.getNumSamples(); at += size / 2)
    {
        std::fill (x.begin(), x.end(), 0.0f);
        for (int i = 0; i < juce::jmin (size, in.getNumSamples() - at); ++i)
            x[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / size)) * 0.5f * (in.getSample (0, at + i) + in.getSample (chans - 1, at + i));
        fft.performFrequencyOnlyForwardTransform (x.data(), true);
        for (size_t k = 0; k < p.size(); ++k) p[k] += (double) x[k] * x[k];
    }
    return p;
}

// The key whose usual notes fit best (Krumhansl-Kessler profiles over the energy of each note): 0..11 major from C, 12..23 minor.
inline int findKey (const Audio& in, double rate)
{
    const auto p = [&]
    {
        std::array<double, 12> note {};
        constexpr int order = 14, size = 1 << order; // 3 Hz a bin: semitones apart from about 80 Hz up
        juce::dsp::FFT fft (order);
        std::vector<float> x ((size_t) size * 2);
        for (int at = 0; at == 0 || at + size <= in.getNumSamples(); at += size)
        {
            std::fill (x.begin(), x.end(), 0.0f);
            for (int i = 0; i < juce::jmin (size, in.getNumSamples() - at); ++i) x[(size_t) i] = (float) (0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / size)) * in.getSample (0, at + i);
            fft.performFrequencyOnlyForwardTransform (x.data(), true);
            for (int k = (int) (80 * size / rate); k < (int) (1500 * size / rate); ++k)
                note[(size_t) (((int) std::lround (69 + 12 * std::log2 (k * rate / size / 440.0)) % 12 + 12) % 12)] += x[(size_t) k];
        }
        return note;
    }();
    static constexpr double major[] { 6.35, 2.23, 3.48, 2.33, 4.38, 4.09, 2.52, 5.19, 2.39, 3.66, 2.29, 2.88 }, minor[] { 6.33, 2.68, 3.52, 5.38, 2.60, 3.53, 2.54, 4.75, 3.98, 2.69, 3.34, 3.17 };
    auto fit = [&] (const double* prof, int root)
    {
        double mx = 0, my = 0, xy = 0, xx = 0, yy = 0;
        for (int k = 0; k < 12; ++k) { mx += p[(size_t) k] / 12; my += prof[k] / 12; }
        for (int k = 0; k < 12; ++k) { const double a = p[(size_t) ((k + root) % 12)] - mx, b = prof[k] - my; xy += a * b; xx += a * a; yy += b * b; }
        return xx > 0 ? xy / std::sqrt (xx * yy) : -1.0;
    };
    int best = -1;
    double most = 0.3; // under this no key stands out
    for (int k = 0; k < 24; ++k) if (const double f = fit (k < 12 ? major : minor, k % 12); f > most) { most = f; best = k; }
    return best;
}

inline Features analyse (const Audio& in, double rate)
{
    Features f;
    const int n = in.getNumSamples(), last = in.getNumChannels() - 1;
    if (n == 0) return f;
    f.lufs = loudness (in, rate);
    double ll = 0, rr = 0, lr = 0, mean = 0;
    for (int i = 0; i < n; ++i) { const double a = in.getSample (0, i), b = in.getSample (last, i); ll += a * a; rr += b * b; lr += a * b; mean += a; }
    f.dc = mean / n;
    const double power = (ll + rr) / (2.0 * n), mid = (ll + rr + 2 * lr) / (4.0 * n), side = (ll + rr - 2 * lr) / (4.0 * n);
    if (power < 1e-12) return f;
    f.correlation = ll > 0 && rr > 0 ? lr / std::sqrt (ll * rr) : 1.0;
    f.width = db (side / juce::jmax (mid, 1e-12));
    f.monoLoss = db (power) - db (mid);
    { // peaks between the samples: 4 times the rate
        const auto wide = stereo (in);
        Fx::Over over; over.prepare();
        float top = 0;
        for (int at = 0; at < n; at += Fx::grid)
        {
            float l[Fx::grid] {}, r[Fx::grid] {}, *ch[] { l, r };
            const int k = juce::jmin (Fx::grid, n - at);
            std::copy_n (wide.getReadPointer (0, at), k, l); std::copy_n (wide.getReadPointer (1, at), k, r);
            juce::dsp::AudioBlock<float> block (ch, 2, (size_t) Fx::grid);
            const auto range = over.os.processSamplesUp (block).findMinAndMax();
            top = juce::jmax (top, std::abs (range.getStart()), std::abs (range.getEnd()));
        }
        f.truePeak = 2 * db (juce::jmax (top, in.getMagnitude (0, n)));
    }
    f.crest = 2 * db (in.getMagnitude (0, n)) - db (power);
    std::vector<double> level;
    for (int at = 0, w = (int) (0.05 * rate); at + w <= n; at += w) { double e = 0; for (int i = at; i < at + w; ++i) e += juce::square ((double) in.getSample (0, i)); level.push_back (db (e / w)); }
    std::sort (level.begin(), level.end());
    if (! level.empty())
    {
        auto at = [&] (double q) { return level[(size_t) (q * (double) (level.size() - 1))]; };
        f.noise = at (0.03);
        std::vector<double> loud;
        for (auto x : level) if (x > at (0.95) - 30) loud.push_back (x); // pauses don't count
        f.range = loud[(size_t) (0.95 * (double) (loud.size() - 1))] - loud[(size_t) (0.1 * (double) (loud.size() - 1))];
    }
    const auto p = spectrum (in);
    const double bin = rate / 4096.0;
    double all = 0;
    for (auto x : p) all += x;
    for (size_t b = 0; b < bandCount; ++b)
    {
        double e = 0;
        for (size_t k = 0; k < p.size(); ++k) if ((double) k * bin >= edges[b] && (double) k * bin < edges[b + 1]) e += p[k];
        f.bands[b] = juce::jmax (-80.0, db (e / juce::jmax (all, 1e-12)));
    }
    const auto pitch = Autotune::findPitch (Autotune::toMono (in), rate);
    int voiced = 0;
    for (auto x : pitch) if (x > 0) { ++voiced; f.cents += 100 * std::abs (x - std::round (x)); }
    f.voiced = pitch.empty() ? 0 : (double) voiced / (double) pitch.size();
    if (voiced > 0) f.cents /= voiced;
    f.key = findKey (in, rate);
    return f;
}

// A chain on a whole file: the effects' delay taken off, their tail left on. `key`: what the sidechains hear (any track number), may be empty.
inline Audio apply (const Audio& in, double rate, const Fx::Chain& chain, double bpm = 120.0, const Audio* key = nullptr, bool keepLength = false)
{
    auto rack = std::make_unique<Fx::Rack>();
    rack->prepare (rate);
    rack->set (chain);
    const int late = rack->latency(), total = in.getNumSamples() + (keepLength ? 0 : (int) (rack->tail (bpm) * rate));
    const auto wide = stereo (in);
    Audio out (2, total), block (2, 512), side (2, 512);
    const float* keys[Song::maxTracks][2];
    for (auto& k : keys) for (int c = 0; c < 2; ++c) k[c] = side.getReadPointer (c);
    for (int p = 0; p < total + late; p += 512)
    {
        block.clear(); side.clear();
        for (int c = 0; c < 2; ++c)
        {
            if (const int n = juce::jmin (512, in.getNumSamples() - p); n > 0) block.copyFrom (c, 0, wide, c, p, n);
            if (key != nullptr) if (const int n = juce::jmin (512, key->getNumSamples() - p); n > 0) side.copyFrom (c, 0, *key, juce::jmin (c, key->getNumChannels() - 1), p, n);
        }
        Fx::Moment m;
        m.bpm = bpm; m.time = p / rate; m.running = true; m.keys = key != nullptr ? keys : nullptr;
        rack->process (block.getWritePointer (0), block.getWritePointer (1), 512, m);
        for (int k = juce::jmax (0, late - p); k < 512 && p + k - late < total; ++k) for (int c = 0; c < 2; ++c) out.setSample (c, p + k - late, block.getSample (c, k));
    }
    return out;
}

// ---------------------------------------------------------------- what could be better

struct Problem { juce::String id, text, guess; double severity; }; // text: what was measured; guess: what to try and why

inline std::vector<Problem> diagnose (const Features& f)
{
    std::vector<Problem> out;
    auto say = [&] (const char* id, double severity, const juce::String& text, const juce::String& guess) { if (severity > 0) out.push_back ({ id, text, guess, juce::jmin (3.0, severity) }); };
    auto n = [] (double x) { return juce::String (x, 1).replaceCharacter ('.', ','); };
    const double lows = f.bands[0], highs = db (std::pow (10, f.bands[6] / 10) + std::pow (10, f.bands[7] / 10));
    const bool voice = f.voiced > 0.35;
    if (voice) say ("stonato", (f.cents - 12) / 6, "In media " + n (f.cents) + " centesimi fuori dalla nota.", "Intonazione: portarla sulle note della tonalità."_fx);
    if (voice) say ("rimbombo", (lows + 13) / 5, "Sotto 150 Hz c'è "_fx + n (-lows) + " dB meno del totale: tanto per una voce.", "Togliere i bassi sotto la voce lascia spazio a basso e cassa.");
    say ("spento", (-22 - highs) / 8, "Sopra 5 kHz c'è "_fx + n (-highs) + " dB meno del totale.", "Alzare gli alti; se nella registrazione non ci sono, crearli con l'eccitatore.");
    say ("irregolare", (f.range - 13) / 5, "Tra momenti piani e forti passano " + n (f.range) + " dB.", "Un compressore li avvicina.");
    if (f.lufs > -100) say ("asciutto", f.width < -35 ? 0.6 : 0.0, "Il suono è tutto al centro (lati "_fx + n (f.width) + " dB).", "Una stanza corta o un'eco leggera gli danno un posto.");
    say ("fase", (f.monoLoss - 3) / 2, "In mono si perdono " + n (f.monoLoss) + " dB.", "Meno larghezza nelle code.");
    say ("picchi", f.truePeak > -0.1 ? 1.0 : 0.0, "Picco vero a " + n (f.truePeak) + " dB: al limite.", "Abbassare prima degli effetti.");
    std::sort (out.begin(), out.end(), [] (auto& a, auto& b) { return a.severity > b.severity; });
    return out;
}

// How far from what is wanted, in dB-like units; 0 is there. With a profile: from its numbers. Without: from having no problems.
inline double distance (const Features& f, const Features* aim)
{
    double d = 0;
    if (aim != nullptr)
    {
        for (size_t b = 0; b < bandCount; ++b) d += juce::square (juce::jlimit (-20.0, 20.0, f.bands[b] - aim->bands[b])) / (double) bandCount;
        d = std::sqrt (d) + 0.25 * std::abs (f.crest - aim->crest) + 0.2 * std::abs (f.range - aim->range) + 0.08 * std::abs (juce::jmax (-50.0, f.width) - juce::jmax (-50.0, aim->width));
        if (f.voiced > 0.35) d += 0.15 * juce::jmax (0.0, f.cents - aim->cents);
    }
    else for (const auto& p : diagnose (f)) d += 2 * p.severity;
    return d + 2 * juce::jmax (0.0, f.monoLoss - 3);
}

// ---------------------------------------------------------------- memory

inline juce::File memoryFolder() { return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("LocalMIDIStudio/Memoria effetti"); }

inline bool addLine (const juce::File& f, const juce::var& v)
{
    f.getParentDirectory().createDirectory();
    juce::FileOutputStream out (f); // at the end: nothing already written is touched
    return out.openedOk() && out.writeText (juce::JSON::toString (v, true) + "\n", false, false, nullptr);
}
inline std::vector<juce::var> lines (const juce::File& f)
{
    std::vector<juce::var> out;
    juce::StringArray all;
    f.readLines (all);
    for (auto& l : all) if (auto v = juce::JSON::parse (l); v.isObject()) out.push_back (v); // a damaged line is left out, not fatal
    return out;
}

inline double unlike (const Features& a, const Features& b) // between two sounds: under about 6 they are the same kind
{
    double d = 0;
    for (size_t k = 0; k < bandCount; ++k) d += juce::square (juce::jlimit (-25.0, 25.0, a.bands[k] - b.bands[k])) / (double) bandCount;
    return std::sqrt (d) + 8 * std::abs (a.voiced - b.voiced) + 0.2 * std::abs (a.crest - b.crest);
}
inline double unlike (const Fx::Chain& a, const Fx::Chain& b) // between two chains: 0 the same .. 1 nothing in common
{
    double same = 0;
    for (const auto& x : a)
        for (const auto& y : b)
            if (x.type == y.type)
            {
                double d = 0;
                const auto& p = Fx::types()[(size_t) x.type].params;
                for (size_t k = 0; k < p.size(); ++k) d += std::abs (p[k].turn (x.v[k]) - p[k].turn (y.v[k])) / (double) p.size();
                same += juce::jmax (0.0, 1 - 3 * d);
                break;
            }
    return 1 - same / juce::jmax<double> (1, (double) juce::jmax (a.size(), b.size()));
}

struct Memory
{
    struct Entry { juce::String id, sound, print; Features before; Fx::Chain chain; double gain = 0; bool good = false; double vote = 0; int votes = 0; };
    std::vector<Entry> entries;

    explicit Memory (const juce::File& folder = memoryFolder())
    {
        std::map<juce::String, std::pair<double, int>> votes;
        for (auto& v : lines (folder.getChildFile ("preferenze.jsonl"))) { auto& x = votes[v["experiment"].toString()]; x.first += juce::jlimit (-1.0, 1.0, (double) v["vote"]); ++x.second; }
        for (auto& v : lines (folder.getChildFile ("esperimenti.jsonl")))
        {
            Entry e { v["id"].toString(), v["sound"].toString(), v["print"].toString(), Features::fromVar (v["before"]), {}, (double) v["improvement"], (bool) v["better"] };
            if ((int) v["version"] != version || Fx::fromVar (v["chain"], e.chain).isNotEmpty() || e.chain.empty()) continue;
            if (const auto it = votes.find (e.id); it != votes.end()) { e.vote = it->second.first / it->second.second; e.votes = it->second.second; }
            entries.push_back (std::move (e));
        }
    }

    // What the user thinks of chains like this on sounds like this: -1..1, 0 when nothing similar was ever judged.
    double taste (const Features& f, const Fx::Chain& c) const
    {
        double s = 0, w = 0;
        for (const auto& e : entries)
            if (e.votes > 0)
                if (const double near = juce::jmax (0.0, 1 - unlike (f, e.before) / 12) * juce::jmax (0.0, 1 - unlike (c, e.chain)); near > 0.1) { s += near * e.vote; w += near; }
        return w > 0 ? s / juce::jmax (1.0, w) : 0.0;
    }

    // Chains worth trying again on a sound like this one: they measured better, and nobody disliked them.
    std::vector<const Entry*> similar (const Features&, size_t) const&& = delete; // they point into this memory: it must outlive them
    std::vector<const Entry*> similar (const Features& f, size_t most) const&
    {
        std::vector<std::pair<double, const Entry*>> near;
        for (const auto& e : entries) if (e.good && e.vote >= 0) if (const double d = unlike (f, e.before); d < 6) near.push_back ({ d - 3 * e.vote, &e });
        std::sort (near.begin(), near.end(), [] (auto& a, auto& b) { return a.first < b.first; });
        std::vector<const Entry*> out;
        for (auto& [d, e] : near) if (out.size() < most && std::none_of (out.begin(), out.end(), [e = e] (auto* o) { return unlike (o->chain, e->chain) < 0.1; })) out.push_back (e);
        return out;
    }

    // On how many different sounds an effect measured better, out of how many: the only thing here that may be called a rule, and only from 3 up.
    juce::var rules() const
    {
        std::map<int, std::pair<std::set<juce::String>, std::set<juce::String>>> seen;
        for (const auto& e : entries) for (const auto& s : e.chain) { seen[s.type].second.insert (e.print); if (e.good) seen[s.type].first.insert (e.print); }
        juce::Array<juce::var> out;
        for (auto& [type, x] : seen)
        {
            auto* o = new juce::DynamicObject();
            const int good = (int) x.first.size(), all = (int) x.second.size();
            o->setProperty ("fx", Fx::types()[(size_t) type].id); o->setProperty ("betterOnSounds", good); o->setProperty ("triedOnSounds", all);
            o->setProperty ("standing", good >= 3 && good * 4 >= all * 3 ? "conferma su suoni diversi" : "caso singolo o incerto");
            out.add (juce::var (o));
        }
        return out;
    }
};

inline bool vote (const juce::String& experiment, double v, const juce::String& words, const juce::File& folder = memoryFolder())
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("version", version); o->setProperty ("kind", "preferenza"); o->setProperty ("experiment", experiment); o->setProperty ("vote", juce::jlimit (-1.0, 1.0, v));
    o->setProperty ("words", words); o->setProperty ("time", juce::Time::getCurrentTime().toISO8601 (true));
    return addLine (folder.getChildFile ("preferenze.jsonl"), juce::var (o));
}

// ---------------------------------------------------------------- trying

struct Trial { juce::String id, why; Fx::Chain chain; Features after; double distance = 0, taste = 0; bool fromMemory = false; };
struct Session { Features before; std::vector<Problem> problems; double start = 0; std::vector<Trial> trials; }; // best first; start: the distance of the untouched sound

// From what was found, a chain in the order of a vocal strip: tune, tone, level, colour, space.
inline Fx::Chain propose (const Features& f, const std::vector<Problem>& found, const Features* aim)
{
    auto has = [&] (const char* id) { return std::any_of (found.begin(), found.end(), [id] (auto& p) { return p.id == id; }); };
    auto slot = [] (const char* id, std::initializer_list<std::pair<const char*, double>> v) { auto s = Fx::newSlot (Fx::typeIndex (id)); for (auto [k, x] : v) s.v[(size_t) Fx::paramIndex (s.type, k)] = (float) x; return s; };
    Fx::Chain c;
    if (has ("stonato")) c.push_back (slot ("autopitch", { { "key", f.key >= 0 ? f.key % 12 : 0 }, { "scale", f.key < 0 ? 0 : f.key < 12 ? 1 : 2 }, { "amount", 80 } }));
    if (aim != nullptr)
    {
        auto lift = [&] (int a, int b) { double s = 0; for (int k = a; k <= b; ++k) s += (aim->bands[(size_t) k] - f.bands[(size_t) k]) / (b - a + 1); return juce::jlimit (-14.0, 14.0, 0.8 * s); };
        c.push_back (slot ("eq3", { { "low", lift (0, 1) }, { "mid", lift (3, 4) }, { "high", lift (6, 7) }, { "midHz", 1500 }, { "cut", f.voiced > 0.35 ? 80 : 20 } }));
    }
    else if (has ("rimbombo") || has ("spento")) c.push_back (slot ("eq3", { { "low", has ("rimbombo") ? -4 : 0 }, { "high", has ("spento") ? 9 : 0 }, { "cut", has ("rimbombo") ? 90 : 20 } }));
    if (has ("irregolare") || (aim != nullptr && f.range > aim->range + 1)) c.push_back (slot ("compressor", { { "threshold", f.lufs - 2 }, { "ratio", 4 } }));
    if (has ("spento") || (aim != nullptr && aim->bands[7] > f.bands[7] + 8)) c.push_back (slot ("exciter", { { "hz", 3500 }, { "amount", 50 } }));
    if (has ("asciutto") && (aim == nullptr || aim->width > -35)) c.push_back (slot ("reverb", { { "decay", 1.2 }, { "mix", 14 } }));
    return c;
}

inline Audio loudest (const Audio& in, double rate, double seconds) // the liveliest piece: enough to judge, quick to try
{
    const int n = (int) (seconds * rate), step = (int) (0.5 * rate);
    if (in.getNumSamples() <= n) return stereo (in);
    int best = 0;
    double most = -1;
    for (int at = 0; at + n <= in.getNumSamples(); at += step) { const double e = in.getRMSLevel (0, at, n); if (e > most) { most = e; best = at; } }
    Audio out (2, n);
    for (int c = 0; c < 2; ++c) out.copyFrom (c, 0, in, juce::jmin (c, in.getNumChannels() - 1), best, n);
    return out;
}

// Tries `count` chains on the sound and writes every one, failures too, into the memory. `stop`, `progress`: for a window.
inline Session explore (const Audio& whole, double rate, const juce::String& name, const Features* aim = nullptr, int count = 24, double bpm = 120.0, const juce::File& folder = memoryFolder(),
                        const std::atomic<bool>* stop = nullptr, std::atomic<int>* progress = nullptr)
{
    const auto piece = loudest (whole, rate, 6.0);
    const Memory memory (folder);
    Session s;
    s.before = analyse (piece, rate);
    s.problems = diagnose (s.before);
    s.start = distance (s.before, aim);
    if (s.before.lufs <= -100) return s; // silence
    std::mt19937 random (1234); // the same sound gives the same trials: a result can be checked
    juce::uint64 print = 1469598103934665603ull;
    for (int i = 0; i < piece.getNumSamples(); i += 7) print = (print ^ (juce::uint64) (juce::int64) std::lround (piece.getSample (0, i) * 32767)) * 1099511628211ull;

    auto judge = [&] (std::vector<Trial>& batch) // four at a time: the window and the song keep the other cores
    {
        std::atomic<size_t> next { 0 };
        auto work = [&]
        {
            for (size_t i; (i = next++) < batch.size();)
            {
                if (stop != nullptr && stop->load()) return;
                auto& t = batch[i];
                auto heard = apply (piece, rate, t.chain, bpm, nullptr, true);
                const double off = s.before.lufs - loudness (heard, rate);
                heard.applyGain (Fx::toGain ((float) juce::jlimit (-24.0, 24.0, off))); // as loud as the original: louder always seems better
                t.after = analyse (heard, rate);
                t.distance = distance (t.after, aim);
                t.taste = memory.taste (s.before, t.chain);
                t.chain.back().v[Fx::gainAt] = juce::jlimit (-24.0f, 24.0f, t.chain.back().v[Fx::gainAt] + (float) off);
                if (progress != nullptr) ++*progress;
            }
        };
        std::vector<std::thread> pool;
        for (int k = 0; k < juce::jlimit (1, 4, juce::SystemStats::getNumCpus() / 2); ++k) pool.emplace_back (work);
        for (auto& t : pool) t.join();
        for (auto& t : batch) if (t.distance > 0 || t.after.lufs > -120) s.trials.push_back (std::move (t));
        std::sort (s.trials.begin(), s.trials.end(), [] (auto& a, auto& b) { return a.distance - 1.5 * a.taste < b.distance - 1.5 * b.taste; });
    };

    std::vector<Trial> batch;
    juce::String why;
    for (auto& p : s.problems) why << p.guess << " ";
    auto base = propose (s.before, s.problems, aim);
    if (base.empty()) base.push_back (Fx::newSlot (Fx::typeIndex ("tape"))); // nothing wrong: a little colour is the only thing left to try
    batch.push_back ({ {}, why.trim(), base });
    for (auto* e : memory.similar (s.before, 4)) batch.push_back ({ {}, "Ha funzionato su un suono simile (" + e->sound + ").", e->chain, {}, 0, 0, true });
    for (auto id : { "tape", "graphiceq", "delay" }) { auto c = base; if (c.size() < 6) { c.push_back (Fx::newSlot (Fx::typeIndex (id))); batch.push_back ({ {}, "La stessa catena con " + Fx::types()[(size_t) c.back().type].name.toLowerCase() + ".", c }); } }
    if (base.size() > 1) for (size_t k = 0; k < base.size(); ++k) { auto c = base; const auto n = Fx::types()[(size_t) c[k].type].name.toLowerCase(); c.erase (c.begin() + (long) k); batch.push_back ({ {}, "La stessa catena senza " + n + ": serve davvero?", c }); }
    if ((int) batch.size() > count) batch.resize ((size_t) count);
    judge (batch);
    for (double spread = 0.14; (int) s.trials.size() < count && ! (stop != nullptr && stop->load()); spread *= 0.75) // around the best so far, closer and closer
    {
        batch.clear();
        for (int k = 0; k < juce::jmin (8, count - (int) s.trials.size()); ++k)
        {
            Trial t { {}, "Variazione della migliore.", s.trials[(size_t) (k % juce::jmin (2, (int) s.trials.size()))].chain };
            for (auto& x : t.chain)
            {
                const auto& p = Fx::types()[(size_t) x.type].params;
                for (size_t q = 0; q < p.size(); ++q) if (p[q].choices.isEmpty()) x.v[q] = p[q].value (p[q].turn (x.v[q]) + (float) std::normal_distribution<double> (0, spread) (random));
            }
            batch.push_back (std::move (t));
        }
        judge (batch);
    }

    const auto when = juce::Time::getCurrentTime();
    for (size_t i = 0; i < s.trials.size(); ++i)
    {
        auto& t = s.trials[i];
        t.id = when.formatted ("%Y%m%d-%H%M%S-") + juce::String::toHexString ((juce::int64) (print & 0xffff)) + "-" + juce::String ((int) i + 1);
        auto* o = new juce::DynamicObject();
        o->setProperty ("version", version); o->setProperty ("kind", "misura"); o->setProperty ("id", t.id); o->setProperty ("time", when.toISO8601 (true)); o->setProperty ("sound", name); o->setProperty ("print", juce::String::toHexString ((juce::int64) print));
        o->setProperty ("aim", aim != nullptr ? "profilo" : "nessun problema"); o->setProperty ("chain", Fx::toVar (t.chain)); o->setProperty ("before", s.before.toVar()); o->setProperty ("after", t.after.toVar());
        o->setProperty ("improvement", s.start - t.distance); o->setProperty ("better", t.distance < s.start - 0.3);
        addLine (folder.getChildFile ("esperimenti.jsonl"), juce::var (o));
        auto* g = new juce::DynamicObject();
        g->setProperty ("version", version); g->setProperty ("kind", "ipotesi"); g->setProperty ("experiment", t.id); g->setProperty ("why", t.why); g->setProperty ("held", t.distance < s.start - 0.3);
        addLine (folder.getChildFile ("ipotesi.jsonl"), juce::var (g));
    }
    return s;
}

inline juce::var toVar (const Session& s)
{
    auto* o = new juce::DynamicObject();
    juce::Array<juce::var> found, trials;
    for (auto& p : s.problems) { auto* q = new juce::DynamicObject(); q->setProperty ("id", p.id); q->setProperty ("measured", p.text); q->setProperty ("guess", p.guess); q->setProperty ("severity", p.severity); found.add (juce::var (q)); }
    for (auto& t : s.trials) { auto* q = new juce::DynamicObject(); q->setProperty ("id", t.id); q->setProperty ("distance", t.distance); q->setProperty ("taste", t.taste); q->setProperty ("why", t.why); q->setProperty ("chain", Fx::toVar (t.chain)); q->setProperty ("after", t.after.toVar()); trials.add (juce::var (q)); }
    o->setProperty ("before", s.before.toVar()); o->setProperty ("distanceUntouched", s.start); o->setProperty ("problems", found); o->setProperty ("trials", trials);
    return juce::var (o);
}
} // namespace FxLab
