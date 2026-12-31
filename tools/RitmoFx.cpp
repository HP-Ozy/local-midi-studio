// RITMO's effects without the window, for agents and scripts. Same code as the app; answers in JSON. See docs/EFFECTS.md.
//   RitmoFx --list                                         every effect: parameters, ranges, latency, measured cost
//   RitmoFx --analyse <audio>                              loudness, tone, dynamics, stereo, pitch, key, what could be better
//   RitmoFx --apply <chain.json> <in> <out.wav> [bpm] [sidechain audio]
//   RitmoFx --batch <jobs.json>                            [{"chain","in","out","bpm","key"},...]
//   RitmoFx --lab <audio> [profile name or -] [trials]     tries chains at equal loudness and remembers them
//   RitmoFx --profile <name> <audio> [from] [to]           how a reference sound measures, to aim at
//   RitmoFx --vote <experiment> <-1..1> [words]            what the user thinks of it
//   RitmoFx --memory [audio]                               what is known, in general or for a sound like this
//   RitmoFx --test [part]                                  engine | effects | song | lab | view
//   RitmoFx --photo <song.lmsong> <folder>                 the Effetti tab with each effect of the song, as PNGs
#include "SongFile.h"
#include "FxLab.h"
#include "FxView.h"
#include "Sfz.h"
#include <cstdio>
#include <cstdlib>
#include <new>

static thread_local bool watching = false; // allocations of the thread that plays, counted by the tests
static std::atomic<int> allocations { 0 };
void* operator new (std::size_t n) { if (watching) ++allocations; if (auto* p = std::malloc (n == 0 ? 1 : n)) return p; throw std::bad_alloc(); }
void operator delete (void* p) noexcept { if (watching) ++allocations; std::free (p); }
void operator delete (void* p, std::size_t) noexcept { if (watching) ++allocations; std::free (p); }

using Audio = juce::AudioBuffer<float>;
static constexpr double rate = 48000.0;
static int failures = 0;
#define CHECK(cond) do { if (! (cond)) { ++failures; std::printf ("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

static void print (const juce::var& v) { std::printf ("%s\n", juce::JSON::toString (v).toRawUTF8()); }
static int fail (const juce::String& why) { std::fprintf (stderr, "ERROR: %s\n", why.toRawUTF8()); return 1; }
static juce::File path (const juce::String& s) { return juce::File::getCurrentWorkingDirectory().getChildFile (s); }
static Audio load (const juce::String& s) { return readAudioFile (path (s), rate, 1800.0); }

static double cpuOf (int type, double seconds = 1.0) // per cent of one core, stereo noise at 48 kHz
{
    Fx::Rack rack;
    rack.prepare (rate);
    rack.set ({ Fx::newSlot (type) });
    juce::Random r (1);
    std::vector<float> a (512), b (512);
    const auto t0 = juce::Time::getHighResolutionTicks();
    const int blocks = (int) (seconds * rate / 512);
    for (int k = 0; k < blocks; ++k)
    {
        for (int i = 0; i < 512; ++i) a[(size_t) i] = b[(size_t) i] = 0.2f * (float) std::sin (0.02 * (k * 512 + i)) + 0.01f * r.nextFloat();
        rack.process (a.data(), b.data(), 512, {});
    }
    return std::round (juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) / (blocks * 512 / rate) * 1e4) / 100;
}

static juce::String applyFile (const juce::var& chain, const juce::String& in, const juce::String& out, double bpm, const juce::String& key)
{
    Fx::Chain c;
    if (const auto e = Fx::fromVar (chain.isArray() ? chain : chain["slots"], c); e.isNotEmpty()) return e;
    const auto audio = load (in);
    if (audio.getNumSamples() == 0) return "can't read " + in;
    if (path (in) == path (out)) return "the output would overwrite the original";
    const auto side = key.isNotEmpty() ? load (key) : Audio (2, 0);
    if (key.isNotEmpty() && side.getNumSamples() == 0) return "can't read " + key;
    return writeWav (FxLab::apply (audio, rate, c, bpm, key.isNotEmpty() ? &side : nullptr), rate, path (out), 32) ? juce::String() : "can't write " + out;
}

// ---------------------------------------------------------------- tests

static Audio sine (double hz, double seconds, float level = 0.25f, double from = 0)
{
    Audio a (2, (int) (seconds * rate));
    for (int i = 0; i < a.getNumSamples(); ++i) for (int c = 0; c < 2; ++c) a.setSample (c, i, i < from * rate ? 0.0f : level * (float) std::sin (juce::MathConstants<double>::twoPi * hz * i / rate));
    return a;
}
static Audio noise (double seconds, float level = 0.2f, int seed = 1)
{
    juce::Random r (seed);
    Audio a (2, (int) (seconds * rate));
    for (int c = 0; c < 2; ++c) for (int i = 0; i < a.getNumSamples(); ++i) a.setSample (c, i, level * (r.nextFloat() * 2 - 1));
    return a;
}
static Audio voice (std::function<double (double)> note, double seconds) // a buzz through two formants, vibrato and all: MIDI note over time
{
    Audio a (2, (int) (seconds * rate));
    double ph = 0;
    Fx::Biquad f1, f2;
    f1.design (Fx::Biquad::bell, rate, 700, 4, 18); f2.design (Fx::Biquad::bell, rate, 1800, 5, 14);
    for (int i = 0; i < a.getNumSamples(); ++i)
    {
        const double hz = Autotune::toHz (note (i / rate));
        ph += hz / rate; ph -= std::floor (ph);
        double x = 0;
        for (int h = 1; h * hz < 9000; ++h) x += std::sin (juce::MathConstants<double>::twoPi * h * ph) / (h * (1 + h * 0.08));
        const float y = f2.run (0, f1.run (0, (float) x * 0.05f));
        for (int c = 0; c < 2; ++c) a.setSample (c, i, y);
    }
    return a;
}
static double toneDb (const Audio& a, double hz, double from = 0.3, double to = -1) // level of one frequency, dB of its peak
{
    const int i0 = (int) (from * rate), i1 = to < 0 ? a.getNumSamples() - 4800 : (int) (to * rate);
    double re = 0, im = 0, sum = 0;
    for (int i = i0; i < i1; ++i)
    {
        const double u = (i - i0) / (double) (i1 - i0), w = 0.35875 - 0.48829 * std::cos (2 * M_PI * u) + 0.14128 * std::cos (4 * M_PI * u) - 0.01168 * std::cos (6 * M_PI * u), p = 2 * M_PI * hz * i / rate;
        re += w * a.getSample (0, i) * std::cos (p); im += w * a.getSample (0, i) * std::sin (p); sum += w;
    }
    return 20 * std::log10 (2 * std::sqrt (re * re + im * im) / sum + 1e-12);
}
static double rmsDb (const Audio& a, double from, double to, int c = 0) { return 20 * std::log10 (a.getRMSLevel (c, (int) (from * rate), (int) ((to - from) * rate)) + 1e-12); }
static Fx::Slot slot (const char* id, std::initializer_list<std::pair<const char*, double>> v = {})
{
    auto s = Fx::newSlot (Fx::typeIndex (id));
    for (auto [k, x] : v) { const int q = Fx::paramIndex (s.type, k); CHECK (q >= 0); s.v[(size_t) q] = (float) x; }
    return s;
}
static Audio through (const Audio& in, const Fx::Chain& c, double bpm = 120, const Audio* key = nullptr) { return FxLab::apply (in, rate, c, bpm, key); }
static double gap (const Audio& a, const Audio& b, int skip = 0) { float d = 0; for (int c = 0; c < 2; ++c) for (int i = skip; i < juce::jmin (a.getNumSamples(), b.getNumSamples()); ++i) d = juce::jmax (d, std::abs (a.getSample (c, i) - b.getSample (c, i))); return d; }

static void testEngine()
{
    using namespace Fx;
    // Registry: complete and unique; everything a file or an agent can write is checked
    std::set<juce::String> ids;
    for (auto& t : types())
    {
        CHECK (ids.insert (t.id).second && t.what.isNotEmpty() && t.how.isNotEmpty() && t.good.isNotEmpty() && t.limits.isNotEmpty() && t.measure.isNotEmpty() && (int) t.params.size() <= maxParams);
        for (auto& p : t.params) { CHECK (p.lo < p.hi && p.def >= p.lo && p.def <= p.hi); for (float u : { 0.0f, 0.3f, 1.0f }) CHECK (std::abs (p.turn (p.value (u)) - u) < 1e-3f); }
    }
    Chain c { slot ("compressor", { { "threshold", -31 }, { "gain", 2 } }), slot ("delay"), slot ("tape") }, back;
    c[0].key = 3; c[0].level = true; c[1].parallel = true; c[1].on = false;
    c[1].mods = { { 2, 1, 0.5f, -0.3f } }; c[2].lanes = { { mixAt, { { 0.0, 0.0f }, { 2.0, 100.0f } } } }; c[2].spans = { { 1.0, 2.5 } };
    juce::String name;
    CHECK (readPreset (presetJson (c, "Prova"), back, name).isEmpty() && name == "Prova" && juce::JSON::toString (toVar (back)) == juce::JSON::toString (toVar (c)));
    auto bad = [&] (const char* text) { Chain x { slot ("eq3") }; const auto e = fromVar (juce::JSON::parse (text), x); return e.isNotEmpty() && x.size() == 1; }; // refused, and nothing half done
    CHECK (bad ("{}") && bad (R"([{"fx":"boh"}])") && bad (R"([{"fx":"eq3","params":{"lowww":1}}])") && bad (R"([{"fx":"eq3","params":{"low":"x"}}])") && bad (R"([{"fx":"eq3","sidechain":99}])") && bad (R"([{"fx":"eq3","spans":[[2,1]]}])") && bad (R"([{"fx":"eq3","automation":[{"param":"low","points":[[-1,0]]}]}])"));
    CHECK (fromVar (juce::JSON::parse (R"([{"fx":"eq3","params":{"low":999}}])"), back).isEmpty() && back[0].v[0] == 18.0f);

    // Nothing in, nothing changed; off or mix 0 = the sound as it was, whatever the effect's delay
    const auto n = noise (0.5);
    CHECK (gap (through (n, {}), n) == 0.0);
    CHECK (gap (through (n, { slot ("eq3"), slot ("graphiceq") }), n) == 0.0);
    for (auto& t : types())
    {
        auto off = newSlot (typeIndex (t.id)), dry = off;
        off.on = false; dry.v[mixAt] = 0;
        CHECK (gap (through (n, { off }), n) < 1e-6 && gap (through (n, { dry }), n) < 1e-6);
        auto beside = dry; beside.parallel = true; // next to a slower or quicker one, still in line
        CHECK (gap (through (n, { dry, beside }), n) < 1e-6);
        auto tape = slot ("tape"); tape.v[mixAt] = 0;
        CHECK (gap (through (n, { tape, beside }), n) < 1e-6);
    }
    CHECK (std::abs (rmsDb (through (n, { slot ("eq3"), [] { auto s = slot ("eq3"); s.parallel = true; return s; }() }), 0.1, 0.4) - rmsDb (n, 0.1, 0.4) - 6.02) < 0.05); // beside each other: summed

    // Drawn automation, spans, modulation, level kept
    {
        auto s = slot ("eq3"); s.lanes = { { gainAt, { { 0.5, 0.0f }, { 1.5, -20.0f } } } };
        const auto a = through (sine (1000, 2), { s });
        CHECK (std::abs (rmsDb (a, 0.1, 0.4) + 15.05) < 0.1 && std::abs (rmsDb (a, 0.99, 1.01) + 25.05) < 0.4 && std::abs (rmsDb (a, 1.7, 1.9) + 35.05) < 0.1);
        auto q = slot ("eq3", { { "gain", -24 } }); q.spans = { { 0.5, 1.0 } };
        const auto b = through (sine (1000, 1.5), { q });
        CHECK (std::abs (rmsDb (b, 0.1, 0.45) + 15.05) < 0.05 && std::abs (rmsDb (b, 0.55, 0.95) + 39.05) < 0.1 && std::abs (rmsDb (b, 1.05, 1.4) + 15.05) < 0.05);
        auto l = slot ("eq3", { { "gain", -12 } }); l.mods = { { gainAt, 2, 1.0f, 0.25f } }; // a square of +-12 dB, once a second
        const auto d = through (sine (1000, 2), { l });
        CHECK (std::abs (rmsDb (d, 0.1, 0.45) + 15.05) < 0.1 && std::abs (rmsDb (d, 0.6, 0.95) + 39.05) < 0.1);
        auto k = slot ("tape", { { "drive", 24 } }); k.level = true;
        const auto e = through (sine (300, 4), { k });
        CHECK (std::abs (FxLab::loudness (e, rate) - FxLab::loudness (sine (300, 4), rate)) < 0.8);
    }

    // At every rate and block size, every knob at both ends and thrown about: finite, never wild, and silence comes back
    double worst = 0;
    for (double sr : { 44100.0, 48000.0, 96000.0 })
        for (int block : { 1, 37, 480 })
            for (size_t t = 0; t < types().size(); ++t)
            {
                Rack r; r.prepare (sr); r.set ({ newSlot ((int) t) });
                juce::Random rnd ((int) t + block);
                std::vector<float> a ((size_t) block), b ((size_t) block);
                float top = 0;
                const int blocks = (int) (0.25 * sr / block);
                for (int k = 0; k < blocks; ++k)
                {
                    if (k % juce::jmax (1, blocks / 12) == 0) for (size_t q = 0; q < types()[t].params.size(); ++q) { const auto& p = types()[t].params[q]; r.setValue (0, (int) q, rnd.nextInt (3) == 0 ? p.def : rnd.nextBool() ? p.lo : p.hi); }
                    for (int i = 0; i < block; ++i) { a[(size_t) i] = rnd.nextFloat() * 1.8f - 0.9f; b[(size_t) i] = (k / 20) % 2 == 0 ? 0.9f : -a[(size_t) i]; }
                    Moment m; m.running = true; m.time = k * block / sr;
                    r.process (a.data(), b.data(), block, m);
                    for (auto* v : { &a, &b }) for (auto x : *v) { if (! std::isfinite (x)) { ++failures; std::printf ("FAIL not finite: %s\n", types()[t].id.toRawUTF8()); return; } top = juce::jmax (top, std::abs (x)); }
                }
                worst = juce::jmax (worst, (double) top);
                CHECK (top < 60.0f);
            }
    std::printf ("Extremes: 72 cases finite, highest peak %.1f from 0.9 in (18 dB of boost are allowed)\n", worst);

    // Playing while the chain is taken apart and rebuilt from another thread: no allocation here, no bad sample, no click
    {
        Rack r; r.prepare (rate);
        Chain ch { slot ("autopitch"), slot ("compressor"), slot ("tape"), slot ("reverb"), slot ("delay") };
        r.set (ch);
        std::atomic<bool> stop { false };
        std::thread gui ([&]
        {
            juce::Random q (5);
            while (! stop)
            {
                auto now = r.chain();
                if (now.size() > 1) std::swap (now[(size_t) q.nextInt ((int) now.size())], now[0]);
                if (q.nextInt (3) == 0) now.push_back (newSlot (q.nextInt ((int) types().size())));
                if (now.size() > 6) now.erase (now.begin() + q.nextInt (6));
                r.set (now);
                for (int k = 0; k < 5; ++k) r.setValue (q.nextInt (5), q.nextInt (values), 10 * q.nextFloat());
                juce::Thread::sleep (3);
            }
        });
        std::vector<float> a (256), b (256);
        bool fine = true;
        double slowest = 0;
        for (int k = 0; k < 6000; ++k)
        {
            for (int i = 0; i < 256; ++i) a[(size_t) i] = b[(size_t) i] = 0.2f * (float) std::sin (0.03 * (k * 256 + i));
            Moment m; m.running = true; m.time = k * 256 / rate;
            const auto t0 = juce::Time::getHighResolutionTicks();
            watching = true;
            r.process (a.data(), b.data(), 256, m);
            watching = false;
            slowest = juce::jmax (slowest, juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000);
            for (auto x : a) fine &= std::isfinite (x);
        }
        stop = true; gui.join();
        std::printf ("Chain rebuilt while playing: %d allocations on the audio thread, slowest block %.2f ms (one lasts 5.33 ms)\n", allocations.load(), slowest);
        CHECK (fine && allocations == 0);
    }
    // A new order, a switch, a jump of a knob: nothing steeper than a few times the sine itself
    {
        auto jump = [&] (std::function<void (Rack&)> act)
        {
            Rack r; r.prepare (rate); r.set ({ slot ("compressor"), slot ("eq3"), slot ("tape", { { "wow", 0 } }) });
            std::vector<float> a (256), b (256);
            float last = 0, steep = 0;
            for (int k = 0; k < 120; ++k)
            {
                for (int i = 0; i < 256; ++i) a[(size_t) i] = b[(size_t) i] = 0.4f * (float) std::sin (2 * M_PI * 220 * (k * 256 + i) / rate);
                if (k == 60) act (r);
                r.process (a.data(), b.data(), 256, {});
                for (auto x : a) { if (k > 40) steep = juce::jmax (steep, std::abs (x - last)); last = x; }
            }
            return steep / (0.4f * 2 * (float) M_PI * 220 / (float) rate);
        };
        const float order = jump ([] (Rack& r) { auto c = r.chain(); std::swap (c[0], c[2]); r.set (c); }), off = jump ([] (Rack& r) { r.setOn (0, false); }), knob = jump ([] (Rack& r) { r.setValue (1, 0, 18); r.setValue (1, gainAt, -20); }), ab = jump ([] (Rack& r) { r.compare = true; });
        std::printf ("Steepest step against the sine's own: new order %.1fx, switched off %.1fx, knobs thrown %.1fx, A/B %.1fx\n", order, off, knob, ab);
        CHECK (order < 5 && off < 4 && knob < 5 && ab < 4);
    }
    // A/B: the original comes back exactly, at the loudness of the processed one
    {
        Rack r; r.prepare (rate); r.set ({ slot ("tape", { { "drive", 20 }, { "gain", 6 } }) });
        const auto in = sine (440, 4, 0.1f);
        double wet = 0, dry = 0;
        for (int half = 0; half < 2; ++half)
        {
            r.compare = half == 1;
            Audio x (2, 512), all (2, 512 * 60); int to = 0;
            for (int k = 0; k < 180; ++k) { for (int c = 0; c < 2; ++c) x.copyFrom (c, 0, in, c, k * 512, 512); r.process (x.getWritePointer (0), x.getWritePointer (1), 512, {}); if (k >= 120) { for (int c = 0; c < 2; ++c) all.copyFrom (c, to, x, c, 0, 512); to += 512; } }
            (half == 0 ? wet : dry) = FxLab::loudness (all, rate);
        }
        std::printf ("A/B at equal loudness: processed %.2f LUFS, original %.2f LUFS\n", wet, dry);
        CHECK (std::abs (wet - dry) < 0.3);
    }
}

static double offNote (const Audio& a, double wanted, double from, double to) // mean cents from a note
{
    const auto p = Autotune::findPitch (Autotune::toMono (a), rate);
    double s = 0; int n = 0;
    for (size_t f = (size_t) (from / Autotune::hopSeconds); f < (size_t) (to / Autotune::hopSeconds) && f < p.size(); ++f) if (p[f] > 0) { s += 100 * std::abs (p[f] - wanted); ++n; }
    return n > 20 ? s / n : 1e9;
}

static void testEffects()
{
    // Autopitch: out of tune in, in tune out; the scale decides; harmonies are where they should be; noise and level pass
    {
        const auto flat = voice ([] (double t) { return 57.38 + 0.15 * std::sin (2 * M_PI * 5 * t); }, 2.5); // La2 + 38 cents, with vibrato
        const auto a = through (flat, { slot ("autopitch", { { "key", 0 }, { "scale", 1 }, { "amount", 100 } }) });
        const auto gentle = through (flat, { slot ("autopitch", { { "mode", 3 }, { "amount", 60 } }) });
        const auto scale = through (voice ([] (double) { return 61.1; }, 2), { slot ("autopitch", { { "key", 0 }, { "scale", 1 }, { "amount", 100 } }) }); // Do# isn't in Do maggiore
        std::printf ("Autopitch: %.1f cents off -> %.1f (natural mode %.1f), Do#+10 -> %.1f cents from Do or Re, level %+.2f dB\n", offNote (flat, 57, 0.5, 2), offNote (a, 57, 0.5, 2), offNote (gentle, 57, 0.5, 2),
                     juce::jmin (offNote (scale, 60, 0.5, 1.5), offNote (scale, 62, 0.5, 1.5)), rmsDb (a, 0.5, 2) - rmsDb (flat, 0.5, 2));
        CHECK (offNote (flat, 57, 0.5, 2) > 35 && offNote (a, 57, 0.5, 2) < 4 && offNote (gentle, 57, 0.5, 2) < 26 && juce::jmin (offNote (scale, 60, 0.5, 1.5), offNote (scale, 62, 0.5, 1.5)) < 4 && std::abs (rmsDb (a, 0.5, 2) - rmsDb (flat, 0.5, 2)) < 1.5);
        const auto low = voice ([] (double) { return 57.0; }, 2);
        const auto third = through (low, { slot ("autopitch", { { "mode", 4 }, { "key", 9 }, { "scale", 2 }, { "voices", 1 } }) }), chip = through (low, { slot ("autopitch", { { "mode", 5 } }) }); // La minore: a third above La is Do
        const double added = toneDb (third, Autotune::toHz (60)) - toneDb (low, Autotune::toHz (60));
        std::printf ("  third above: Do3 %+.0f dB; chip: %.1f cents from an octave up\n", added, offNote (chip, 69, 0.5, 1.5));
        CHECK (added > 30 && offNote (chip, 69, 0.5, 1.5) < 5);
        const auto hiss = noise (1, 0.1f);
        CHECK (gap (through (hiss, { slot ("autopitch") }), hiss, 4800) < 0.05 && std::abs (rmsDb (through (hiss, { slot ("autopitch") }), 0.2, 0.9) - rmsDb (hiss, 0.2, 0.9)) < 0.3);
        const auto run = through (voice ([] (double t) { return (t < 0.5 ? 57 : t < 1 ? 60 : t < 1.5 ? 64 : 57) + 0.3; }, 2), { slot ("autopitch", { { "amount", 100 }, { "scale", 0 } }) });
        CHECK (offNote (run, 57, 0.15, 0.4) < 5 && offNote (run, 60, 0.65, 0.9) < 5 && offNote (run, 64, 1.15, 1.4) < 5);
    }
    // Equalizers: what the knob says is what the ear gets
    {
        double worst = 0;
        for (size_t k = 0; k < 9; ++k)
            for (double v : { -12.0, 12.0 })
            {
                auto s = slot ("graphiceq"); s.v[k] = (float) v;
                worst = juce::jmax (worst, std::abs (toneDb (through (sine (Fx::GraphicEq::centres[k], 1.2), { s }), Fx::GraphicEq::centres[k]) + 12.04 - v));
            }
        auto at = [] (double hz, std::initializer_list<std::pair<const char*, double>> v) { return toneDb (through (sine (hz, 1.2), { slot ("eq3", v) }), hz) + 12.04; };
        std::printf ("Equalizers: graphic within %.2f dB of the knob; 3 bands: low +9 -> %.1f at 40 Hz, mid -9 at 2 kHz -> %.1f, high +9 -> %.1f at 14 kHz, cut at 100 -> %.1f at 50 Hz\n", worst, at (40, { { "low", 9 } }), at (2000, { { "mid", -9 }, { "midHz", 2000 } }), at (14000, { { "high", 9 } }), at (50, { { "cut", 100 } }));
        CHECK (worst < 0.1 && std::abs (at (40, { { "low", 9 } }) - 9) < 0.5 && std::abs (at (2000, { { "mid", -9 }, { "midHz", 2000 } }) + 9) < 0.1 && std::abs (at (14000, { { "high", 9 } }) - 9) < 0.7 && std::abs (at (50, { { "cut", 100 } }) + 12.3) < 0.5);
        CHECK (std::abs (at (1000, { { "low", 9 }, { "high", 9 } })) < 1.2);
    }
    // Compressor: curve, times, sidechain
    {
        auto steady = [] (float db) { return toneDb (through (sine (1000, 1.5, Fx::toGain (db)), { slot ("compressor", { { "threshold", -20 }, { "ratio", 4 }, { "attack", 1 }, { "release", 400 } }) }), 1000, 0.8); };
        Audio step = sine (1000, 1.6, 0.032f); // -30 dB, with -10 dB from 0.5 to 1 s
        for (int c = 0; c < 2; ++c) step.applyGain (c, 24000, 24000, 10.0f);
        const auto y = through (step, { slot ("compressor", { { "threshold", -30 }, { "ratio", 10 }, { "attack", 20 }, { "release", 100 } }) });
        auto cut = [&] (double t) { return rmsDb (y, t, t + 0.004) - rmsDb (step, t, t + 0.004); };
        const double full = cut (0.95), in = cut (0.52) / full, out = cut (1.1) / full;
        std::printf ("Compressor: -40 -> %.1f, -10 -> %.1f (curve says -17.5), 0 -> %.1f (-15); after one attack %.0f%%, one release after %.0f%% left\n", steady (-40), steady (-10), steady (0), 100 * in, 100 * out);
        CHECK (std::abs (steady (-40) + 40) < 0.1 && std::abs (steady (-10) + 17.5) < 0.4 && std::abs (steady (0) + 15) < 0.4 && in > 0.5 && in < 0.75 && out > 0.2 && out < 0.5);
        auto s = slot ("compressor", { { "threshold", -30 }, { "ratio", 20 }, { "attack", 1 } }); s.key = 0;
        const auto kick = sine (60, 1, 0.5f, 0.5), pad = sine (800, 1, 0.1f);
        const auto ducked = through (pad, { s }, 120, &kick);
        CHECK (std::abs (rmsDb (ducked, 0.1, 0.45) - rmsDb (pad, 0.1, 0.45)) < 0.05 && rmsDb (ducked, 0.6, 0.9) - rmsDb (pad, 0.6, 0.9) < -12);
    }
    // Tape and exciter: harmonics asked for, no others
    auto spurious = [] (const Audio& a, double hz) // the loudest tone that is not a multiple of hz, dB below the fundamental
    {
        const double top = toneDb (a, hz);
        double worst = -200;
        for (double f = 300; f < 20000; f += 97) if (std::abs (f / hz - std::round (f / hz)) * hz > 60) worst = juce::jmax (worst, toneDb (a, f, 0.3, 0.8));
        return worst - top;
    };
    {
        auto tape = [] (double drive, float level, double hz = 1000) { return through (sine (hz, 1, level), { slot ("tape", { { "drive", drive }, { "wow", 0 }, { "age", 0 } }) }); };
        auto thd = [] (const Audio& a, double hz) { double p = 0; for (int h = 2; h < 8; ++h) p += std::pow (10, toneDb (a, h * hz) / 10); return 10 * std::log10 (p) - toneDb (a, hz); };
        const double small = toneDb (tape (0, 0.01f), 1000) + 40, soft = thd (tape (4, 0.1f), 1000), hard = thd (tape (20, 0.3f), 1000), folded = spurious (tape (24, 0.5f, 7100), 7100);
        const auto wavy = through (sine (440, 4), { slot ("tape", { { "drive", 0 }, { "wow", 100 } }) });
        double lo = 1e9, hi = 0;
        for (auto x : Autotune::findPitch (Autotune::toMono (wavy), rate)) if (x > 0) { lo = juce::jmin (lo, x); hi = juce::jmax (hi, x); }
        std::printf ("Tape: quiet sound %+.2f dB, distortion %.0f dB soft, %.0f dB pushed, fold-back %.0f dB, wow at full %.0f cents end to end\n", small, soft, hard, folded, 100 * (hi - lo));
        CHECK (std::abs (small) < 0.5 && soft < -30 && hard > -20 && folded < -60 && (hi - lo) * 100 > 12 && (hi - lo) * 100 < 40);
        const auto ex = through (sine (4000, 1, 0.1f), { slot ("exciter", { { "hz", 3000 }, { "drive", 24 }, { "colour", 50 }, { "amount", 60 } }) }), below = through (sine (300, 1, 0.1f), { slot ("exciter", { { "hz", 3000 }, { "drive", 24 }, { "amount", 60 } }) });
        std::printf ("Exciter: from 4 kHz it makes 8 kHz %.0f dB, 12 kHz %.0f dB; 300 Hz passes (%.2f dB, harmonics %.0f dB); fold-back %.0f dB\n", toneDb (ex, 8000), toneDb (ex, 12000), toneDb (below, 300) + 20, toneDb (below, 900), spurious (through (sine (4100, 1, 0.1f), { slot ("exciter", { { "hz", 3000 }, { "drive", 24 }, { "amount", 60 } }) }), 4100));
        CHECK (toneDb (ex, 8000) > -45 && toneDb (ex, 12000) > -50 && std::abs (toneDb (below, 300) + 20) < 0.1 && toneDb (below, 900) < -70 && spurious (through (sine (4100, 1, 0.1f), { slot ("exciter", { { "hz", 3000 }, { "drive", 24 }, { "amount", 60 } }) }), 4100) < -60);
    }
    // Reverb: dies by 60 dB in the time asked, wide, no single note ringing, same level short or long
    {
        double worst = 0, first = 0;
        for (double want : { 0.6, 1.6, 4.0 })
        {
            Audio hit (2, (int) (want * 1.5 * rate)); hit.clear();
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 2400; ++i) hit.setSample (c, i, noise (0.05, 0.5f, 3).getSample (c, i));
            const auto y = through (hit, { slot ("reverb", { { "decay", want }, { "mix", 100 }, { "tone", 18000 }, { "cut", 20 } }) });
            const double a = 0.15 + want * 0.1, b = 0.15 + want * 0.7, slope = (rmsDb (y, b, b + 0.05) - rmsDb (y, a, a + 0.05)) / (b - a), t60 = -60 / slope;
            worst = juce::jmax (worst, std::abs (t60 / want - 1));
            std::printf ("Reverb asked %.1f s: %.2f s\n", want, t60);
        }
        const auto wash = through (noise (3, 0.2f), { slot ("reverb", { { "mix", 100 } }) }), shorter = through (noise (3, 0.2f), { slot ("reverb", { { "mix", 100 }, { "decay", 0.5 } }) }), mono = through (noise (3, 0.2f), { slot ("reverb", { { "mix", 100 }, { "width", 0 } }) });
        const auto f = FxLab::analyse (wash, rate);
        first = rmsDb (wash, 1.5, 2.9) - rmsDb (shorter, 1.5, 2.9);
        std::printf ("  left/right correlation %.2f, 1.6 s against 0.5 s %+.1f dB, wet against dry %+.1f dB\n", f.correlation, first, rmsDb (wash, 1.5, 2.9) - rmsDb (noise (3, 0.2f), 1.5, 2.9));
        CHECK (worst < 0.12 && std::abs (f.correlation) < 0.3 && std::abs (first) < 2 && gap (mono, mono) == 0 && FxLab::analyse (mono, rate).correlation > 0.999);
    }
    // Delay: on the beat, dying as asked, never running away
    {
        Audio hit (2, 48000 * 3); hit.clear();
        hit.setSample (0, 100, 0.8f); hit.setSample (1, 100, 0.8f);
        auto echo = [&] (std::initializer_list<std::pair<const char*, double>> v, double bpm) { auto s = slot ("delay", v); for (auto k : { "wobble", "duck" }) s.v[(size_t) Fx::paramIndex (s.type, k)] = 0; s.v[(size_t) Fx::paramIndex (s.type, "highHz")] = 18000; s.v[(size_t) Fx::paramIndex (s.type, "lowHz")] = 20; return through (hit, { s }, bpm); };
        auto when = [] (const Audio& a, double from, double to, int c = 0) { int best = (int) (from * rate); for (int i = best; i < (int) (to * rate); ++i) if (std::abs (a.getSample (c, i)) > std::abs (a.getSample (c, best))) best = i; return (best - 100) / rate; };
        const auto a = echo ({ { "division", 8 }, { "pattern", 0 }, { "feedback", 50 }, { "mix", 100 } }, 100); // quarters at 100 BPM: 0.6 s
        const auto p = echo ({ { "division", 8 }, { "pattern", 1 }, { "feedback", 50 }, { "width", 100 }, { "mix", 100 } }, 120);
        const double e1 = when (a, 0.3, 0.9), e2 = when (a, 0.9, 1.5), drop = 20 * std::log10 (a.getMagnitude (0, (int) (1.15 * rate), 4800) / a.getMagnitude (0, (int) (0.55 * rate), 4800));
        std::printf ("Delay: echoes at %.4f and %.4f s (want 0.6, 1.2), %.1f dB each; ping-pong left %.2f, right %.2f s\n", e1, e2, drop, when (p, 0.3, 0.7, 0), when (p, 0.8, 1.2, 1));
        CHECK (std::abs (e1 - 0.6) < 0.0003 && std::abs (e2 - 1.2) < 0.0006 && std::abs (drop + 6) < 1.5 && p.getMagnitude (1, (int) (0.45 * rate), 4800) < 0.01f && p.getMagnitude (0, (int) (0.95 * rate), 4800) < 0.01f);
        const auto syn = echo ({ { "division", 11 }, { "pattern", 2 }, { "feedback", 0 }, { "mix", 100 } }, 120);
        for (double t : { 0.75, 1.5, 2.0 }) CHECK (std::abs (when (syn, t - 0.1, t + 0.1, t > 1 && t < 1.9 ? 1 : 0) - t) < 0.001); // 3 + 3 + 2 eighths of a bar
        auto wild = slot ("delay", { { "feedback", 98 }, { "division", 2 }, { "mix", 100 } });
        CHECK (through (noise (20, 0.9f), { wild }).getMagnitude (0, 20 * 48000) < 6.0f);
    }
    for (size_t i = 0; i < Fx::types().size(); ++i) { const double cpu = cpuOf ((int) i, 2.0); std::printf ("Cost %-11s %.2f %% of one core\n", Fx::types()[i].id.toRawUTF8(), cpu); CHECK (cpu < 12); }
}

static void testSong()
{
    auto song = [] (int tracks) { auto s = std::make_unique<Song>(); s->count = tracks; s->metronome = false; s->prepare (rate, 512); for (int i = 0; i < tracks; ++i) { s->tracks[(size_t) i]->engine.params.gain = 0.5f; s->tracks[(size_t) i]->engine.params.release = 0.05f; } return s; };
    auto put = [] (Song& s, int i, const Audio& a) { s.tracks[(size_t) i]->audio.add (a, 0); };
    auto n = noise (1, 0.2f);
    n.clear (0, 9600); // the built-in chorus opens in the first 50 ms

    // Lined up: the same sound on two tracks, one through slow effects set to change nothing, is exactly twice one
    {
        auto s = song (2); put (*s, 0, n); put (*s, 1, n);
        const auto plain = s->mixdown (rate);
        auto a = slot ("autopitch"), t = slot ("tape"); a.v[Fx::mixAt] = 0; t.v[Fx::mixAt] = 0;
        s->tracks[1]->fx.set ({ a, t });
        CHECK (gap (s->mixdown (rate), plain) < 1e-5);
        s->tracks[0]->output = 1; s->buses[1].fx.set ({ t });
        CHECK (gap (s->mixdown (rate), plain) < 1e-5);
        s->masterFx.set ({ a });
        CHECK (gap (s->mixdown (rate), plain) < 1e-5);

        // and played live it is what the export writes, late by what latency() says
        s->masterFx.set ({ slot ("compressor") }); s->tracks[1]->sends[0] = 0.5f; s->buses[0].fx.set ({ slot ("reverb", { { "mix", 100 } }) });
        const auto want = s->mixdown (rate);
        s->run = false; s->prepare (rate, 512); s->run = true;
        Audio live (2, 512 * 90);
        juce::MidiBuffer none;
        for (int p = 0; p < live.getNumSamples(); p += 512) { watching = p > 0; s->render (live, p, 512, none, 0); watching = false; }
        float off = 0;
        for (int i = 0; i + s->latency() < live.getNumSamples(); ++i) off = juce::jmax (off, std::abs (live.getSample (0, i + s->latency()) - want.getSample (0, i)));
        std::printf ("Song: played against exported %.1e, %d samples of latency, %d allocations while playing\n", off, s->latency(), allocations.load());
        CHECK (off < 1e-5f && allocations == 0);
        // stems: groups and lone tracks together make what reaches the master's effects
        s->masterFx.set ({});
        const auto mix = s->mixdown (rate), one = s->stem (1, rate), a0 = s->bounce (rate, -1, 0), a1 = s->bounce (rate, -1, 1);
        float d = 0;
        for (int i = 0; i < 48000; ++i) d = juce::jmax (d, std::abs (mix.getSample (0, i) - SynthEngine::safetyClip (one.getSample (0, i) + a0.getSample (0, i) + a1.getSample (0, i))));
        CHECK (d < 1e-5f);
    }
    // Sidechain across tracks, even from a silent (muted) one and whatever the order; a deleted track takes its number with it
    {
        auto s = song (3); put (*s, 0, sine (800, 1, 0.1f)); put (*s, 2, sine (60, 1, 0.5f, 0.5));
        auto c = slot ("compressor", { { "threshold", -30 }, { "ratio", 20 }, { "attack", 1 } }); c.key = 2;
        s->tracks[0]->fx.set ({ c });
        s->tracks[2]->mute = true;
        const auto y = s->mixdown (rate);
        std::printf ("Sidechain from a muted track: %.1f dB\n", rmsDb (y, 0.6, 0.9) - rmsDb (y, 0.1, 0.45));
        CHECK (rmsDb (y, 0.6, 0.9) - rmsDb (y, 0.1, 0.45) < -12);
        s->removeTrack (1);
        CHECK (s->tracks[0]->fx.chain()[0].key == 1);
        s->removeTrack (1);
        CHECK (s->tracks[0]->fx.chain()[0].key == -1);
    }
    // Any source: a synth played by MIDI through the same chain; the song file keeps chains, groups, sends
    {
        auto s = song (2);
        s->tracks[0]->clip.addEvent (juce::MidiMessage::noteOn (1, 57, 1.0f), 0.0); s->tracks[0]->clip.addEvent (juce::MidiMessage::noteOff (1, 57), 0.8);
        put (*s, 1, n);
        const auto before = s->mixdown (rate);
        s->tracks[0]->fx.set ({ slot ("delay", { { "division", 5 }, { "mix", 50 } }) });
        CHECK (rmsDb (s->stem (0, rate), 1.0, 1.2) > -50 && rmsDb (before, 1.05, 1.25) < rmsDb (s->mixdown (rate), 1.05, 1.25) - 10);
        s->tracks[1]->output = 2; s->tracks[0]->sends[3] = 0.25f; s->buses[2].gain = 0.5f; s->buses[2].fx.set ({ slot ("tape") }); s->masterFx.set ({ slot ("eq3", { { "high", 3 } }) });
        std::array<juce::File, Song::maxTracks> none;
        SongFile::Loaded l;
        CHECK (SongFile::parse (SongFile::toJson (*s, none), l).isEmpty());
        auto t = song (2); SongFile::applyFx (l, *t);
        CHECK (juce::JSON::toString (Fx::toVar (t->tracks[0]->fx.chain())) == juce::JSON::toString (Fx::toVar (s->tracks[0]->fx.chain())) && t->tracks[1]->output == 2 && t->tracks[0]->sends[3] == 0.25f && t->buses[2].gain == 0.5f && t->buses[2].fx.size() == 1 && t->masterFx.chain()[0].v[2] == 3.0f);
        CHECK (SongFile::parse (SongFile::toJson (*s, none).replace ("\"tape\"", "\"boh\""), l).isNotEmpty());
    }
}

static void testLab()
{
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("ritmo-memoria", "");
    CHECK (std::abs (FxLab::loudness (sine (997, 5, 0.1f), rate) + 20.0) < 0.15); // BS.1770: 997 Hz at -20 dBFS in both channels is -20 LUFS (within its own rounding)
    CHECK (std::abs (FxLab::analyse (sine (12000, 1, 0.5f), rate).truePeak + 6.02) < 0.2);
    { Audio chord (2, 96000); chord.clear(); for (int note : { 57, 60, 64, 69, 62, 65 }) { const auto s = sine (Autotune::toHz (note), 2, note == 57 || note == 69 || note == 64 ? 0.1f : 0.05f); for (int c = 0; c < 2; ++c) chord.addFrom (c, 0, s, c, 0, 96000); } CHECK (FxLab::findKey (chord, rate) == 12 + 9); } // La minore

    auto dull = through (voice ([] (double t) { return 57.4 + (t > 1.5 ? 3 : 0) + 0.1 * std::sin (30 * t); }, 3), { slot ("eq3", { { "high", -18 }, { "low", 6 } }) });
    const auto s = FxLab::explore (dull, rate, "voce di prova", nullptr, 12, 120, dir);
    std::printf ("Lab: %zu problems, distance %.1f untouched -> %.1f best of %zu trials (%s)\n", s.problems.size(), s.start, s.trials[0].distance, s.trials.size(), s.problems.empty() ? "" : s.problems[0].text.toRawUTF8());
    CHECK (! s.problems.empty() && s.trials.size() == 12 && s.trials[0].distance < s.start * 0.6 && FxLab::lines (dir.getChildFile ("esperimenti.jsonl")).size() == 12 && FxLab::lines (dir.getChildFile ("ipotesi.jsonl")).size() == 12);
    for (auto& t : s.trials) if (t.after.lufs > -100) CHECK (std::abs (t.after.lufs - s.before.lufs) < 1.0);
    // judged: a disliked chain isn't offered again, and what it was like is held against its kin; one sound is not a rule
    { const FxLab::Memory m (dir); CHECK (! m.similar (s.before, 3).empty()); }
    CHECK (FxLab::vote (s.trials[0].id, -1, "troppo metallica", dir) && FxLab::Memory (dir).taste (s.before, s.trials[0].chain) < -0.5);
    { const FxLab::Memory m (dir); for (auto* e : m.similar (s.before, 10)) CHECK (e->id != s.trials[0].id); }
    const auto rules = FxLab::Memory (dir).rules();
    for (auto& r : *rules.getArray()) CHECK (r["standing"].toString().startsWith ("caso"));
    // aiming at a reference
    const auto aim = FxLab::analyse (through (dull, { slot ("eq3", { { "high", 14 } }), slot ("reverb") }), rate);
    const auto p = FxLab::explore (dull, rate, "voce di prova", &aim, 12, 120, dir);
    std::printf ("  towards a reference: %.1f -> %.1f\n", p.start, p.trials[0].distance);
    CHECK (p.trials[0].distance < p.start * 0.7);
    dir.deleteRecursively();
}

// ---------------------------------------------------------------- the tab, without a window

static std::unique_ptr<Song> open (const juce::File& f)
{
    SongFile::Loaded l;
    if (const auto e = SongFile::parse (f.loadFileAsString(), l); e.isNotEmpty()) { fail (e); return nullptr; }
    auto s = std::make_unique<Song>();
    s->count = (int) l.tracks.size(); s->bpm = l.bpm; s->master = l.master; s->metronome = false;
    s->prepare (rate, 512);
    for (int i = 0; i < s->count; ++i)
    {
        auto& t = *s->tracks[(size_t) i];
        const auto& from = *l.tracks[(size_t) i];
        t.engine.params.copyFrom (from.params); t.clip = from.clip; t.name = from.name;
        juce::String e;
        if (from.instrument.isNotEmpty()) t.engine.setInstrument (Sfz::load (juce::File (from.instrument), e));
        if (from.audio.isNotEmpty()) SongFile::placeAudio (t.audio, from, readAudioFile (f.getSiblingFile ("Audio").getChildFile (from.audio), rate, 600), rate);
    }
    SongFile::applyFx (l, *s);
    return s;
}
static juce::Button* button (juce::Component& c, const juce::String& title) // as a screen reader finds it
{
    for (auto* k : c.getChildren())
    {
        if (! k->isVisible()) continue;
        if (auto* b = dynamic_cast<juce::Button*> (k); b != nullptr && (b->getButtonText() == title || b->getTitle() == title)) return b;
        if (auto* b = button (*k, title)) return b;
    }
    return nullptr;
}
static bool press (juce::Component& c, const juce::String& title) { auto* b = button (c, title); if (b == nullptr || ! b->onClick) return false; if (b->getClickingTogglesState()) b->setToggleState (! b->getToggleState(), juce::dontSendNotification); b->onClick(); return true; }

static int photo (const juce::File& f, const juce::File& to)
{
    auto s = open (f);
    if (s == nullptr) return 1;
    Ui::Look look;
    juce::LookAndFeel::setDefaultLookAndFeel (&look);
    {
        FxView v (*s);
        v.title = [&] (int i) { return s->tracks[(size_t) i]->name; };
        v.place = [&] { return s->position.load(); };
        v.setBounds (0, 0, 1240, 392);
        to.createDirectory();
        Audio out (2, 512);
        juce::MidiBuffer none;
        s->startPos = (juce::int64) (10 * s->barSeconds() * rate); s->run = true;
        int shot = 0;
        for (int id : { 1, 2, 3, 4, 5, 6, 7, FxView::group, FxView::group + 1, FxView::group + 2, FxView::master })
        {
            v.choose (id);
            for (int k = 0; k < juce::jmax (1, v.rack().size()); ++k)
            {
                if (v.rack().size() > 0) press (v, juce::String (k + 1) + ". " + Fx::types()[(size_t) v.rack().chain()[(size_t) k].type].name);
                for (int b = 0; b < 40; ++b) { s->render (out, 0, 512, none, 0); if (b % 3 == 0) v.tick(); }
                if (! s->tracks[4]->fx.empty() && id == 5 && k == 0) press (v, "Nel tempo"); else press (v, "Grafico");
                juce::Image picture (juce::Image::RGB, v.getWidth(), v.getHeight(), true);
                { juce::Graphics g (picture); g.fillAll (Ui::ground); v.paintEntireComponent (g, true); }
                const auto png = to.getChildFile (juce::String (++shot).paddedLeft ('0', 2) + ".png");
                png.deleteFile();
                juce::FileOutputStream file (png);
                juce::PNGImageFormat().writeImageToStream (picture, file);
            }
        }
        std::printf ("%d pictures in %s\n", shot, to.getFullPathName().toRawUTF8());
    }
    juce::LookAndFeel::setDefaultLookAndFeel (nullptr);
    return 0;
}

struct FxViewTest { static void run(); };
void FxViewTest::run() // the buttons do what they say, and Undo takes each of them back
{
    Song s;
    s.count = 3; s.metronome = false; s.prepare (rate, 512);
    Notes::History h;
    h.mixer = [&] { return std::any (s.mixer()); };
    auto undo = [&] (bool redo) { Notes::History::Step step; const auto now = [&] (int t) { return s.tracks[(size_t) t]->clip; }; const bool did = redo ? h.redo (now, step) : h.undo (now, step); if (did) s.setMixer (*std::any_cast<Song::Mixer> (&step.mixer)); return did; };
    FxView v (s);
    v.onChange = [&] { h.changed (std::any (s.mixer())); };
    v.setBounds (0, 0, 1240, 392);
    v.choose (1);
    juce::Image picture (juce::Image::RGB, 1240, 392, true);
    for (size_t t = 0; t < Fx::types().size(); ++t) // every effect has a panel, made from the registry
    {
        s.tracks[0]->fx.set ({ Fx::newSlot ((int) t) });
        v.tick(); v.tick();
        for (auto* b : { "Nel tempo", "Grafico" }) { CHECK (press (v, b)); juce::Graphics g (picture); v.paintEntireComponent (g, true); }
        for (auto& p : Fx::types()[t].params) { bool there = false; std::function<void (juce::Component&)> look = [&] (juce::Component& c) { for (auto* k : c.getChildren()) { there |= k->isVisible() && k->getTitle() == p.name; look (*k); } }; look (v); CHECK (there); }
    }
    s.tracks[0]->fx.set ({ slot ("eq3"), slot ("tape") });
    v.tick();
    CHECK (press (v, "Spegni Nastro") && ! s.tracks[0]->fx.chain()[1].on);
    v.tick();
    CHECK (button (v, "Accendi Nastro") != nullptr && undo (false) && s.tracks[0]->fx.chain()[1].on && undo (true) && ! s.tracks[0]->fx.chain()[1].on && undo (false));
    CHECK (press (v, "Originale (confronto)") && s.tracks[0]->fx.compare && ! s.masterFx.compare);
    CHECK (press (v, "Originale (confronto)") && ! s.tracks[0]->fx.compare);
    CHECK (press (v, "Solo") && s.tracks[0]->solo);
    for (auto* c : v.getChildren()) if (auto* k = dynamic_cast<juce::Slider*> (c); k != nullptr && k->getTitle() == "Mandata B") { CHECK (k->isVisible()); k->setValue (0.5, juce::sendNotificationSync); }
    CHECK (s.tracks[0]->sends[1] == 0.5f);
    { // one Undo list for notes and effects, in order
        const auto now = [&] (int t) { return s.tracks[(size_t) t]->clip; };
        Notes::History::Step a;
        h.changed (1, {});
        h.changed (std::any (s.mixer()));
        CHECK (h.undo (now, a) && a.mixer.has_value() && h.undo (now, a) && a.track == 1 && ! a.mixer.has_value());
        CHECK (h.redo (now, a) && ! a.mixer.has_value() && h.redo (now, a) && a.mixer.has_value() && h.redos.empty());
    }
    // the tempo changes: what is drawn stays on its bars
    auto e = slot ("eq3"); e.lanes = { { 0, { { 2.0, 3.0f } } } }; e.spans = { { 1.0, 3.0 } };
    s.masterFx.set ({ e });
    auto m = s.mixer(); m.retime (0.5); s.setMixer (m);
    CHECK (s.masterFx.chain()[0].lanes[0].points[0].first == 1.0 && s.masterFx.chain()[0].spans[0].second == 1.5);
    // a line redrawn while it plays leaves no gap
    {
        Fx::Rack r; r.prepare (rate);
        auto q = slot ("eq3"); q.lanes = { { Fx::gainAt, { { 0.0, 0.0f } } } };
        r.set ({ q });
        float low = 1; std::vector<float> a (256), b (256);
        for (int k = 0; k < 60; ++k) { std::fill (a.begin(), a.end(), 0.5f); b = a; if (k == 30) { auto c = r.chain(); c[0].lanes[0].points.push_back ({ 5.0, -3.0f }); r.set (c); } Fx::Moment t; t.running = true; r.process (a.data(), b.data(), 256, t); if (k > 5) for (auto x : a) low = juce::jmin (low, x); }
        CHECK (low > 0.45f);
    }
    for (auto& [name, json] : Fx::factory()) { Fx::Chain c; juce::String n; CHECK (Fx::readPreset (json, c, n).isEmpty() && n == name && c.size() >= 2); }
    // before: the sound as it arrives, for the laboratory
    s.tracks[0]->audio.add (sine (500, 1, 0.2f), 0); s.tracks[0]->engine.params.gain = 1.0f;
    s.tracks[0]->fx.set ({ slot ("eq3", { { "gain", -20 } }) }); s.masterFx.set ({});
    CHECK (rmsDb (s.bounce (rate, 0, -1, true), 0.3, 0.9) - rmsDb (s.bounce (rate, 0, -1), 0.3, 0.9) > 19.5);
    // Improve, from the search to the vote
    v.memory = juce::File::getSpecialLocation (juce::File::tempDirectory).getNonexistentChildFile ("ritmo-memoria", "");
    s.tracks[0]->audio.add (sine (500, 2, 0.2f), 0);
    v.explore ({});
    CHECK (v.busy);
    const auto start = juce::Time::getMillisecondCounter();
    std::function<void()> wait = [&] { if (v.busy && juce::Time::getMillisecondCounter() - start < 60000) juce::Timer::callAfterDelay (50, wait); else juce::MessageManager::getInstance()->stopDispatchLoop(); };
    wait();
    juce::MessageManager::getInstance()->runDispatchLoop();
    CHECK (! v.busy && v.session != nullptr && v.session->trials.size() > 5);
    if (v.session == nullptr) return;
    v.tick();
    { juce::Graphics g (picture); g.fillAll (Ui::ground); v.paintEntireComponent (g, true); }
    if (const auto to = juce::SystemStats::getEnvironmentVariable ("RITMO_FOTO", {}); to.isNotEmpty()) { juce::File (to).deleteFile(); juce::FileOutputStream file { juce::File (to) }; juce::PNGImageFormat().writeImageToStream (picture, file); }
    const auto old = s.tracks[0]->fx.chain();
    CHECK (press (v, "Usa") && s.tracks[0]->fx.chain().size() == v.session->trials[0].chain.size());
    CHECK (undo (false) && s.tracks[0]->fx.chain().size() == old.size() && s.tracks[0]->fx.chain()[0].type == old[0].type);
    CHECK (press (v, "Mi piace") && FxLab::lines (v.memory.getChildFile ("preferenze.jsonl")).size() == 1);
    CHECK (v.memory.deleteRecursively());
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    juce::StringArray a;
    for (int i = 1; i < argc; ++i) a.add (juce::CharPointer_UTF8::isValidString (argv[i], INT_MAX) ? juce::String::fromUTF8 (argv[i]) : juce::String (argv[i]));
    const auto what = a[0];
    if (what == "--list") { print (Fx::registry ([] (int i) { return cpuOf (i, 0.5); })); return 0; }
    if (what == "--analyse" && a.size() > 1)
    {
        const auto x = load (a[1]);
        if (x.getNumSamples() == 0) return fail ("can't read " + a[1]);
        const auto f = FxLab::analyse (x, rate);
        auto v = f.toVar();
        juce::Array<juce::var> found;
        for (auto& p : FxLab::diagnose (f)) { auto* o = new juce::DynamicObject(); o->setProperty ("id", p.id); o->setProperty ("measured", p.text); o->setProperty ("guess", p.guess); o->setProperty ("severity", p.severity); found.add (juce::var (o)); }
        v.getDynamicObject()->setProperty ("problems", found);
        print (v);
        return 0;
    }
    if (what == "--apply" && a.size() > 3)
    {
        const auto e = applyFile (juce::JSON::parse (path (a[1]).loadFileAsString()), a[2], a[3], a.size() > 4 ? juce::jlimit (30.0, 300.0, a[4].getDoubleValue()) : 120.0, a[5]);
        return e.isEmpty() ? 0 : fail (e);
    }
    if (what == "--batch" && a.size() > 1)
    {
        const auto jobs = juce::JSON::parse (path (a[1]).loadFileAsString());
        if (! jobs.isArray()) return fail ("a list of jobs is expected");
        int bad = 0;
        for (auto& j : *jobs.getArray())
        {
            const auto chain = j["chain"].isString() ? juce::JSON::parse (path (j["chain"].toString()).loadFileAsString()) : j["chain"];
            const auto e = applyFile (chain, j["in"].toString(), j["out"].toString(), juce::jlimit (30.0, 300.0, (double) j.getProperty ("bpm", 120.0)), j["key"].toString());
            std::printf ("%s %s\n", e.isEmpty() ? "ok" : "ERROR", (e.isEmpty() ? j["out"].toString() : e).toRawUTF8());
            bad += e.isEmpty() ? 0 : 1;
        }
        return bad == 0 ? 0 : 1;
    }
    const auto profiles = FxLab::memoryFolder().getChildFile ("profili");
    if (what == "--profile" && a.size() > 2)
    {
        auto x = load (a[2]);
        if (x.getNumSamples() == 0) return fail ("can't read " + a[2]);
        if (a.size() > 4)
        {
            const int from = juce::jlimit (0, x.getNumSamples(), (int) (a[3].getDoubleValue() * rate)), to = juce::jlimit (from, x.getNumSamples(), (int) (a[4].getDoubleValue() * rate));
            if (to - from < 4800) return fail ("the piece is too short");
            Audio cut (x.getNumChannels(), to - from);
            for (int c = 0; c < x.getNumChannels(); ++c) cut.copyFrom (c, 0, x, c, from, to - from);
            x = cut;
        }
        const auto v = FxLab::analyse (x, rate).toVar();
        v.getDynamicObject()->setProperty ("from", path (a[2]).getFileName());
        profiles.createDirectory();
        if (! profiles.getChildFile (juce::File::createLegalFileName (a[1]) + ".json").replaceWithText (juce::JSON::toString (v))) return fail ("can't write the profile");
        print (v);
        return 0;
    }
    if (what == "--lab" && a.size() > 1)
    {
        const auto x = load (a[1]);
        if (x.getNumSamples() == 0) return fail ("can't read " + a[1]);
        FxLab::Features aim;
        const bool aimed = a.size() > 2 && a[2] != "-";
        if (aimed)
        {
            const auto f = profiles.getChildFile (juce::File::createLegalFileName (a[2]) + ".json");
            if (! f.existsAsFile()) return fail ("no profile called " + a[2]);
            aim = FxLab::Features::fromVar (juce::JSON::parse (f.loadFileAsString()));
        }
        print (FxLab::toVar (FxLab::explore (x, rate, path (a[1]).getFileNameWithoutExtension(), aimed ? &aim : nullptr, a.size() > 3 ? juce::jlimit (1, 200, a[3].getIntValue()) : 24)));
        return 0;
    }
    if (what == "--vote" && a.size() > 2) return FxLab::vote (a[1], a[2].getDoubleValue(), a.size() > 3 ? a.joinIntoString (" ", 3) : juce::String()) ? 0 : fail ("can't write the memory");
    if (what == "--memory")
    {
        const FxLab::Memory m;
        auto* o = new juce::DynamicObject();
        o->setProperty ("folder", FxLab::memoryFolder().getFullPathName()); o->setProperty ("experiments", (int) m.entries.size()); o->setProperty ("rules", m.rules());
        if (a.size() > 1)
        {
            const auto x = load (a[1]);
            if (x.getNumSamples() == 0) return fail ("can't read " + a[1]);
            juce::Array<juce::var> near;
            for (auto* e : m.similar (FxLab::analyse (FxLab::loudest (x, rate, 6), rate), 5)) { auto* q = new juce::DynamicObject(); q->setProperty ("experiment", e->id); q->setProperty ("sound", e->sound); q->setProperty ("improvement", e->gain); q->setProperty ("vote", e->votes > 0 ? juce::var (e->vote) : juce::var()); q->setProperty ("chain", Fx::toVar (e->chain)); near.add (juce::var (q)); }
            o->setProperty ("similar", near);
        }
        print (juce::var (o));
        return 0;
    }
    if (what == "--photo" && a.size() > 2) return photo (path (a[1]), path (a[2]));
    if (what == "--test")
    {
        for (auto [name, f] : { std::pair { "engine", testEngine }, { "effects", testEffects }, { "song", testSong }, { "lab", testLab }, { "view", FxViewTest::run } }) if (a.size() < 2 || a[1] == name) f();
        std::printf (failures == 0 ? "EFFECTS: ALL TESTS PASSED\n" : "EFFECTS: %d FAILED\n", failures);
        return failures == 0 ? 0 : 1;
    }
    std::printf ("RitmoFx --list | --analyse | --apply | --batch | --lab | --profile | --vote | --memory | --test (see the top of tools/RitmoFx.cpp)\n");
    return what.isEmpty() ? 0 : 1;
}
