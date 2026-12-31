#pragma once
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

// The effects themselves, one class each, and the small parts they share. Every one is a Fx::Device: stereo, wet signal only,
// at most `grid` samples at a time, nothing allocated after prepare. What is around an effect (dry/wet, bypass, gain, order,
// sidechain, automation) is in Fx.h and is the same for all; what the user and the agents see of it is in Fx::types().
namespace Fx
{
constexpr int grid = 32; // samples between two looks at the parameters

struct Now // the moment a piece of sound belongs to
{
    double rate = 48000.0, bpm = 120.0;
    const float* key[2] { nullptr, nullptr }; // the sidechain, if the slot has one
};

struct Device
{
    virtual ~Device() = default;
    virtual void prepare (double rate) = 0;                                              // allocates and starts from silence
    virtual void process (float* const* ch, int n, const float* p, const Now& now) = 0;  // p: this effect's parameters, already smooth
    virtual int latency() const { return 0; }                                            // samples, fixed after prepare
    virtual float read (int) const { return 0.0f; }                                      // what its meter shows
};

// ---------------------------------------------------------------- shared parts

struct Biquad // RBJ cookbook, both channels
{
    enum Kind { lowCut, highCut, bell, lowShelf, highShelf };
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, s[2][2] {};

    void design (Kind kind, double rate, double hz, double q, double db = 0.0)
    {
        const double A = std::pow (10.0, db / 40.0), w = juce::MathConstants<double>::twoPi * juce::jlimit (5.0, 0.46 * rate, hz) / rate, c = std::cos (w), al = std::sin (w) / (2.0 * q);
        double a0 = 1 + al;
        if (kind == lowCut)       { b0 = (1 + c) / 2; b1 = -(1 + c); b2 = b0; a1 = -2 * c; a2 = 1 - al; }
        else if (kind == highCut) { b0 = (1 - c) / 2; b1 = 1 - c;    b2 = b0; a1 = -2 * c; a2 = 1 - al; }
        else if (kind == bell)    { a0 = 1 + al / A; b0 = 1 + al * A; b1 = -2 * c; b2 = 1 - al * A; a1 = -2 * c; a2 = 1 - al / A; }
        else
        {
            const double r = 2 * std::sqrt (A) * al, g = kind == lowShelf ? 1.0 : -1.0;
            a0 = (A + 1) + g * (A - 1) * c + r;
            b0 = A * ((A + 1) - g * (A - 1) * c + r); b1 = g * 2 * A * ((A - 1) - g * (A + 1) * c); b2 = A * ((A + 1) - g * (A - 1) * c - r);
            a1 = -g * 2 * ((A - 1) + g * (A + 1) * c); a2 = (A + 1) + g * (A - 1) * c - r;
        }
        for (auto* v : { &b0, &b1, &b2, &a1, &a2 }) *v /= a0;
    }
    float run (int c, float in)
    {
        const double x = in, y = b0 * x + s[c][0];
        s[c][0] = b1 * x - a1 * y + s[c][1];
        s[c][1] = b2 * x - a2 * y;
        return (float) y;
    }
    void run (float* const* ch, int n) { for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) ch[c][i] = run (c, ch[c][i]); }
};

struct Ring // the last samples of a signal; `at` gives a pointer to consecutive ones (every sample is written twice)
{
    std::vector<float> b;
    juce::int64 w = 0; // samples written
    int size = 0;
    void prepare (int atLeast) { size = juce::nextPowerOfTwo (juce::jmax (4, atLeast)); b.assign ((size_t) size * 2, 0.0f); w = 0; }
    void push (float x) { const auto i = (size_t) (w++ & (size - 1)); b[i] = b[i + (size_t) size] = x; }
    const float* at (juce::int64 i) const { return b.data() + (i & (size - 1)); }
    float back (int d) const { return *at (w - 1 - d); } // 0: the last one pushed
    float cubic (double i) const                         // between samples, by absolute position
    {
        const auto k = (juce::int64) std::floor (i);
        const float u = (float) (i - (double) k);
        const float* p = at (k - 1);
        if (u == 0.0f) return p[1];
        return p[1] + 0.5f * u * (p[2] - p[0] + u * (2 * p[0] - 5 * p[1] + 4 * p[2] - p[3] + u * (3 * (p[1] - p[2]) + p[3] - p[0])));
    }
};

struct Ramp // a factor that changes once every `grid` samples, made a straight line in between
{
    float last = 0, step = 0;
    bool set = false;
    void to (float v, int n) { if (! set) { last = v; set = true; } step = (v - last) / (float) n; }
    float next() { return last += step; }
};

struct Over // four times the rate, for what bends the wave: the harmonics it makes above half the rate are filtered instead of folding back
{
    juce::dsp::Oversampling<float> os { 2, 2, juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true };
    void prepare() { os.initProcessing ((size_t) grid); os.reset(); was[0] = was[1] = 0; }
    int latency() const { return juce::roundToInt (os.getLatencyInSamples()); }
    // y = curve (gain (0..1 in the block) * x). Not the curve at each sample but its mean between one and the next, from `area`, its
    // integral (Parker, Zavalishin, Le Bivic 2016): what even four times the rate would fold back is averaged out (measured: 24 dB into
    // a 7.1 kHz sine folded at -33 dB without).
    template <typename G, typename F, typename A> void run (float* const* ch, int n, G gain, F curve, A area)
    {
        juce::dsp::AudioBlock<float> block (ch, 2, (size_t) n);
        auto up = os.processSamplesUp (block);
        const int m = (int) up.getNumSamples();
        for (size_t c = 0; c < 2; ++c) 
        {
            auto* x = up.getChannelPointer (c);
            double v = was[c], a = area (v);
            for (int i = 0; i < m; ++i)
            {
                const double w = x[i] * gain ((float) (i + 1) / (float) m), b = area (w), d = w - v;
                x[i] = (float) (std::abs (d) > 1e-4 ? (b - a) / d : curve (0.5 * (w + v)));
                v = w; a = b;
            }
            was[c] = v;
        }
        os.processSamplesDown (block);
    }
    double was[2] {};
};

inline float toGain (float db) { return std::pow (10.0f, db * 0.05f); }
inline float toDb (float gain) { return 20.0f * std::log10 (juce::jmax (gain, 1e-9f)); }

struct KWeight // the ear's weighting of ITU-R BS.1770, for loudness
{
    Biquad shelf, cut;
    void prepare (double rate)
    {
        shelf = {}; cut = {};
        double K = std::tan (juce::MathConstants<double>::pi * 1681.974450955533 / rate), Q = 0.7071752369554196, a0 = 1 + K / Q + K * K;
        const double Vh = std::pow (10.0, 3.999843853973347 / 20.0), Vb = std::pow (Vh, 0.4996667741545416);
        shelf.b0 = (Vh + Vb * K / Q + K * K) / a0; shelf.b1 = 2 * (K * K - Vh) / a0; shelf.b2 = (Vh - Vb * K / Q + K * K) / a0;
        shelf.a1 = 2 * (K * K - 1) / a0; shelf.a2 = (1 - K / Q + K * K) / a0;
        K = std::tan (juce::MathConstants<double>::pi * 38.13547087602444 / rate); Q = 0.5003270373238773; a0 = 1 + K / Q + K * K;
        cut.b0 = 1; cut.b1 = -2; cut.b2 = 1; cut.a1 = 2 * (K * K - 1) / a0; cut.a2 = (1 - K / Q + K * K) / a0;
    }
    float run (int c, float x) { return cut.run (c, shelf.run (c, x)); }
};

struct Loudness // running, over about 1.5 s; silence doesn't count, so a pause doesn't move it
{
    KWeight k;
    double power = 0, counted = 0, rate = 48000;
    void prepare (double r) { rate = r; power = counted = 0; k.prepare (r); }
    void add (const float* l, const float* r, int n)
    {
        double e = 0;
        for (int i = 0; i < n; ++i) { const double a = k.run (0, l[i]), b = k.run (1, r[i]); e += a * a + b * b; }
        e /= n;
        if (e > 1e-6) { counted += n; power += (e - power) * juce::jmax (n / counted, 1.0 - std::exp (-n / (1.5 * rate))); } // a plain mean until there is enough of it
    }
};

// ---------------------------------------------------------------- the effects

// Pitch correction while the sound plays. YIN (as Autotune::findPitch, which does whole recordings) finds the pitch every 5 ms,
// the nearest note of the scale is the target, and the periods of the voice are set closer or further apart (TD-PSOLA), so
// timbre and length stay. More voices are read from the same periods. Where there is no pitch the samples pass untouched.
struct AutoPitch : Device
{
    enum { mode, key, scale, amount, voices };                                // parameters
    enum { classic, duet, bigHarmony, natural, third, chip };                 // modes
    static constexpr double lowest = 80.0, highest = 1000.0, behind = 0.050;  // Hz, Hz, seconds of latency
    static constexpr int extra = 3;

    static int scaleMask (int s) { return std::array<int, 6> { 0xFFF, 0b101010110101, 0b010110101101, 0b001010010101, 0b010010101001, 0b010011101001 }[(size_t) juce::jlimit (0, 5, s)]; } // bit n: n semitones above the root
    static bool in (int note, int root, int mask) { return (mask >> (((note - root) % 12 + 12) % 12) & 1) != 0; }
    static int nearest (double pitch, int root, int mask)
    {
        int best = juce::roundToInt (pitch);
        double dist = 1e9;
        for (int n = (int) std::floor (pitch) - 3; n <= (int) std::floor (pitch) + 4; ++n)
            if (in (n, root, mask) && std::abs (n - pitch) < dist) { dist = std::abs (n - pitch); best = n; }
        return best;
    }
    static int along (int note, int steps, int root, int mask) // `steps` notes of the scale further up or down
    {
        for (const int d = steps < 0 ? -1 : 1; steps != 0; steps -= d) do note += d; while (! in (note, root, mask));
        return note;
    }

    void prepare (double r) override
    {
        rate = r;
        late = (int) std::ceil (behind * rate);
        hop = juce::jmax (1, (int) (0.005 * rate));
        dec = juce::jmax (1, (int) std::lround (rate / 12000.0));
        for (auto& x : src) x.prepare ((int) (0.3 * rate));
        mono.prepare ((int) (0.3 * rate));
        low.prepare ((int) (0.3 * rate / dec));
        for (auto& a : acc) a.assign ((size_t) mono.size, 0.0f);
        const double lowRate = rate / dec;
        minLag = juce::jmax (2, (int) (lowRate / highest)); maxLag = (int) (lowRate / lowest); win = (int) (0.025 * lowRate); fineWin = (int) (0.02 * rate);
        dip.assign ((size_t) maxLag + 2, 1.0); fine.assign ((size_t) (2 * dec + 3), 0.0);
        for (auto& f : frames) f = {};
        frameCount = 0; markCount = 1; marks[0] = {}; note = -1; voicedFor = 0;
        for (auto& v : voice) v = {};
        shown = 0; shownShift = 0;
    }
    int latency() const override { return late; }
    float read (int k) const override { return k == 0 ? shown.load() : shownShift.load(); }

    void process (float* const* ch, int n, const float* p, const Now&) override
    {
        for (int i = 0; i < n; ++i)
        {
            for (int c = 0; c < 2; ++c) src[c].push (ch[c][i]);
            mono.push (0.5f * (ch[0][i] + ch[1][i]));
            if (mono.w % dec == 0 && mono.w >= 2 * dec) // one sample every dec, softened by a triangle
            {
                const auto centre = mono.w - dec;
                const float* x = mono.at (centre - dec + 1);
                float s = 0;
                for (int k = 1 - dec; k < dec; ++k) s += x[k + dec - 1] * (float) (dec - std::abs (k));
                while (low.w < centre / dec) low.push (0.0f); // the very first ones
                low.push (s / (float) (dec * dec));
            }
        }
        while (frameCount * hop + ((win + maxLag) / 2 + 3) * dec < mono.w) analyse (p);
        extendMarks();

        const juce::int64 out0 = mono.w - n - late, out1 = out0 + n;
        const double longest = rate / lowest;
        const int m = juce::roundToInt (p[mode]);
        const float level = p[voices];
        for (int k = 0; k <= extra; ++k)
        {
            const bool wanted = k == 0 || (m == duet && k <= 1) || (m == third && k == 1) || (m == bigHarmony);
            auto& v = voice[(size_t) k];
            if (! wanted) { v.on = false; continue; }
            if (! v.on) { v = {}; v.on = true; v.ts = (double) out1 + longest; v.gap = v.half = (double) hop; }
            static constexpr float side[] { 0.0f, 0.6f, -0.6f, 0.25f };
            const float g = k == 0 ? 1.0f : level;
            while (v.ts < (double) out1 + longest) place (v, k, m == chip ? 1.5 : 1.0, g * juce::jmin (1.0f, 1.0f - side[k]), g * juce::jmin (1.0f, 1.0f + side[k]));
        }
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < 2; ++c)
            {
                auto& a = acc[c][(size_t) ((out0 + i) & (mono.size - 1))];
                ch[c][i] = a;
                a = 0.0f;
            }
    }

private:
    struct Frame { float pitch = 0; std::array<float, 1 + extra> shift {}; };            // MIDI note with decimals, 0: none; semitones to add, per voice
    struct Mark { double pos = 0, period = 0; };                                         // one per period of the voice; period 0: no pitch
    struct Voice { bool on = false; double ts = 0, gap = 0, half = 0; };                 // the next grain: where, how far from the one before, that one's fade

    void analyse (const float* p) // the next frame
    {
        const auto f = frameCount++;
        Frame out;
        const auto centre = f * hop;
        const auto c = centre / dec;
        double pitch = 0;
        if (c - (win + maxLag) / 2 - 1 >= 0 && c - (win + maxLag) / 2 - 1 > low.w - low.size)
        {
            double energy = 0;
            const float* e = low.at (c - win / 2);
            for (int j = 0; j < win; ++j) energy += e[j] * e[j];
            int lag = 0;
            if (energy > win * 1e-5) // -50 dB
            {
                double sum = 0;
                for (int l = 1; l <= maxLag + 1; ++l)
                {
                    const float* a = low.at (c - (win + l) / 2);
                    float s = 0;
                    for (int j = 0; j < win; ++j) { const float d = a[j] - a[j + l]; s += d * d; }
                    sum += s;
                    dip[(size_t) l] = sum > 0 ? s * l / sum : 1.0;
                }
                for (int l = minLag; l <= maxLag && lag == 0; ++l) if (dip[(size_t) l] < 0.15 && dip[(size_t) l] <= dip[(size_t) l + 1]) lag = l;
            }
            if (const int first = lag * dec - dec - 1; lag > 0 && first > 0)
            {
                const auto start = centre - (fineWin + lag * dec) / 2;
                size_t best = 0;
                for (size_t k = 0; k < fine.size(); ++k)
                {
                    const float *a = mono.at (start), *b = mono.at (start + first + (int) k);
                    float s = 0;
                    for (int j = 0; j < fineWin; ++j) { const float d = a[j] - b[j]; s += d * d; }
                    fine[k] = s;
                    if (s < fine[best]) best = k;
                }
                double exact = first + (double) best;
                if (best > 0 && best + 1 < fine.size())
                    if (const double bend = fine[best - 1] - 2 * fine[best] + fine[best + 1]; bend > 0) exact += 0.5 * (fine[best - 1] - fine[best + 1]) / bend;
                pitch = 69.0 + 12.0 * std::log2 (rate / exact / 440.0);
            }
        }
        if (pitch <= 0) { note = -1; voicedFor = 0; now = 0; }
        else
        {
            recent[(size_t) (voicedFor++ % (int) recent.size())] = pitch;
            const int m = juce::roundToInt (p[mode]), root = juce::roundToInt (p[key]), mask = scaleMask (juce::roundToInt (p[scale]));
            const int have = juce::jmin (voicedFor, m == natural ? (int) recent.size() : 6);
            double mean = 0;
            for (int k = 0; k < have; ++k) mean += recent[(size_t) ((voicedFor - 1 - k) % (int) recent.size())] / have;
            if (std::abs (pitch - mean) > 1.0) mean = pitch; // a leap, not a vibrato
            const int closest = nearest (mean, root, mask);
            if (note < 0 || ! in (note, root, mask) || std::abs (mean - closest) + 0.2 < std::abs (mean - note)) note = closest; // halfway between two: no flutter
            const double a = p[amount] / 100.0, tau = m == natural ? 0.06 + 0.14 * (1 - a) : 0.08 * (1 - a) * (1 - a), depth = m == natural ? a : juce::jmin (1.0, 2 * a);
            now += ((note - pitch) * depth - now) * (tau > 1e-4 ? 1.0 - std::exp (-0.005 / tau) : 1.0);
            out.pitch = (float) pitch;
            auto up = [&] (int steps) { return (float) (now + along (note, steps, root, mask) - note); };
            const bool chromatic = mask == 0xFFF; // no thirds and fifths to count along: fixed intervals
            const float three = chromatic ? (float) now + 4 : up (2), five = chromatic ? (float) now + 7 : up (4);
            out.shift[0] = (float) now + (m == chip ? 12.0f : 0.0f);
            out.shift[1] = m == duet ? (float) now - 12.0f : three;
            out.shift[2] = five;
            out.shift[3] = (float) now - 12.0f;
            shown = (float) note; shownShift = (float) now;
        }
        if (pitch <= 0) shown = 0;
        frames[(size_t) (f % frames.size())] = out;
    }

    const Frame& frameAt (double pos) const { return frames[(size_t) (juce::jmax<juce::int64> (0, (juce::int64) (pos / hop)) % (juce::int64) frames.size())]; }

    void extendMarks()
    {
        while (true)
        {
            const auto& last = marks[(size_t) ((markCount - 1) % marks.size())];
            Mark m { last.pos + (last.period > 0 ? last.period : (double) hop), 0 };
            if ((juce::int64) (m.pos / hop) + 1 >= frameCount) return;
            if (const float pitch = frameAt (m.pos).pitch; pitch > 0)
            {
                m.period = rate / (440.0 * std::exp2 ((pitch - 69.0) / 12.0));
                if (last.period <= 0) // a note begins: on the peak of its first period
                {
                    const auto a = (juce::int64) m.pos;
                    const float* x = mono.at (a);
                    int best = 0;
                    for (int k = 1; k < (int) m.period; ++k) if (std::abs (x[k]) > std::abs (x[best])) best = k;
                    m.pos = (double) (a + best);
                }
            }
            marks[(size_t) (markCount++ % marks.size())] = m;
        }
    }

    void place (Voice& v, int k, double speed, float left, float right) // one grain at v.ts, and where the next goes
    {
        Mark best;
        double dist = 1e18;
        for (auto i = markCount - 1; i >= 0 && i > markCount - (juce::int64) marks.size(); --i)
        {
            const auto& m = marks[(size_t) (i % marks.size())];
            const double d = std::abs (m.pos - v.ts);
            if (d < dist) { dist = d; best = m; } else if (m.pos < v.ts) break;
        }
        const bool voiced = best.period > 0 && dist < 2 * best.period;
        const double from = voiced ? best.pos : v.ts, half = voiced ? best.period : (double) hop;
        const double gap = voiced ? best.period / std::exp2 (frameAt (best.pos).shift[(size_t) k] / 12.0) : (double) hop;
        if (! voiced && k > 0) { left *= 0.4f; right *= 0.4f; } // breath and consonants: not once per voice
        const double fadeIn = juce::jmin (v.gap, half), fadeOut = juce::jmin (gap, half);
        const auto n0 = (juce::int64) std::ceil (v.ts - fadeIn), n1 = (juce::int64) std::floor (v.ts + fadeOut);
        for (auto n = n0; n <= n1; ++n)
        {
            const double t = (double) n - v.ts, u = t < 0 ? 1.0 + t / fadeIn : 1.0 - t / fadeOut;
            const float w = (float) (u * u * (3 - 2 * u));
            const double at = from + t * (voiced ? speed : 1.0);
            const auto i = (size_t) (n & (mono.size - 1));
            if (k == 0) { acc[0][i] += w * left * src[0].cubic (at); acc[1][i] += w * right * src[1].cubic (at); }
            else { const float x = w * mono.cubic (at); acc[0][i] += left * x; acc[1][i] += right * x; }
        }
        v.gap = gap;
        v.ts += gap;
    }

    double rate = 48000, now = 0;
    int late = 0, hop = 240, dec = 4, minLag = 0, maxLag = 0, win = 0, fineWin = 0, note = -1, voicedFor = 0;
    Ring src[2], mono, low;
    std::vector<float> acc[2];
    std::vector<double> dip, fine;
    std::array<double, 16> recent {};
    std::array<Frame, 256> frames;
    std::array<Mark, 512> marks;
    juce::int64 frameCount = 0, markCount = 1;
    std::array<Voice, 1 + extra> voice;
    std::atomic<float> shown { 0 }, shownShift { 0 };
};

// Nine bells an octave apart. The more a band is pushed the narrower it gets, so small moves stay gentle.
struct GraphicEq : Device
{
    static constexpr double centres[] { 63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000 };
    void prepare (double r) override { rate = r; for (auto& b : bands) b = {}; made.fill (0.0f); }
    void process (float* const* ch, int n, const float* p, const Now&) override
    {
        for (size_t k = 0; k < bands.size(); ++k)
        {
            if (centres[k] > 0.4 * rate) continue;
            if (p[k] != made[k]) { bands[k].design (Biquad::bell, rate, centres[k], 0.9 + 0.05 * std::abs (p[k]), p[k]); made[k] = p[k]; }
            if (p[k] != 0.0f || bands[k].s[0][0] != 0.0) bands[k].run (ch, n);
        }
    }
    double rate = 48000;
    std::array<Biquad, 9> bands;
    std::array<float, 9> made {};
};

struct EqThree : Device // low shelf, bell with a frequency of its own, high shelf, and a cut below
{
    enum { low, mid, high, midHz, cut };
    void prepare (double r) override { rate = r; b = {}; made = { 0, 0, 0, 0, 0 }; }
    void process (float* const* ch, int n, const float* p, const Now&) override
    {
        if (p[low] != made[low])   b[low].design (Biquad::lowShelf, rate, 160, 0.707, p[low]);
        if (p[mid] != made[mid] || p[midHz] != made[midHz]) b[mid].design (Biquad::bell, rate, p[midHz], 0.8, p[mid]);
        if (p[high] != made[high]) b[high].design (Biquad::highShelf, rate, 5000, 0.707, p[high]);
        if (p[cut] != made[cut])   b[3].design (Biquad::lowCut, rate, p[cut], 0.707);
        std::copy_n (p, 5, made.begin());
        for (size_t k = 0; k < 3; ++k) if (p[k] != 0.0f || b[k].s[0][0] != 0.0) b[k].run (ch, n);
        if (p[cut] > 20.5f) b[3].run (ch, n); else b[3].s[0][0] = b[3].s[0][1] = b[3].s[1][0] = b[3].s[1][1] = 0;
    }
    double rate = 48000;
    std::array<Biquad, 4> b;
    std::array<float, 5> made {};
};

// Feed-forward: the level decides, in dB, before the gain is applied. Both channels move together, so the stereo image holds.
// Follows Giannoulis, Massberg, Reiss (JAES 2012): soft knee, smooth decoupled detector on the gain, not on the level.
struct Compressor : Device
{
    enum { threshold, ratio, attack, release, makeup };
    static constexpr float knee = 6.0f;
    static float reduction (float db, float thr, float rat) // dB taken away from a steady level
    {
        const float over = db - thr, s = 1.0f - 1.0f / rat;
        if (over <= -knee / 2) return 0.0f;
        return over >= knee / 2 ? s * over : s * juce::square (over + knee / 2) / (2 * knee);
    }
    void prepare (double r) override { rate = r; held = smooth = 0; gain = {}; shown = 0; }
    float read (int) const override { return shown; }
    void process (float* const* ch, int n, const float* p, const Now& now) override
    {
        const float a = std::exp (-1.0f / (float) (rate * p[attack] * 0.001)), r = std::exp (-1.0f / (float) (rate * p[release] * 0.001));
        const float *kl = now.key[0] != nullptr ? now.key[0] : ch[0], *kr = now.key[0] != nullptr ? now.key[1] : ch[1];
        gain.to (toGain (p[makeup]), n);
        for (int i = 0; i < n; ++i)
        {
            const float want = reduction (toDb (juce::jmax (std::abs (kl[i]), std::abs (kr[i]))), p[threshold], p[ratio]);
            held = juce::jmax (want, r * held + (1 - r) * want);
            smooth = a * smooth + (1 - a) * held;
            const float g = toGain (-smooth) * gain.next();
            ch[0][i] *= g; ch[1][i] *= g;
        }
        shown = smooth;
    }
    double rate = 48000;
    float held = 0, smooth = 0;
    Ramp gain;
    std::atomic<float> shown { 0 };
};

// A tape machine: treble goes on the tape louder and comes back lower, so it saturates first; the magnetic curve is a tanh a
// little off centre (odd harmonics, a few even); playback adds the bump of the head, loses the top, and the reels are never steady.
// shortcut: the curve has no memory (no Jiles-Atherton hysteresis); add it if the low end is found too clean.
struct Tape : Device
{
    enum { drive, speed, wow, hiss, age };
    void prepare (double r) override
    {
        rate = r;
        over.prepare();
        base = (int) (0.002 * rate);
        for (auto& l : line) l.prepare ((int) (0.01 * rate) + 8);
        pre = {}; post = {}; bump = {}; top = {}; dc = {}; air = {};
        pre.design (Biquad::highShelf, rate, 3500, 0.6, 6.0);
        post.design (Biquad::highShelf, rate, 3500, 0.6, -6.0);
        dc.design (Biquad::lowCut, rate, 12, 0.707);
        air.design (Biquad::lowCut, rate, 1500, 0.5);
        g = {}; undo = {}; wobble = {}; noise = {};
        phase = flutter = 0; madeSpeed = madeAge = -1; random = juce::Random (7);
    }
    int latency() const override { return over.latency() + base; }
    void process (float* const* ch, int n, const float* p, const Now&) override
    {
        if (p[speed] != madeSpeed || p[age] != madeAge)
        {
            const int s = juce::jlimit (0, 2, juce::roundToInt (p[speed]));
            const double lost[] { 11000, 16000, 21000 }, head[] { 48, 72, 110 };
            top.design (Biquad::highCut, rate, juce::jmin (0.45 * rate, lost[s]) * std::exp2 (-1.6 * p[age] / 100.0), 0.62);
            bump.design (Biquad::bell, rate, head[s], 0.9, 1.5 + 1.0 * p[age] / 100.0);
            madeSpeed = p[speed]; madeAge = p[age];
        }
        pre.run (ch, n);
        const float g0 = g.set ? g.last : toGain (p[drive]);
        g.to (toGain (p[drive]), n);
        const float g1 = g0 + g.step * (float) n;
        g.last = g1;
        constexpr float off = 0.12f;
        const double t0 = std::tanh (off), slope = 1 - t0 * t0;
        over.run (ch, n, [=] (float u) { return g0 + (g1 - g0) * u; }, [=] (double x) { return (std::tanh (x + off) - t0) / slope; },
                  [=] (double x) { const double a = std::abs (x + off); return (a + std::log1p (std::exp (-2 * a)) - t0 * x) / slope; });
        undo.to (1.0f / g1, n); // quiet sound: x1
        for (int i = 0; i < n; ++i) { const float k = undo.next(); for (int c = 0; c < 2; ++c) ch[c][i] *= k; }
        post.run (ch, n); dc.run (ch, n); bump.run (ch, n); top.run (ch, n);
        wobble.to (p[wow] / 100.0f, n);
        noise.to (juce::square (p[hiss] / 100.0f) * 0.004f, n);
        for (int i = 0; i < n; ++i)
        {
            const double w = wobble.next(), h = noise.next();
            phase += 0.71 / rate; flutter += 8.3 / rate;
            phase -= std::floor (phase); flutter -= std::floor (flutter);
            // seconds of delay; its slope is the pitch error: at 100 % 0.6 % slow and 0.15 % fast (a worn machine)
            const double d = w * (0.00134 * std::sin (juce::MathConstants<double>::twoPi * phase) + 0.000029 * std::sin (juce::MathConstants<double>::twoPi * flutter)) * rate;
            for (int c = 0; c < 2; ++c)
            {
                line[c].push (ch[c][i]);
                ch[c][i] = line[c].cubic ((double) (line[c].w - 1 - base) - d) + (h > 0 ? air.run (c, (float) h * (random.nextFloat() * 2 - 1)) : 0.0f);
            }
        }
    }
    double rate = 48000, phase = 0, flutter = 0;
    int base = 96;
    float madeSpeed = -1, madeAge = -1;
    Over over;
    Ring line[2];
    Biquad pre, post, bump, top, dc, air;
    Ramp g, undo, wobble, noise;
    juce::Random random { 7 };
};

// Takes what is above a frequency, bends it, and adds only the harmonics that come out: presence an equalizer can't bring back
// because it isn't in the recording.
struct Exciter : Device
{
    enum { hz, drive, colour, amount };
    void prepare (double r) override
    {
        rate = r; over.prepare(); in = {}; out = {}; g = {}; level = {}; madeHz = 0;
        for (auto& d : dry) d.prepare (over.latency() + grid + 4);
    }
    int latency() const override { return over.latency(); }
    void process (float* const* ch, int n, const float* p, const Now&) override
    {
        if (p[hz] != madeHz) { in.design (Biquad::lowCut, rate, p[hz], 0.707); out.design (Biquad::lowCut, rate, p[hz], 0.707); madeHz = p[hz]; }
        for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) dry[c].push (ch[c][i]);
        in.run (ch, n);
        const float k = toGain (p[drive]), even = p[colour] / 100.0f;
        over.run (ch, n, [=] (float) { return k; }, [=] (double y) { return (1 - even) * (std::tanh (y) - y / (1 + y * y)) + even * y * y / (1 + std::abs (y)); },
                  [=] (double y) { const double a = std::abs (y); return (1 - even) * (a + std::log1p (std::exp (-2 * a)) - 0.5 * std::log1p (y * y)) + even * std::copysign (0.5 * a * a - a + std::log1p (a), y); }); // for quiet sound only x^2 and x^3 are left: what goes in doesn't come out, its harmonics do
        out.run (ch, n);
        level.to (p[amount] / 100.0f, n);
        for (int i = 0; i < n; ++i)
        {
            const float a = level.next();
            for (int c = 0; c < 2; ++c) ch[c][i] = dry[c].back (over.latency() + n - 1 - i) + a * ch[c][i];
        }
    }
    double rate = 48000;
    float madeHz = 0;
    Over over;
    Ring dry[2];
    Biquad in, out;
    Ramp g, level;
};

// A room: four all-passes blur the attack, then eight delay lines feed each other through a Hadamard matrix (loses nothing), each
// with the gain that makes it die by 60 dB in the time asked. Slightly moving lines keep the tail from ringing on one note.
struct StudioReverb : Device
{
    enum { size, decay, tone, before, width, cut };
    static constexpr double ms[] { 29.7, 37.1, 41.1, 43.7, 53.3, 59.9, 67.3, 73.1 };
    void prepare (double r) override
    {
        rate = r;
        for (auto& l : line) l.prepare ((int) (0.0731 * 1.7 * rate) + 64);
        for (int c = 0; c < 2; ++c)
        {
            wait[c].prepare ((int) (0.21 * rate) + 8);
            for (size_t k = 0; k < 4; ++k) blur[c][k].prepare (blurLength ((int) k, c) + 4);
        }
        damp.fill (0); lowCut = {}; madeCut = 0; phase = 0; scale = {}; pre = {};
    }
    void process (float* const* ch, int n, const float* p, const Now&) override
    {
        if (p[cut] != madeCut) { lowCut.design (Biquad::lowCut, rate, p[cut], 0.707); madeCut = p[cut]; }
        lowCut.run (ch, n);
        const float s = 0.35f + 1.3f * p[size] / 100.0f, a = 1.0f - std::exp (-juce::MathConstants<float>::twoPi * p[tone] / (float) rate);
        std::array<float, 8> g;
        float mean = 0;
        for (size_t k = 0; k < 8; ++k) { g[k] = std::pow (10.0f, (float) (-3.0 * ms[k] * 0.001 * s / p[decay])); mean += g[k] * g[k] / 8; }
        const float feed = std::sqrt (1 - mean) * 0.9f, w = p[width] / 100.0f; // a longer tail isn't a louder one
        scale.to (s, n); pre.to ((float) (p[before] * 0.001 * rate), n);
        for (int i = 0; i < n; ++i)
        {
            const double sz = scale.next(), pd = pre.next();
            float x[2];
            for (int c = 0; c < 2; ++c)
            {
                wait[c].push (ch[c][i]);
                x[c] = wait[c].cubic ((double) (wait[c].w - 2) - pd);
                for (size_t k = 0; k < 4; ++k) // Schroeder all-pass
                {
                    auto& b = blur[c][k];
                    const float d = b.back (blurLength ((int) k, c) - 1), v = x[c] - 0.6f * d;
                    b.push (v);
                    x[c] = d + 0.6f * v;
                }
            }
            phase += 0.37 / rate; phase -= std::floor (phase);
            std::array<float, 8> v;
            for (size_t k = 0; k < 8; ++k)
            {
                const double move = 0.00018 * rate * std::sin (juce::MathConstants<double>::twoPi * (phase * (1 + (double) (k % 3)) + 0.125 * (double) k));
                const float d = line[k].cubic ((double) line[k].w - ms[k] * 0.001 * rate * sz - move);
                damp[k] += a * (d - damp[k]);
                v[k] = damp[k] * g[k];
            }
            const float l = v[0] - v[2] + v[4] - v[6], r = v[1] - v[3] + v[5] - v[7], m = 0.5f * (l + r), sd = 0.5f * (l - r) * w;
            for (size_t h = 1; h < 8; h *= 2) for (size_t j = 0; j < 8; j += 2 * h) for (size_t k = j; k < j + h; ++k) { const float q = v[k], t = v[k + h]; v[k] = q + t; v[k + h] = q - t; }
            for (size_t k = 0; k < 8; ++k) line[k].push (v[k] * 0.35355339f + feed * x[k & 1]);
            ch[0][i] = m + sd; ch[1][i] = m - sd;
        }
    }
    int blurLength (int k, int c) const { static constexpr double len[] { 0.00477, 0.00359, 0.01273, 0.00931 }; return (int) (len[k] * rate) + c * 23; }
    double rate = 48000, phase = 0;
    float madeCut = 0;
    std::array<Ring, 8> line;
    Ring wait[2], blur[2][4];
    std::array<float, 8> damp {};
    Biquad lowCut;
    Ramp scale, pre;
};

// Echoes in time with the song. A pattern is a handful of taps inside one repeat; the repeat feeds itself through two filters, so
// each is darker and thinner than the one before.
struct RhythmDelay : Device
{
    enum { division, ms, feedback, pattern, lowHz, highHz, width, wobble, duck };
    static constexpr double beats[] { 0, 0.125, 0.25, 1.0 / 3, 0.375, 0.5, 2.0 / 3, 0.75, 1, 1.5, 2, 4 }; // quarter notes; 0: free, in ms
    static constexpr double longest = 4.0; // seconds
    struct Tap { float at, gain, side; };
    static const std::vector<Tap>& taps (int k)
    {
        static const std::vector<std::vector<Tap>> all { { { 1, 1, 0 } },                                                          // straight
                                                         { { 1, 1, 0 } },                                                          // ping-pong: the lines cross
                                                         { { 0.375f, 0.8f, -0.8f }, { 0.75f, 0.65f, 0.8f }, { 1, 0.9f, 0 } },       // syncopated 3 + 3 + 2
                                                         { { 0.25f, 0.45f, 0.7f }, { 0.75f, 0.7f, -0.7f }, { 1, 1, 0 } },           // gallop
                                                         { { 1 / 3.0f, 0.6f, -0.7f }, { 2 / 3.0f, 0.75f, 0.7f }, { 1, 0.9f, 0 } } }; // triplets
        return all[(size_t) juce::jlimit (0, 4, k)];
    }
    static double seconds (const float* p, double bpm)
    {
        const int d = juce::jlimit (0, 11, juce::roundToInt (p[division]));
        return juce::jlimit (0.005, longest, d == 0 ? p[ms] * 0.001 : beats[d] * 60.0 / bpm);
    }
    void prepare (double r) override
    {
        rate = r;
        taps (0); // built here, not in the callback
        for (auto& l : line) l.prepare ((int) (longest * 1.02 * rate) + 64);
        lo = {}; hi = {}; madeLo = madeHi = 0; time = -1; phase = 0; env = 0; fb = {}; wide = {};
    }
    void process (float* const* ch, int n, const float* p, const Now& now) override
    {
        if (p[lowHz] != madeLo)  { lo.design (Biquad::lowCut, rate, p[lowHz], 0.6);   madeLo = p[lowHz]; }
        if (p[highHz] != madeHi) { hi.design (Biquad::highCut, rate, p[highHz], 0.6); madeHi = p[highHz]; }
        const double want = seconds (p, now.bpm) * rate;
        if (time < 0) time = want;
        const int kind = juce::roundToInt (p[pattern]);
        const auto& t = taps (kind);
        const double glide = 1.0 - std::exp (-1.0 / (0.08 * rate));
        const float rel = std::exp (-1.0f / (float) (0.25 * rate)), att = std::exp (-1.0f / (float) (0.005 * rate)), under = p[duck] / 100.0f;
        fb.to (p[feedback] / 100.0f, n); wide.to (p[width] / 100.0f, n);
        for (int i = 0; i < n; ++i)
        {
            time += (want - time) * glide; // like moving the head of a tape echo: no crackle
            phase += 0.6 / rate; phase -= std::floor (phase);
            const double T = time * (1.0 + 0.004 * p[wobble] / 100.0 * std::sin (juce::MathConstants<double>::twoPi * phase));
            const float f = fb.next(), w = wide.next(), in[2] { ch[0][i], ch[1][i] };
            const float a = juce::jmax (std::abs (in[0]), std::abs (in[1]));
            env = a > env ? a + att * (env - a) : a + rel * (env - a);
            float o[2] {}, back[2];
            for (int c = 0; c < 2; ++c) back[c] = line[c].cubic ((double) line[c].w - T);
            for (const auto& q : t)
            {
                const float l = q.at == 1 ? back[0] : line[0].cubic ((double) line[0].w - T * q.at), r = q.at == 1 ? back[1] : line[1].cubic ((double) line[1].w - T * q.at), s = q.side * w;
                o[0] += q.gain * l * juce::jmin (1.0f, 1 - s); o[1] += q.gain * r * juce::jmin (1.0f, 1 + s);
            }
            const bool cross = kind == 1;
            const float m = 0.5f * (in[0] + in[1]);
            for (int c = 0; c < 2; ++c)
            {
                float x = (cross ? (c == 0 ? m : m * (1 - w)) : in[c]) + f * (cross ? w * back[1 - c] + (1 - w) * back[c] : back[c]);
                x = hi.run (c, lo.run (c, x));
                line[c].push (std::abs (x) < 1 ? x : std::copysign (1 + std::tanh (std::abs (x) - 1), x)); // whatever the feedback, it can't run away
            }
            const float g = 1 - under * juce::jmin (1.0f, env * 4);
            ch[0][i] = o[0] * g; ch[1][i] = o[1] * g;
        }
    }
    double rate = 48000, time = -1, phase = 0;
    float madeLo = 0, madeHi = 0, env = 0;
    Ring line[2];
    Biquad lo, hi;
    Ramp fb, wide;
};
} // namespace Fx
