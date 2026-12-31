// Offline render test: drives the real engine with MIDI, no hardware or audio device needed.
// Also: `RenderTest <folder>` writes reference WAVs, `RenderTest --stress <minutes>` runs the real-time stress test,
// `RenderTest --song <file.lmsong> <out.wav>` exports a song.
#ifdef _WIN32
 #define NOMINMAX
 #include <windows.h>
 #include <psapi.h> // process memory for the stress test's leak check
#endif
#include <juce_audio_devices/juce_audio_devices.h>
#include "Synth.h"
#include "MidiQueue.h"
#include "Recording.h"
#include "Presets.h"
#include "MidiMap.h"
#include "Sfz.h"
#include "Library.h"
#include "Separate.h"
#include "Preview.h"
#include "Song.h"
#include "SongFile.h"
#include "Patterns.h"
#include "Grid.h"
#include "Notes.h"
#include <thread>
#include <set>

static int failures = 0;
#define CHECK(cond) do { if (! (cond)) { ++failures; std::printf ("FAIL line %d: %s\n", __LINE__, #cond); } } while (0)

constexpr double sr = 48000.0;
constexpr int block = 256;

// Renders `seconds`, sending `events` at the first sample. Returns the rendered mono channel.
static std::vector<float> run (SynthEngine& e, double seconds, std::initializer_list<juce::MidiMessage> events = {})
{
    juce::AudioBuffer<float> buf (2, block);
    std::vector<float> out;
    juce::MidiBuffer midi;
    for (auto& m : events) midi.addEvent (m, 0);
    for (int done = 0; done < seconds * sr; done += block)
    {
        e.render (buf, 0, block, midi);
        midi.clear();
        out.insert (out.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
    }
    return out;
}

static float rms (const std::vector<float>& v)  { double s = 0; for (auto x : v) s += x * x; return (float) std::sqrt (s / v.size()); }
static float peak (const std::vector<float>& v) { float p = 0; for (auto x : v) p = std::max (p, std::abs (x)); return p; }

static std::unique_ptr<SynthEngine> fresh (int wave = 1)
{
    auto e = std::make_unique<SynthEngine>();
    e->params.wave = wave;
    e->prepare (sr);
    return e;
}

using M = juce::MidiMessage;

// Reference renders for listening before/after a change: `RenderTest <folder>`. Same offline path as Export WAV,
// each normalized to -20 dBFS RMS so comparisons are at equal loudness.
static void writeReferences (const juce::File& dir)
{
    struct Note { int n; double on, off; float vel; };
    auto make = [&] (const char* name, std::vector<Note> notes, auto setParams, std::vector<M> extra = {})
    {
        juce::MidiMessageSequence take;
        for (auto& x : notes)
        {
            take.addEvent (M::noteOn (1, x.n, x.vel).withTimeStamp (x.on));
            take.addEvent (M::noteOff (1, x.n).withTimeStamp (x.off));
        }
        for (auto& m : extra) take.addEvent (m);
        take.updateMatchedPairs();
        SynthParams p;
        setParams (p);
        auto audio = renderOffline (take, p, 48000.0);
        double sq = 0;
        for (int i = 0; i < audio.getNumSamples(); ++i) sq += (double) audio.getSample (0, i) * audio.getSample (0, i);
        const float rmsNow = (float) std::sqrt (sq / audio.getNumSamples());
        float g = juce::Decibels::decibelsToGain (-20.0f) / juce::jmax (rmsNow, 1e-9f);
        g = juce::jmin (g, 0.99f / juce::jmax (audio.getMagnitude (0, audio.getNumSamples()), 1e-9f)); // never clip the file
        audio.applyGain (g);
        const auto f = dir.getChildFile (juce::String (name) + ".wav");
        const auto path = f.getFullPathName(); // keep the String alive while printf reads its buffer
        std::printf ("%s %s (%.1f s, gain %+.1f dB)\n", writeWav (audio, 48000.0, f) ? "wrote" : "FAILED", path.toRawUTF8(),
                     audio.getNumSamples() / 48000.0, juce::Decibels::gainToDecibels (g));
    };
    dir.createDirectory();
    make ("01_saw_chord", { { 48, 0, 2.5, 0.8f }, { 52, 0, 2.5, 0.8f }, { 55, 0, 2.5, 0.8f }, { 60, 0, 2.5, 0.8f } },
          [] (SynthParams& p) { p.wave = 1; p.cutoff = 3000.0f; });
    make ("02_square_bass", { { 33, 0, 0.45, 1 }, { 36, 0.5, 0.95, 1 }, { 40, 1.0, 1.45, 1 }, { 31, 1.5, 1.95, 1 } },
          [] (SynthParams& p) { p.wave = 2; p.cutoff = 800.0f; p.resonance = 3.0f; p.decay = 0.2f; p.sustain = 0.4f; p.release = 0.1f; });
    make ("03_pulse_pwm", { { 57, 0, 3, 0.8f }, { 61, 0, 3, 0.8f }, { 64, 0, 3, 0.8f } },
          [] (SynthParams& p) { p.wave = 5; p.lfoTarget = 3; p.lfoDepth = 0.8f; p.lfoRate = 1.0f; p.cutoff = 5000.0f; });
    std::vector<M> wheel;
    for (int k = 0; k <= 20; ++k) wheel.push_back (M::controllerEvent (1, 1, k * 127 / 20).withTimeStamp (1.0 + k * 0.05));
    make ("04_sine_vibrato_modwheel", { { 69, 0, 3, 0.9f } }, [] (SynthParams& p) { p.wave = 0; p.lfoRate = 5.5f; }, wheel);
    make ("05_filter_sweep", { { 45, 0, 4, 1 } },
          [] (SynthParams& p) { p.wave = 1; p.lfoTarget = 1; p.lfoDepth = 1.0f; p.lfoRate = 0.5f; p.cutoff = 800.0f; p.resonance = 6.0f; });
    std::vector<Note> arp;
    int i = 0;
    for (int n : { 84, 88, 91, 96, 100, 103, 108, 103, 100, 96 }) { arp.push_back ({ n, i * 0.25, i * 0.25 + 0.22, 0.9f }); ++i; }
    make ("06_high_saw_arpeggio", arp, [] (SynthParams& p) { p.wave = 1; p.cutoff = 20000.0f; p.release = 0.1f; });
    make ("07_triangle_tremolo", { { 62, 0, 2.5, 0.9f }, { 66, 0, 2.5, 0.9f }, { 69, 0, 2.5, 0.9f } },
          [] (SynthParams& p) { p.wave = 3; p.lfoTarget = 2; p.lfoDepth = 0.7f; p.lfoRate = 6.0f; });
    std::vector<Note> plucks;
    i = 0;
    for (int n : { 60, 64, 67, 72, 67, 64, 60 }) { plucks.push_back ({ n, i * 0.3, i * 0.3 + 0.12, 0.9f }); ++i; }
    make ("08_pluck_sustain0", plucks, [] (SynthParams& p) { p.wave = 3; p.decay = 0.25f; p.sustain = 0.0f; p.release = 0.2f; p.cutoff = 3000.0f; });
}

static double memoryMb() // this process's private memory
{
   #ifdef _WIN32
    PROCESS_MEMORY_COUNTERS_EX pmc {};
    if (GetProcessMemoryInfo (GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*> (&pmc), sizeof (pmc)))
        return pmc.PrivateUsage / (1024.0 * 1024.0);
   #endif
    return 0.0;
}

// `RenderTest --probe <file.sfz>`: loads a real sample library, reports load time/memory/regions and plays a few
// notes across its range at three velocities, checking every sample is finite and bounded.
// `RenderTest --probe <file.mid>`: lists the parts the app would open (drums, then one line per track).
static int runProbe (const juce::File& f)
{
    if (f.hasFileExtension ("mid;midi"))
    {
        juce::FileInputStream in (f);
        MidiParts mp;
        if (! in.openedOk() || ! readMidiParts (in, mp)) { std::printf ("PROBE FAILED: not a MIDI file\n"); return 1; }
        auto line = [] (const char* name, const juce::MidiMessageSequence& s)
        {
            int n = 0; for (auto* e : s) n += e->message.isNoteOn() ? 1 : 0;
            std::printf ("  %-10s %4d notes, ends %.2f s\n", name, n, s.getEndTime());
        };
        std::printf ("%s: %.1f BPM\n", f.getFileName().toRawUTF8(), mp.bpm);
        line ("Drums", mp.drums);
        for (auto& p : mp.parts) line (p.name.toRawUTF8(), p.seq);
        std::printf ("PROBE OK\n");
        return 0;
    }
    const double m0 = memoryMb(), t0 = juce::Time::getMillisecondCounterHiRes();
    juce::String error;
    auto inst = Sfz::load (f, error);
    if (inst == nullptr) { std::printf ("PROBE FAILED: %s\n", error.toRawUTF8()); return 1; }
    const auto* s = static_cast<InstrumentSound*> (inst.get());
    int lo = 127, hi = 0;
    for (auto& r : s->regions) { lo = std::min (lo, r.lokey); hi = std::max (hi, r.hikey); }
    std::printf ("Loaded %s: %zu regions, keys %d..%d, %.1f s, +%.0f MB\n", f.getFileName().toRawUTF8(), s->regions.size(), lo, hi,
                 (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, memoryMb() - m0);
    juce::AudioBuffer<float> b (2, 480);
    bool ok = true;
    for (int note = lo; note <= hi; note += std::max (1, (hi - lo) / 8))
        for (float vel : { 0.2f, 0.6f, 1.0f })
        {
            SynthEngine e; // fresh each time: the previous note's release tail must not leak into this measurement
            e.setInstrument (inst);
            e.prepare (48000.0);
            juce::MidiBuffer ev;
            ev.addEvent (juce::MidiMessage::noteOn (1, note, vel), 0);
            float pk = 0;
            for (int i = 0; i < 50; ++i) // 0.5 s
            {
                e.render (b, 0, 480, ev);
                if (i == 0) ev.clear();
                if (i == 25) ev.addEvent (juce::MidiMessage::noteOff (1, note), 0);
                for (int c = 0; c < 2; ++c) for (int k = 0; k < 480; ++k) { const float x = b.getSample (c, k); ok &= std::isfinite (x); pk = std::max (pk, std::abs (x)); }
            }
            std::printf ("  note %3d vel %.1f: peak %.3f\n", note, vel, pk);
            ok &= pk <= 1.0f;
        }
    std::printf (ok ? "PROBE OK\n" : "PROBE FAILED: non-finite or overloaded output\n");
    return ok ? 0 : 1;
}

// Real-time stress: the real default output device, the app's engine and lock-free MIDI path, a "keyboard"
// thread hammering MIDI and a "GUI" thread turning knobs and switching presets. Every block is checked and then
// silenced, so nothing reaches the headphones. Prints one line per minute; returns 0 if nothing went wrong.
static int runStress (int minutes)
{
    struct Stress : juce::AudioIODeviceCallback
    {
        SynthEngine engine;
        MidiQueue queue;
        juce::MidiBuffer midi;
        double rate = 48000.0;
        std::atomic<double> worstMs { 0.0 }, budgetMs { 10.0 };
        std::atomic<juce::int64> blocks { 0 }, overBudget { 0 }, badSamples { 0 };
        std::atomic<float> peakOut { 0.0f };
        std::atomic<int> maxVoices { 0 };

        void audioDeviceAboutToStart (juce::AudioIODevice* d) override
        {
            rate = d->getCurrentSampleRate();
            budgetMs = d->getCurrentBufferSizeSamples() * 1000.0 / rate;
            engine.prepare (rate);
            midi.ensureSize (MidiQueue::capacity * 16);
        }
        void audioDeviceStopped() override {}

        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                               const juce::AudioIODeviceCallbackContext&) override
        {
            const auto t0 = juce::Time::getHighResolutionTicks();
            juce::AudioBuffer<float> buf (out, numOut, n); // refers to the device buffers, no allocation
            midi.clear();
            queue.popInto (midi, n, rate, MidiQueue::now());
            engine.render (buf, 0, n, midi);
            float pk = 0;
            int bad = 0;
            for (int c = 0; c < numOut; ++c)
                for (int i = 0; i < n; ++i) { const float x = out[c][i]; bad += std::isfinite (x) ? 0 : 1; pk = std::max (pk, std::abs (x)); }
            buf.clear(); // silent: checked, never heard
            const double ms = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0;
            if (ms > worstMs.load()) worstMs = ms;
            if (ms > budgetMs.load()) ++overBudget;
            if (pk > peakOut.load()) peakOut = pk;
            badSamples += bad;
            maxVoices = std::max (maxVoices.load(), engine.activeVoices());
            ++blocks;
        }
    } s;


    juce::AudioDeviceManager dm;
    const auto err = dm.initialiseWithDefaultDevices (0, 2);
    auto* dev = dm.getCurrentAudioDevice();
    if (err.isNotEmpty() || dev == nullptr) { std::printf ("Stress: no audio device (%s)\n", err.toRawUTF8()); return 2; }
    std::printf ("Stress: %d min on '%s', %.0f Hz, %d-sample buffer (%.1f ms budget), output silenced\n", minutes,
                 dev->getName().toRawUTF8(), dev->getCurrentSampleRate(), dev->getCurrentBufferSizeSamples(),
                 dev->getCurrentBufferSizeSamples() * 1000.0 / dev->getCurrentSampleRate());
    dm.addAudioCallback (&s);

    std::atomic<bool> stop { false };
    std::atomic<juce::int64> midiEvents { 0 }, knobMoves { 0 }, presetLoads { 0 };
    std::thread keyboard ([&]
    {
        juce::Random r (1);
        std::vector<int> held;
        auto send = [&] (const juce::MidiMessage& m) { s.queue.push (m, MidiQueue::now()); ++midiEvents; };
        for (int step = 0; ! stop; ++step)
        {
            const int what = r.nextInt (100);
            if (what < 45)      { const int n = 24 + r.nextInt (85); send (M::noteOn (1, n, 0.1f + 0.9f * r.nextFloat())); held.push_back (n); }
            else if (what < 85) { if (! held.empty()) { const auto k = (size_t) r.nextInt ((int) held.size()); send (M::noteOff (1, held[k])); held.erase (held.begin() + (long) k); } }
            else if (what < 90) send (M::controllerEvent (1, 1, r.nextInt (128)));   // mod wheel
            else if (what < 95) send (M::pitchWheel (1, r.nextInt (16384)));
            else if (what < 98) send (M::controllerEvent (1, 64, r.nextBool() ? 127 : 0)); // sustain pedal
            else if (what < 99) for (int k = 0; k < 40; ++k) { const int n = 24 + r.nextInt (85); send (M::noteOn (1, n, 1.0f)); held.push_back (n); } // steal storm
            else                { send (M::allNotesOff (1)); held.clear(); }
            std::this_thread::sleep_for (std::chrono::milliseconds (5 + r.nextInt (40)));
        }
    });
    std::thread gui ([&]
    {
        juce::Random r (2);
        for (int step = 0; ! stop; ++step)
        {
            int k = 0;
            const int target = r.nextInt (19);
            s.engine.params.forEach ([&] (const char*, auto& v, auto lo, auto hi)
            {
                if (k++ == target) v = static_cast<decltype (lo)> (lo + (hi - lo) * r.nextDouble());
            });
            ++knobMoves;
            if (step % 200 == 199) // every ~10 s
            {
                juce::String name;
                const auto& f = Presets::factory()[(size_t) r.nextInt ((int) Presets::factory().size())];
                Presets::fromJson (Presets::factoryJson (f), s.engine.params, name);
                ++presetLoads;
            }
            std::this_thread::sleep_for (std::chrono::milliseconds (50));
        }
    });

    const double memStart = memoryMb();
    double memAfterWarmup = 0, worstEver = 0;
    for (int minute = 1; minute <= minutes; ++minute)
    {
        juce::Thread::sleep (60000);
        const double w = s.worstMs.exchange (0.0);
        worstEver = std::max (worstEver, w);
        const double mem = memoryMb();
        if (minute == 1) memAfterWarmup = mem;
        std::printf ("min %2d | worst block %.3f of %.1f ms | over budget %lld | bad samples %lld | peak %.3f | max voices %d | CPU %.1f%% | MIDI %lld, knobs %lld, presets %lld | memory %.1f MB | driver xruns %d\n",
                     minute, w, s.budgetMs.load(), (long long) s.overBudget.load(), (long long) s.badSamples.load(), s.peakOut.load(),
                     s.maxVoices.load(), dm.getCpuUsage() * 100.0, (long long) midiEvents.load(), (long long) knobMoves.load(),
                     (long long) presetLoads.load(), mem, dev->getXRunCount());
        std::fflush (stdout);
    }
    stop = true;
    keyboard.join();
    gui.join();
    s.queue.push (M::allNotesOff (1), MidiQueue::now());
    s.engine.params.release = 0.3f;
    juce::Thread::sleep (2000); // let every release finish
    const int voicesLeft = s.engine.activeVoices();
    dm.removeAudioCallback (&s);
    dm.closeAudioDevice();

    const double memGrowth = memoryMb() - memAfterWarmup;
    const bool ok = s.overBudget == 0 && s.badSamples == 0 && s.peakOut <= 1.0f && voicesLeft == 0 && memGrowth < 5.0;
    std::printf ("STRESS %s: %lld blocks, worst block %.3f ms (budget %.1f), over budget %lld, bad samples %lld, peak %.3f, voices left %d, "
                 "memory %.1f -> %.1f MB after warm-up (growth %+.2f MB), MIDI dropped %d\n",
                 ok ? "PASSED" : "FAILED", (long long) s.blocks.load(), worstEver, s.budgetMs.load(), (long long) s.overBudget.load(),
                 (long long) s.badSamples.load(), s.peakOut.load(), voicesLeft, memStart, memAfterWarmup, memGrowth, s.queue.dropped.load());
    return ok ? 0 : 1;
}

// `RenderTest --song <file.lmsong> <out.wav>`: the app's Export WAV without the app.
static int runSong (const juce::File& f, const juce::File& wav)
{
    auto fail = [] (const juce::String& why) { std::printf ("SONG FAILED: %s\n", why.toRawUTF8()); return 1; };
    SongFile::Loaded l;
    if (const auto err = SongFile::parse (f.loadFileAsString(), l); err.isNotEmpty()) return fail (err);
    auto song = std::make_unique<Song>();
    song->count = (int) l.tracks.size();
    song->master = l.master;
    for (size_t i = 0; i < l.tracks.size(); ++i)
    {
        auto& src = *l.tracks[i];
        auto& t = *song->tracks[i];
        t.engine.params.copyFrom (src.params);
        t.clip = src.clip;
        t.mute = src.mute;
        t.solo = src.solo;
        if (src.audio.isNotEmpty())
        {
            t.audio.rate = 48000.0;
            t.audio.tune = src.tune;
            auto file = f.getSiblingFile ("Audio").getChildFile (src.audio);
            if (! file.existsAsFile()) file = f.getSiblingFile (src.audio);
            const auto pool = readAudioFile (file, 48000.0, 1800.0);
            if (pool.getNumSamples() == 0) return fail ("can't read " + file.getFullPathName());
            SongFile::placeAudio (t.audio, src, pool, 48000.0);
        }
        if (src.instrument.isEmpty()) continue;
        if (! juce::File::isAbsolutePath (src.instrument)) return fail ("instrument path is not absolute: " + src.instrument);
        juce::String err;
        auto inst = Sfz::load (juce::File (src.instrument), err);
        if (inst == nullptr) return fail (src.instrument + ": " + err); // the app would fall back to the synth: here that would be the wrong sound
        t.engine.setInstrument (inst);
    }
    song->bpm = l.bpm;
    SongFile::applyFx (l, *song);
    const auto audio = song->mixdown (48000.0);
    if (audio.getNumSamples() == 0) return fail ("nothing to play");
    return writeWav (audio, 48000.0, wav) ? 0 : fail ("can't write " + wav.getFullPathName());
}

// Splits a song exactly as the Split tab does (it installs what is missing too): RenderTest --split <song> <new folder>
static int runSplit (const juce::File& song, const juce::File& out)
{
    Separate::Job job;
    juce::String shown;
    const auto err = Separate::split (job, song, out, [&] (double part, const juce::String& what)
    {
        if (what != shown) std::printf ("%3.0f%% %s\n", part * 100, what.toRawUTF8());
        shown = what;
    });
    if (err.isNotEmpty()) { std::printf ("SPLIT FAILED: %s\n", err.toRawUTF8()); return 1; }
    for (auto& e : Separate::read (out)) std::printf ("%-7s %s %4.0f dB\n", e.name.toRawUTF8(), e.found ? "found " : "absent", e.db);
    return 0;
}

// tolerance: seconds two times may differ by (a pattern keeps beats, so its clip comes back with rounding)
static bool sameClip (const juce::MidiMessageSequence& a, const juce::MidiMessageSequence& b, double tolerance = 0.0)
{
    if (a.getNumEvents() != b.getNumEvents()) return false;
    for (int i = 0; i < a.getNumEvents(); ++i)
    {
        const auto& x = a.getEventPointer (i)->message;
        const auto& y = b.getEventPointer (i)->message;
        if (std::abs (x.getTimeStamp() - y.getTimeStamp()) > tolerance || x.getRawDataSize() != y.getRawDataSize()
            || std::memcmp (x.getRawData(), y.getRawData(), (size_t) x.getRawDataSize()) != 0) return false;
    }
    return true;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    if (argc > 2 && juce::String (argv[1]) == "--stress") return runStress (juce::String (argv[2]).getIntValue());
    if (argc > 2 && juce::String (argv[1]) == "--probe") return runProbe (juce::File (juce::String (argv[2])));
    if (argc > 3 && juce::String (argv[1]) == "--song") return runSong (juce::File (juce::String (argv[2])), juce::File (juce::String (argv[3])));
    if (argc > 3 && juce::String (argv[1]) == "--split") return runSplit (juce::File (juce::String (argv[2])), juce::File (juce::String (argv[3])));
    if (argc > 1) { writeReferences (juce::File (juce::String (argv[1]))); return 0; }

    const auto tw = juce::Time::getMillisecondCounterHiRes();
    const auto& tables = Wavetables::get();
    const double buildMs = juce::Time::getMillisecondCounterHiRes() - tw;
    std::printf ("Wavetables: %zu tables per wave, built in %.0f ms\n", tables.harmonics.size(), buildMs);

    // Table choice: never a harmonic above Nyquist, and no dull highs: the top harmonic is above 0.38 x rate,
    // or the next one wouldn't fit below Nyquist anyway
    for (double rate : { 44100.0, 48000.0, 96000.0 })
        for (double f0 = 8.0; f0 < 0.5 * rate; f0 *= 1.01)
        {
            const int H = tables.harmonics[(size_t) tables.tableFor (f0 / rate)];
            CHECK (H * f0 < rate / 2);
            if (f0 * tables.harmonics.back() >= 0.38 * rate) // very low notes: capped by table size instead
                CHECK (H * f0 >= 0.38 * rate || (H + 1) * f0 >= rate / 2);
        }

    // Note on/off and velocity
    auto e = fresh();
    const float loud = rms (run (*e, 0.2, { M::noteOn (1, 60, 1.0f) }));
    CHECK (loud > 0.01f);
    CHECK (e->activeVoices() == 1);
    run (*e, 0.005, { M::noteOff (1, 60) });
    const auto tail = run (*e, 1.0);
    CHECK (e->activeVoices() == 0);
    CHECK (peak ({ tail.end() - block, tail.end() }) < 1e-4f);

    auto soft = fresh();
    CHECK (rms (run (*soft, 0.2, { M::noteOn (1, 60, 0.3f) })) < loud * 0.6f);

    // Channels 1-16 all play
    auto ch = fresh();
    run (*ch, 0.05, { M::noteOn (16, 64, 1.0f), M::noteOn (9, 40, 1.0f) });
    CHECK (ch->activeVoices() == 2);

    // Sustain pedal holds released notes, pedal-up releases them
    auto sus = fresh();
    run (*sus, 0.1, { M::controllerEvent (1, 64, 127), M::noteOn (1, 60, 1.0f) });
    run (*sus, 0.5, { M::noteOff (1, 60) });
    CHECK (sus->activeVoices() == 1);
    run (*sus, 0.005, { M::controllerEvent (1, 64, 0) });
    run (*sus, 1.0);
    CHECK (sus->activeVoices() == 0);

    // Polyphony, voice stealing, no clipping, nothing stuck after all-notes-off
    auto poly = fresh();
    run (*poly, 0.05, { M::noteOn (1, 48, 1.0f), M::noteOn (1, 52, 1.0f), M::noteOn (1, 55, 1.0f), M::noteOn (1, 60, 1.0f) });
    CHECK (poly->activeVoices() == 4);
    juce::MidiBuffer many;
    for (int n = 30; n < 70; ++n) many.addEvent (M::noteOn (1, n, 1.0f), 0); // 40 notes > 32 voices
    juce::AudioBuffer<float> buf (2, block);
    poly->render (buf, 0, block, many);
    const auto loudest = run (*poly, 0.3);
    CHECK (poly->activeVoices() == 32);
    CHECK (peak (loudest) <= 1.0f);
    run (*poly, 0.005, { M::allNotesOff (1) });
    run (*poly, 1.0);
    CHECK (poly->activeVoices() == 0);

    // Pitch: sine A4 must be 440 Hz (count rising zero crossings over 1 s)
    auto pitch = fresh (0);
    pitch->params.cutoff = 20000.0f;
    const auto s = run (*pitch, 1.1, { M::noteOn (1, 69, 1.0f) });
    int crossings = 0;
    for (size_t i = (size_t) (0.1 * sr); i < (size_t) (1.1 * sr) && i < s.size(); ++i)
        crossings += (s[i - 1] < 0 && s[i] >= 0) ? 1 : 0;
    CHECK (std::abs (crossings - 440) <= 1);

    // Deterministic rendering for the same input
    auto a = fresh(), b = fresh();
    CHECK (run (*a, 0.3, { M::noteOn (1, 57, 0.8f) }) == run (*b, 0.3, { M::noteOn (1, 57, 0.8f) }));
    auto na = fresh (4), nb = fresh (4); // noise too (seeded per voice, not from the clock)
    CHECK (run (*na, 0.3, { M::noteOn (1, 57, 0.8f), M::noteOn (1, 60, 0.8f) }) == run (*nb, 0.3, { M::noteOn (1, 57, 0.8f), M::noteOn (1, 60, 0.8f) }));

    // Performance: time to render 1 s with 32 voices, as a share of real time
    auto perf = fresh();
    perf->render (buf, 0, block, many);
    const auto t0 = juce::Time::getMillisecondCounterHiRes();
    run (*perf, 1.0);
    const auto ms = juce::Time::getMillisecondCounterHiRes() - t0;
    std::printf ("32 voices: 1 s of audio rendered in %.1f ms (%.1f%% of one core)\n", ms, ms / 10.0);
    CHECK (ms < 500.0);

    // MidiQueue: events land at the sample matching their arrival time (480-sample block @ 48 kHz)
    {
        MidiQueue q;
        juce::MidiBuffer out;
        const double t = 100.0;
        q.push (M::noteOn (1, 60, 1.0f), t - 0.004);  // 192 samples old
        q.push (M::noteOn (1, 62, 1.0f), t - 0.002);  // 96 samples old
        q.push (M::noteOff (1, 60), t);
        q.push (M::noteOn (1, 64, 1.0f), t - 1.0);    // stale: clamped to 0
        q.popInto (out, 480, sr, t);
        std::vector<int> pos;
        for (const auto meta : out) pos.push_back (meta.samplePosition);
        CHECK ((pos == std::vector<int> { 0, 287, 383, 479 }));

        for (int i = 0; i < 2000; ++i) q.push (M::noteOn (1, 60, 1.0f), t);
        CHECK (q.dropped == 2000 - (MidiQueue::capacity - 1)); // full queue drops, never blocks or allocates
    }

    // Old path: a producer stalled while holding MidiKeyboardState's lock (e.g. GUI thread preempted) stalls the audio thread too.
    juce::MidiBuffer mb;
    mb.ensureSize (MidiQueue::capacity * 16);
    {
        struct Stall : juce::MidiKeyboardState::Listener
        {
            std::atomic<bool> inside { false };
            void handleNoteOn (juce::MidiKeyboardState*, int, int, float) override { inside = true; juce::Thread::sleep (5); } // runs inside the lock
            void handleNoteOff (juce::MidiKeyboardState*, int, int, float) override {}
        } stall;
        juce::MidiKeyboardState ks;
        ks.addListener (&stall);
        std::thread producer ([&] { ks.noteOn (1, 60, 1.0f); });
        while (! stall.inside) std::this_thread::yield(); // the producer now holds the lock
        const auto a = juce::Time::getMillisecondCounterHiRes();
        ks.processNextMidiBuffer (mb, 0, 480, true);
        const double oldMs = juce::Time::getMillisecondCounterHiRes() - a;
        producer.join();
        ks.removeListener (&stall);

        // New path: the consumer takes no lock; measure its heaviest case, a full queue.
        MidiQueue q;
        for (int i = 0; i < MidiQueue::capacity; ++i) q.push (M::noteOn (1, 60, 1.0f), 100.0);
        mb.clear();
        const auto b = juce::Time::getMillisecondCounterHiRes();
        q.popInto (mb, 480, sr, 100.0);
        const double newMs = juce::Time::getMillisecondCounterHiRes() - b;
        std::printf ("Audio-thread MIDI read with a stalled producer: old %.3f ms (blocked), new %.3f ms (full queue, capped at 256 events)\n", oldMs, newMs);
        CHECK (oldMs > 2.0);  // the hazard is real in the old path
        CHECK (newMs < 0.5);
    }

    // Gain staging: the output stage must be linear for normal playing (no colouring), bounded on overload.
    {
        auto sine = [] (std::initializer_list<int> notes)
        {
            auto e = fresh (0);
            e->params.cutoff = 20000.0f;
            juce::MidiBuffer ev;
            for (int n : notes) ev.addEvent (M::noteOn (1, n, 1.0f), 0);
            juce::AudioBuffer<float> b (2, block);
            std::vector<float> out;
            for (int done = 0; done < 1.5 * sr; done += block)
            {
                e->render (b, 0, block, ev);
                ev.clear();
                out.insert (out.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
            }
            return std::vector<float> (out.begin() + (int) (0.5 * sr), out.begin() + (int) (1.5 * sr)); // 1 s at sustain
        };
        auto dft = [] (const std::vector<float>& x, double f)
        {
            double re = 0, im = 0;
            for (size_t n = 0; n < x.size(); ++n)
            {
                const double a = juce::MathConstants<double>::twoPi * f * (double) n / sr;
                re += x[n] * std::cos (a);
                im -= x[n] * std::sin (a);
            }
            return std::sqrt (re * re + im * im);
        };
        // THD of one full-velocity A4 (1 s = exactly 440 cycles, so no window needed)
        const auto a4 = sine ({ 69 });
        double harm = 0;
        for (int k = 2; k <= 9; ++k) harm += std::pow (dft (a4, 440.0 * k), 2.0);
        const double thdDb = 20.0 * std::log10 (std::sqrt (harm) / dft (a4, 440.0) + 1e-12);

        // Chord vs sum of its notes rendered alone: any difference is distortion from the output stage
        auto chordErrDb = [&] (std::initializer_list<int> notes)
        {
            const auto chord = sine (notes);
            std::vector<float> sum (chord.size(), 0.0f);
            for (int n : notes) { const auto one = sine ({ n }); for (size_t i = 0; i < sum.size(); ++i) sum[i] += one[i]; }
            double err = 0, ref = 0;
            for (size_t i = 0; i < sum.size(); ++i) { err += std::pow (chord[i] - sum[i], 2.0); ref += std::pow (sum[i], 2.0); }
            return 10.0 * std::log10 (err / ref + 1e-30);
        };
        const double chord4 = chordErrDb ({ 57, 61, 64, 69 }), chord8 = chordErrDb ({ 45, 52, 57, 61, 64, 69, 73, 76 });
        std::printf ("Output stage: one-note THD %.1f dB, 4-note chord error %.1f dB, 8-note chord error %.1f dB\n", thdDb, chord4, chord8);
        CHECK (thdDb < -100.0);
        CHECK (chord4 < -100.0);

        // Safety clip: identity below 0.8, continuous (value and slope) at the knee, bounded below 1, odd
        CHECK (SynthEngine::safetyClip (0.8f) == 0.8f && SynthEngine::safetyClip (-0.5f) == -0.5f);
        CHECK (std::abs (SynthEngine::safetyClip (0.8001f) - 0.8001f) < 1e-6f);
        CHECK (SynthEngine::safetyClip (1.0f) < 1.0f && SynthEngine::safetyClip (100.0f) <= 1.0f);
        CHECK (SynthEngine::safetyClip (-100.0f) == -SynthEngine::safetyClip (100.0f));

        // Diagnostics counters: a normal note never touches the limiter; a full-volume 32-note cluster does
        auto quiet = fresh();
        run (*quiet, 0.3, { M::noteOn (1, 60, 1.0f) });
        CHECK (quiet->limiterHits == 0 && quiet->peakLevel > 0.05f && quiet->peakLevel < 0.8f);
        auto loudE = fresh();
        loudE->params.gain = 1.0f;
        juce::MidiBuffer cluster;
        for (int n = 40; n < 72; ++n) cluster.addEvent (M::noteOn (1, n, 1.0f), 0);
        juce::AudioBuffer<float> cb (2, block);
        loudE->render (cb, 0, block, cluster);
        run (*loudE, 0.3);
        std::printf ("Limiter: normal note %lld hits (peak %.3f), 32-note cluster %lld hits (peak %.2f before the clip)\n",
                     (long long) quiet->limiterHits.load(), quiet->peakLevel.load(), (long long) loudE->limiterHits.load(), loudE->peakLevel.load());
        CHECK (loudE->limiterHits > 0 && loudE->peakLevel > 0.8f);
    }

    // Numeric robustness: every rate x block size x wave x filter x extreme cutoff/resonance, with extreme notes,
    // velocities, pitch bend both ways and the cutoff slammed 20 Hz <-> 20 kHz every block.
    {
        int cases = 0, bad = 0;
        for (double rate : { 44100.0, 48000.0, 96000.0 })
            for (int bs : { 1, 37, 64, 256, 512 })
                for (int w = 0; w < 6; ++w)
                    for (int ft = 0; ft < 3; ++ft)
                        for (float cut : { 20.0f, 20000.0f })
                            for (float res : { 0.5f, 10.0f })
                            {
                                SynthEngine e;
                                e.params.wave = w; e.params.filterType = ft; e.params.cutoff = cut; e.params.resonance = res;
                                e.params.lfoTarget = cases % 4; e.params.lfoDepth = 1.0f; e.params.lfoRate = 20.0f; // LFO flat out too
                                e.prepare (rate);
                                juce::AudioBuffer<float> b (2, bs);
                                juce::MidiBuffer ev;
                                bool finite = true;
                                float pk = 0;
                                auto step = [&] (int blocks)
                                {
                                    for (int i = 0; i < blocks; ++i)
                                    {
                                        e.params.cutoff = (i & 1) ? 20.0f : 20000.0f;
                                        e.render (b, 0, bs, ev);
                                        ev.clear();
                                        for (int c = 0; c < 2; ++c)
                                            for (int s = 0; s < bs; ++s)
                                            {
                                                const float x = b.getSample (c, s);
                                                finite &= std::isfinite (x);
                                                pk = std::max (pk, std::abs (x));
                                            }
                                    }
                                };
                                const int perSecond = (int) (rate / bs);
                                for (int n : { 0, 21, 60, 108, 127 }) ev.addEvent (M::noteOn (1, n, n == 60 ? 0.01f : 1.0f), 0);
                                step (perSecond / 10);
                                ev.addEvent (M::pitchWheel (1, 16383), 0); step (perSecond / 10);
                                ev.addEvent (M::pitchWheel (1, 0), 0);     step (perSecond / 10);
                                ev.addEvent (M::allNotesOff (1), 0);       step (perSecond / 2); // release 0.3 s + margin
                                float tail = 0;
                                for (int c = 0; c < 2; ++c) for (int s = 0; s < bs; ++s) tail = std::max (tail, std::abs (b.getSample (c, s)));
                                ++cases;
                                if (! finite || pk > 1.0f || e.activeVoices() != 0 || tail > 1e-4f)
                                {
                                    if (++bad <= 5)
                                        std::printf ("  bad: rate %.0f block %d wave %d filter %d cut %.0f res %.1f -> finite %d peak %.3f voices %d tail %.2g\n",
                                                     rate, bs, w, ft, cut, res, (int) finite, pk, e.activeVoices(), tail);
                                }
                            }
        std::printf ("Robustness: %d/%d cases clean\n", cases - bad, cases);
        CHECK (bad == 0);
    }

    // DC offset and pitch at every sample rate: A4 per waveform, mean over exactly 440 cycles, zero crossings of the sine
    for (double rate : { 44100.0, 48000.0, 96000.0 })
    {
        float worstDc = 0;
        int sineCrossings = 0;
        for (int w = 0; w < 6; ++w)
        {
            SynthEngine e;
            e.params.wave = w; e.params.cutoff = 20000.0f;
            e.prepare (rate);
            juce::AudioBuffer<float> b (2, 1);
            juce::MidiBuffer ev;
            ev.addEvent (M::noteOn (1, 69, 1.0f), 0);
            const int skip = (int) (0.5 * rate), len = (int) rate;
            double sum = 0, sq = 0;
            float prev = 0;
            for (int i = 0; i < skip + len; ++i)
            {
                e.render (b, 0, 1, ev);
                ev.clear();
                const float x = b.getSample (0, 0);
                if (i >= skip)
                {
                    sum += x; sq += (double) x * x;
                    if (w == 0 && prev < 0 && x >= 0) ++sineCrossings;
                }
                prev = x;
            }
            const float dc = (float) (std::abs (sum / len) / std::sqrt (sq / len));
            if (w == 4) CHECK (dc < 4.0f / std::sqrt ((float) len)); // noise: its 1 s mean is random, allow 4 sigma (1/sqrt(N))
            else worstDc = std::max (worstDc, dc);
        }
        std::printf ("Rate %.0f: worst tonal DC %.6f of RMS, sine A4 %d Hz\n", rate, worstDc, sineCrossings);
        CHECK (worstDc < 1e-4f);
        CHECK (std::abs (sineCrossings - 440) <= 1);
    }

    // Aliasing: worst non-harmonic peak below 20 kHz relative to the fundamental (dBc), oscillator alone,
    // 65536-point FFT with a Blackman-Harris window (sidelobes -92 dB = measurement floor).
    {
        constexpr int order = 16, N = 1 << order;
        juce::dsp::FFT fft (order);
        juce::dsp::WindowingFunction<float> window ((size_t) N, juce::dsp::WindowingFunction<float>::blackmanHarris, false);
        auto worstAliasDbc = [&] (int w, double f0, bool naive, double width = 0.5)
        {
            std::vector<float> data (2 * N, 0.0f);
            const double dt = f0 / sr;
            double t = 0;
            for (int i = 0; i < N; ++i)
            {
                data[(size_t) i] = ! naive ? Voice::shape (w, t, dt, width)
                                 : w == 1  ? (float) (2.0 * t - 1.0)
                                 : w == 2  ? (t < 0.5 ? 1.0f : -1.0f)
                                 : w == 5  ? (float) (t >= 1.0 - width ? 2.0 - 2.0 * width : -2.0 * width)
                                           : (float) (4.0 * std::abs (t - 0.5) - 1.0);
                t += dt;
                if (t >= 1.0) t -= 1.0;
            }
            window.multiplyWithWindowingTable (data.data(), (size_t) N);
            fft.performFrequencyOnlyForwardTransform (data.data());
            const double binHz = sr / N;
            auto isHarmonic = [&] (int bin)
            {
                const double k = std::round (bin * binHz / f0);
                return k >= 1 && std::abs (bin - k * f0 / binHz) <= 10.0;
            };
            float fund = 0, worst = 0;
            for (int b = (int) (30 / binHz); b < (int) (20000 / binHz); ++b)
            {
                if (std::abs (b - f0 / binHz) <= 10.0) fund = std::max (fund, data[(size_t) b]);
                else if (! isHarmonic (b)) worst = std::max (worst, data[(size_t) b]);
            }
            return 20.0 * std::log10 (worst / fund + 1e-12);
        };
        struct Osc { int w; double width; const char* name; };
        for (const Osc o : { Osc { 1, 0.5, "saw" }, Osc { 2, 0.5, "square" }, Osc { 3, 0.5, "triangle" },
                             Osc { 5, 0.25, "pulse25" }, Osc { 5, 0.1, "pulse10" } })
        {
            std::printf ("Aliasing %-8s", o.name);
            for (int note : { 45, 69, 93, 108 })
            {
                const double f0 = juce::MidiMessage::getMidiNoteInHertz (note);
                const double now = worstAliasDbc (o.w, f0, false, o.width);
                std::printf ("  %5.0f Hz: naive %6.1f / now %6.1f dBc", f0, worstAliasDbc (o.w, f0, true, o.width), now);
                CHECK (now < -90.0); // before band-limited tables: PolyBLEP saw/square -29..-60, naive triangle -34..-96
            }
            std::printf ("\n");
        }
    }

    // Pulse width shapes the spectrum as theory says: |h_k| ~ |sin(pi k w)| / k. At w = 0.25: h2/h1 = 0.7071, h4 = 0.
    {
        const double f0 = 440.0;
        std::vector<float> x ((size_t) sr);
        double t = 0;
        for (auto& v : x) { v = Voice::shape (5, t, f0 / sr, 0.25); t += f0 / sr; if (t >= 1.0) t -= 1.0; }
        auto h = [&] (int k)
        {
            double re = 0, im = 0;
            for (size_t n = 0; n < x.size(); ++n)
            {
                const double a = juce::MathConstants<double>::twoPi * k * f0 * (double) n / sr;
                re += x[n] * std::cos (a); im -= x[n] * std::sin (a);
            }
            return std::sqrt (re * re + im * im);
        };
        const double h1 = h (1), r2 = h (2) / h1, r4 = h (4) / h1, r8 = h (8) / h1;
        std::printf ("Pulse 25%%: h2/h1 %.4f (want 0.7071), h4/h1 %.1e, h8/h1 %.1e (want 0)\n", r2, r4, r8);
        CHECK (std::abs (r2 - 0.70711) < 0.005 && r4 < 1e-4 && r8 < 1e-4);
    }

    // PWM: LFO on width sweeps the duty cycle (fraction of time the pulse is high) across 0.05..0.95
    {
        auto e = fresh (5);
        e->params.cutoff = 20000.0f; e->params.lfoTarget = 3; e->params.lfoDepth = 1.0f; e->params.lfoRate = 2.0f;
        const auto x = run (*e, 1.3, { M::noteOn (1, 57, 1.0f) });
        double dmin = 1, dmax = 0;
        const size_t win = 480; // 10 ms = 2.2 cycles of A3
        for (size_t i = (size_t) (0.3 * sr); i + win < x.size(); i += win)
        {
            int high = 0;
            for (size_t k = i; k < i + win; ++k) high += x[k] > 0 ? 1 : 0;
            dmin = std::min (dmin, high / (double) win); dmax = std::max (dmax, high / (double) win);
        }
        std::printf ("PWM: duty cycle swept %.2f..%.2f (want ~0.05..0.95)\n", dmin, dmax);
        CHECK (dmin < 0.12 && dmax > 0.88);
    }

    // LFO and mod wheel. Instantaneous frequency per cycle from interpolated rising zero crossings of a sine A4.
    {
        auto cycleFreqs = [] (const std::vector<float>& x, double fromSec)
        {
            std::vector<double> f;
            double lastT = -1;
            for (size_t i = (size_t) (fromSec * sr); i < x.size(); ++i)
                if (x[i - 1] < 0 && x[i] >= 0)
                {
                    const double t = (double) (i - 1) + x[i - 1] / (x[i - 1] - x[i]);
                    if (lastT >= 0) f.push_back (sr / (t - lastT));
                    lastT = t;
                }
            return f;
        };
        auto sineEngine = [] (int target, float depth, float rate)
        {
            auto e = fresh (0);
            e->params.cutoff = 20000.0f;
            e->params.lfoTarget = target; e->params.lfoDepth = depth; e->params.lfoRate = rate;
            return e;
        };

        // Vibrato: full depth = +-1 semitone around 440 Hz, at the set rate
        auto vib = sineEngine (0, 1.0f, 5.0f);
        const auto vf = cycleFreqs (run (*vib, 2.3, { M::noteOn (1, 69, 1.0f) }), 0.3);
        const double fmin = *std::min_element (vf.begin(), vf.end()), fmax = *std::max_element (vf.begin(), vf.end());
        int lfoCycles = 0;
        for (size_t i = 1; i < vf.size(); ++i) lfoCycles += (vf[i - 1] < 440.0 && vf[i] >= 440.0) ? 1 : 0;
        std::printf ("Vibrato: %.1f..%.1f Hz (want 415.3..466.2), %d LFO cycles in 2 s (want 10)\n", fmin, fmax, lfoCycles);
        CHECK (std::abs (fmin / 415.305 - 1.0) < 0.005 && std::abs (fmax / 466.164 - 1.0) < 0.005);
        CHECK (lfoCycles >= 9 && lfoCycles <= 11);

        // Mod wheel adds depth, also for notes started after it moved; wheel at 0 = no vibrato
        auto wheel = sineEngine (0, 0.0f, 5.0f);
        run (*wheel, 0.01, { M::controllerEvent (1, 1, 127) });
        const auto wf = cycleFreqs (run (*wheel, 2.3, { M::noteOn (1, 69, 1.0f) }), 0.3);
        CHECK (std::abs (*std::max_element (wf.begin(), wf.end()) / 466.164 - 1.0) < 0.005);
        auto still = sineEngine (0, 0.0f, 5.0f);
        run (*still, 0.01, { M::controllerEvent (1, 1, 0) });
        const auto sf = cycleFreqs (run (*still, 1.3, { M::noteOn (1, 69, 1.0f) }), 0.3);
        CHECK (*std::max_element (sf.begin(), sf.end()) - *std::min_element (sf.begin(), sf.end()) < 0.1);

        // Tremolo: depth 0.5 swings the level between 50 % and 100 % (per-cycle peaks)
        auto trem = sineEngine (2, 0.5f, 4.0f);
        const auto tx = run (*trem, 2.3, { M::noteOn (1, 69, 1.0f) });
        float pmin = 1e9f, pmax = 0;
        for (size_t i = (size_t) (0.3 * sr); i + 110 < tx.size(); i += 109) // ~one 440 Hz cycle per window
        {
            const float p = *std::max_element (tx.begin() + (long) i, tx.begin() + (long) i + 110);
            pmin = std::min (pmin, p); pmax = std::max (pmax, p);
        }
        std::printf ("Tremolo: level ratio %.3f (want 0.500)\n", pmin / pmax);
        CHECK (std::abs (pmin / pmax - 0.5f) < 0.02f);

        // Filter LFO: low-passed saw gets clearly brighter and darker. Brightness = RMS of the sample-to-sample
        // difference (weights highs); plain RMS barely moves because the low harmonics sit below the cutoff range.
        auto filt = fresh (1);
        filt->params.cutoff = 1000.0f; filt->params.lfoTarget = 1; filt->params.lfoDepth = 1.0f; filt->params.lfoRate = 2.0f;
        const auto fx = run (*filt, 2.3, { M::noteOn (1, 45, 1.0f) });
        float bmin = 1e9f, bmax = 0;
        for (size_t i = (size_t) (0.3 * sr); i + 961 < fx.size(); i += 960)
        {
            double acc = 0;
            for (size_t k = i + 1; k <= i + 960; ++k) acc += std::pow (fx[k] - fx[k - 1], 2.0);
            const float b = (float) std::sqrt (acc / 960);
            bmin = std::min (bmin, b); bmax = std::max (bmax, b);
        }
        std::printf ("Filter LFO: brightness swings %.4f..%.4f (x%.1f)\n", bmin, bmax, bmax / bmin);
        CHECK (bmax > 4.0f * bmin);

        // Slamming the wheel 0 -> 127 with tremolo must not click (depth is smoothed)
        auto jump = sineEngine (2, 0.0f, 4.0f);
        juce::AudioBuffer<float> jb (2, block);
        juce::MidiBuffer jev;
        jev.addEvent (M::noteOn (1, 69, 1.0f), 0);
        float prevS = 0, steady = 0, worst = 0;
        for (int i = 0; i < 60; ++i)
        {
            if (i == 40) jev.addEvent (M::controllerEvent (1, 1, 127), 0);
            jump->render (jb, 0, block, jev);
            jev.clear();
            for (int s = 0; s < block; ++s)
            {
                const float d = std::abs (jb.getSample (0, s) - prevS);
                if (i >= 20 && i < 40) steady = std::max (steady, d);
                if (i >= 40) worst = std::max (worst, d);
                prevS = jb.getSample (0, s);
            }
        }
        CHECK (worst <= steady * 1.05f);

        // CPU with vibrato on all 32 voices
        auto perfV = fresh();
        perfV->params.lfoDepth = 1.0f;
        perfV->render (buf, 0, block, many);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        run (*perfV, 1.0);
        std::printf ("32 voices with vibrato: 1 s rendered in %.1f ms\n", juce::Time::getMillisecondCounterHiRes() - t0);
    }

    // CPU benchmark: ms to render 1 s with 32 sounding voices, median of 5 runs, per LFO target (saw, effects off)
    {
        auto bench = [&] (int target, float depth, float osc2 = 0.0f)
        {
            std::vector<double> t;
            for (int k = 0; k < 5; ++k)
            {
                auto e = fresh();
                e->params.lfoTarget = target; e->params.lfoDepth = depth; e->params.wave = target == 3 ? 5 : 1;
                e->params.osc2Mix = osc2; e->params.osc2Fine = 7.0f; // osc 2: a detuned saw
                e->render (buf, 0, block, many);
                const auto t0 = juce::Time::getMillisecondCounterHiRes();
                run (*e, 1.0);
                t.push_back (juce::Time::getMillisecondCounterHiRes() - t0);
            }
            std::sort (t.begin(), t.end());
            return t[2];
        };
        std::printf ("CPU (32 voices, 1 s, median of 5): LFO off %.1f ms | vibrato %.1f | filter %.1f | tremolo %.1f | PWM %.1f | osc 2 %.1f\n",
                     bench (0, 0.0f), bench (0, 1.0f), bench (1, 1.0f), bench (2, 1.0f), bench (3, 1.0f), bench (0, 0.0f, 0.5f));
    }

    // Effects: delay echo timing/levels, reverb tail vs size and stereo width, chorus modulation, extremes.
    {
        auto stereo = [] (SynthEngine& e, std::vector<std::pair<double, M>> events, double seconds)
        {
            std::vector<float> l, r;
            juce::AudioBuffer<float> b (2, block);
            for (int done = 0; done < seconds * sr; done += block)
            {
                juce::MidiBuffer ev;
                for (auto& [t, m] : events) if (t * sr >= done && t * sr < done + block) ev.addEvent (m, (int) (t * sr) - done);
                e.render (b, 0, block, ev);
                l.insert (l.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
                r.insert (r.end(), b.getReadPointer (1), b.getReadPointer (1) + block);
            }
            return std::make_pair (l, r);
        };
        auto seg = [] (const std::vector<float>& x, double a, double b2) { return std::vector<float> (x.begin() + (long) (a * sr), x.begin() + (long) (b2 * sr)); };
        auto onset = [] (const std::vector<float>& x, double a, double b2, float level)
        {
            for (size_t i = (size_t) (a * sr); i < (size_t) (b2 * sr); ++i) if (std::abs (x[i]) > level) return (double) i / sr;
            return -1.0;
        };

        // Delay: 30 ms sine burst; first echo after delayTime at the dry level (mix 1), the next one x feedback
        auto d = fresh (0);
        d->params.cutoff = 20000.0f; d->params.attack = 0.001f; d->params.release = 0.005f;
        d->params.delayMix = 1.0f; d->params.delayTime = 0.25f; d->params.delayFeedback = 0.5f;
        d->prepare (sr);
        const auto dx = stereo (*d, { { 0.0, M::noteOn (1, 69, 1.0f) }, { 0.03, M::noteOff (1, 69) } }, 1.0).first;
        const float dry = peak (seg (dx, 0.0, 0.1)), e1 = peak (seg (dx, 0.2, 0.35)), e2 = peak (seg (dx, 0.45, 0.6));
        double lag = 0, best = -1; // cross-correlation of the burst with the signal 0.24..0.26 s later
        for (int L = (int) (0.24 * sr); L <= (int) (0.26 * sr); ++L)
        {
            double acc = 0;
            for (int i = 0; i < (int) (0.04 * sr); ++i) acc += (double) dx[(size_t) i] * dx[(size_t) (i + L)];
            if (acc > best) { best = acc; lag = L / sr; }
        }
        std::printf ("Delay: echo after %.4f s (0.25), echo1/dry %.3f (1.0), echo2/echo1 %.3f (0.5)\n", lag, e1 / dry, e2 / e1);
        CHECK (std::abs (lag - 0.25) < 0.5 / sr + 1e-9 && std::abs (e1 / dry - 1.0f) < 0.03f && std::abs (e2 / e1 - 0.5f) < 0.03f);

        // Reverb: tail after a 0.2 s note lasts longer with a bigger room; L and R decorrelated (stereo width)
        auto tail = [&] (float size, float& corr)
        {
            auto e = fresh (0);
            e->params.cutoff = 20000.0f; e->params.release = 0.01f; e->params.reverbMix = 1.0f; e->params.reverbSize = size;
            e->prepare (sr);
            const auto [l, r] = stereo (*e, { { 0.0, M::noteOn (1, 69, 1.0f) }, { 0.2, M::noteOff (1, 69) } }, 6.0);
            double ll = 0, rr = 0, lr = 0;
            for (size_t i = (size_t) (0.4 * sr); i < (size_t) (0.8 * sr); ++i) { ll += l[i] * l[i]; rr += r[i] * r[i]; lr += l[i] * r[i]; }
            corr = (float) (lr / std::sqrt (ll * rr));
            const float start = rms (seg (l, 0.25, 0.26));
            for (double t = 0.25; t + 0.01 < 6.0; t += 0.01)
                if (rms (seg (l, t, t + 0.01)) < start * 0.01f) return t - 0.25; // -40 dB
            return 6.0;
        };
        float cSmall = 0, cBig = 0;
        const double tSmall = tail (0.3f, cSmall), tBig = tail (0.9f, cBig);
        std::printf ("Reverb: -40 dB after %.2f s (size 0.3) vs %.2f s (size 0.9); L/R correlation %.2f / %.2f\n", tSmall, tBig, cSmall, cBig);
        CHECK (tSmall > 0.1 && tBig > 1.5 * tSmall && cSmall < 0.9f && cBig < 0.9f);

        // Chorus: same level, but the sound is modulated (no longer identical to the dry note)
        auto dryE = fresh (0), chE = fresh (0);
        chE->params.chorusMix = 1.0f;
        chE->prepare (sr);
        const auto a = seg (stereo (*dryE, { { 0.0, M::noteOn (1, 57, 1.0f) } }, 2.0).first, 0.5, 2.0);
        const auto c = seg (stereo (*chE, { { 0.0, M::noteOn (1, 57, 1.0f) } }, 2.0).first, 0.5, 2.0);
        double ac = 0, aa = 0, cc = 0;
        for (size_t i = 0; i < a.size(); ++i) { ac += a[i] * c[i]; aa += a[i] * a[i]; cc += c[i] * c[i]; }
        std::printf ("Chorus: correlation with dry %.3f, level %.2f dB\n", ac / std::sqrt (aa * cc), 10 * std::log10 (cc / aa));
        CHECK (ac / std::sqrt (aa * cc) < 0.99 && std::abs (10 * std::log10 (cc / aa)) < 1.0); // before equal-power compensation: -3.09 dB

        // Extremes: every effect flat out (feedback 0.9, biggest room), odd and oversized blocks: finite, bounded
        int bad = 0;
        for (double rate : { 44100.0, 96000.0 })
            for (int bs : { 1, 37, 512, 1000 })
            {
                SynthEngine e;
                e.params.wave = 1; e.params.chorusMix = 1; e.params.delayMix = 1; e.params.delayFeedback = 0.9f;
                e.params.delayTime = 0.02f; e.params.reverbMix = 1; e.params.reverbSize = 1; e.params.gain = 1;
                e.prepare (rate);
                juce::AudioBuffer<float> b (2, bs);
                juce::MidiBuffer ev;
                for (int n : { 36, 48, 55, 60, 64, 67, 72 }) ev.addEvent (M::noteOn (1, n, 1.0f), 0);
                bool ok = true;
                for (int i = 0; i < (int) (2.0 * rate / bs); ++i)
                {
                    e.params.delayTime = (i / 50) % 2 ? 1.5f : 0.02f; // swing the delay time too
                    e.render (b, 0, bs, ev);
                    ev.clear();
                    for (int s = 0; s < bs; ++s) ok &= std::isfinite (b.getSample (0, s)) && std::abs (b.getSample (1, s)) <= 1.0f;
                }
                bad += ok ? 0 : 1;
            }
        std::printf ("Effects flat out: %d/8 cases finite and bounded\n", 8 - bad);
        CHECK (bad == 0);
    }

    // ADSR timing. Envelope = per-12-sample peak of a 1-voice sine C8 (4186 Hz, one cycle per window), normalized
    // by the full level of a reference note. Segments are block-quantized, so note-off time is taken from the render length.
    // A linear release from level L crosses the 1 % end mark at R * (1 - 0.01 / L), not at R.
    {
        auto envOf = [] (SynthEngine& e, double onFor, double offFor, double& tOff)
        {
            auto x = run (e, onFor, { M::noteOn (1, 108, 1.0f) });
            tOff = (double) x.size() / sr;
            const auto y = run (e, offFor, { M::noteOff (1, 108) });
            x.insert (x.end(), y.begin(), y.end());
            std::vector<float> env;
            for (size_t i = 0; i + 12 <= x.size(); i += 12)
                env.push_back (std::abs (*std::max_element (x.begin() + (long) i, x.begin() + (long) i + 12,
                                                            [] (float a, float b) { return std::abs (a) < std::abs (b); })));
            return env;
        };
        auto at = [] (const std::vector<float>& env, double t) { return env[std::min (env.size() - 1, (size_t) (t * sr / 12))]; };
        auto firstTime = [] (const std::vector<float>& env, double from, auto pred)
        {
            for (size_t i = (size_t) (from * sr / 12); i < env.size(); ++i) if (pred (env[i])) return (i + 0.5) * 12 / sr;
            return -1.0;
        };
        auto engine = [] (float a, float d, float s, float r)
        {
            auto e = fresh (0);
            e->params.cutoff = 20000.0f;
            e->params.attack = a; e->params.decay = d; e->params.sustain = s; e->params.release = r;
            return e;
        };
        double tOff = 0;
        // A: attack 0.1, decay 0.2 to 0.5, release 0.3
        auto ea = engine (0.1f, 0.2f, 0.5f, 0.3f);
        auto envA = envOf (*ea, 0.6, 0.5, tOff);
        const float full = *std::max_element (envA.begin(), envA.end());
        for (auto& v : envA) v /= full;
        const double tHalf = firstTime (envA, 0.0, [] (float v) { return v >= 0.5f; });
        const double tPeak = firstTime (envA, 0.0, [] (float v) { return v >= 0.995f; });
        const double tEndA = firstTime (envA, tOff, [] (float v) { return v < 0.01f; }) - tOff;
        std::printf ("ADSR A: half %.4f s (0.05), peak %.4f s (0.1), mid-decay %.3f (0.75), sustain %.3f (0.5), mid-release %.3f (0.25), release %.4f s (0.294)\n",
                     tHalf, tPeak, at (envA, 0.2), at (envA, 0.45), at (envA, tOff + 0.15), tEndA);
        CHECK (std::abs (tHalf - 0.05) < 0.002 && std::abs (tPeak - 0.1) < 0.002);
        CHECK (std::abs (at (envA, 0.2) - 0.75f) < 0.02f && std::abs (at (envA, 0.45) - 0.5f) < 0.02f);
        CHECK (std::abs (at (envA, tOff + 0.15) - 0.25f) < 0.02f && std::abs (tEndA - 0.3 * (1 - 0.01 / 0.5)) < 0.003);

        // B: released mid-attack (level ~0.5, above sustain 0.2): release must still take 0.2 s
        auto eb = engine (1.0f, 0.2f, 0.2f, 0.2f);
        auto envB = envOf (*eb, 0.5, 0.6, tOff);
        for (auto& v : envB) v /= full;
        const double tEndB = firstTime (envB, tOff, [] (float v) { return v < 0.01f; }) - tOff;
        std::printf ("ADSR B (release from %.2f, sustain 0.2): release %.4f s (want %.4f)\n", at (envB, tOff - 0.001), tEndB, 0.2 * (1 - 0.01 / at (envB, tOff - 0.001)));
        CHECK (std::abs (tEndB - 0.2 * (1 - 0.01 / at (envB, tOff - 0.001))) < 0.003);

        // C: sustain 0 ("pluck"), released mid-decay (~0.8): must fade over 0.3 s, not cut
        auto ec = engine (0.005f, 1.0f, 0.0f, 0.3f);
        auto envC = envOf (*ec, 0.2, 0.6, tOff);
        for (auto& v : envC) v /= full;
        const float startC = at (envC, tOff - 0.001);
        const double tEndC = firstTime (envC, tOff, [] (float v) { return v < 0.01f; }) - tOff;
        std::printf ("ADSR C (sustain 0, release from %.2f): mid-release %.3f (want %.3f), release %.4f s (want %.4f)\n",
                     startC, at (envC, tOff + 0.15), startC / 2, tEndC, 0.3 * (1 - 0.01 / startC));
        CHECK (std::abs (tEndC - 0.3 * (1 - 0.01 / startC)) < 0.003 && std::abs (at (envC, tOff + 0.15) - startC / 2) < 0.03f);
    }

    // Fast knob moves must not click: held sine A4 at sustain, slam one knob, look at the next 50 ms.
    // A clean sine of any amplitude A has max sample-to-sample step 2*A*sin(pi*f/sr); a click is a step the
    // amplitude doesn't explain. So the pass/fail metric is (worst step / peak) against that ideal. The raw
    // "worst step vs steady slope" is printed too: it also rises when a resonant filter rings louder for a moment.
    {
        auto knobClick = [] (const char* name, auto setup, auto slam)
        {
            auto e = fresh (0);
            setup (*e);
            e->prepare (sr);
            juce::AudioBuffer<float> b (2, block);
            juce::MidiBuffer ev;
            ev.addEvent (M::noteOn (1, 69, 1.0f), 0);
            float prev = 0, before = 0, during = 0, after = 0, duringPeak = 0;
            const int change = (int) (0.5 * sr / block), settle = change + (int) (0.3 * sr / block), end = settle + (int) (0.1 * sr / block);
            for (int i = 0; i < end; ++i)
            {
                if (i == change) slam (*e);
                e->render (b, 0, block, ev);
                ev.clear();
                for (int s = 0; s < block; ++s)
                {
                    const float dlt = std::abs (b.getSample (0, s) - prev);
                    prev = b.getSample (0, s);
                    if (i >= change - (int) (0.1 * sr / block) && i < change) before = std::max (before, dlt);
                    else if (i >= change && i < change + (int) (0.05 * sr / block) + 1)
                    {
                        during = std::max (during, dlt);
                        duringPeak = std::max (duringPeak, std::abs (prev));
                    }
                    else if (i >= settle) after = std::max (after, dlt);
                }
            }
            const float vsSteady = during / std::max (before, after);
            const float vsIdeal = (during / duringPeak) / (2.0f * std::sin (juce::MathConstants<float>::pi * 440.0f / (float) sr));
            std::printf ("  knob %-10s step/peak %.2fx a clean sine's (raw worst step %.2fx the steady slope)\n", name, vsIdeal, vsSteady);
            return vsIdeal;
        };
        std::printf ("Fast knob moves:\n");
        int clicks = 0;
        clicks += knobClick ("Volume",    [] (SynthEngine&) {}, [] (SynthEngine& e) { e.params.gain = 0.1f; }) > 1.05f;
        clicks += knobClick ("Volume up", [] (SynthEngine& e) { e.params.gain = 0.1f; }, [] (SynthEngine& e) { e.params.gain = 1.0f; }) > 1.05f;
        clicks += knobClick ("Sustain",   [] (SynthEngine& e) { e.params.sustain = 0.2f; }, [] (SynthEngine& e) { e.params.sustain = 1.0f; }) > 1.05f;
        clicks += knobClick ("Cutoff",    [] (SynthEngine& e) { e.params.cutoff = 200.0f; }, [] (SynthEngine& e) { e.params.cutoff = 20000.0f; }) > 1.05f;
        clicks += knobClick ("Resonance", [] (SynthEngine& e) { e.params.cutoff = 500.0f; }, [] (SynthEngine& e) { e.params.resonance = 10.0f; }) > 1.05f;
        clicks += knobClick ("LFO depth", [] (SynthEngine& e) { e.params.lfoTarget = 2; }, [] (SynthEngine& e) { e.params.lfoDepth = 1.0f; }) > 1.05f;
        clicks += knobClick ("Chorus mix", [] (SynthEngine&) {}, [] (SynthEngine& e) { e.params.chorusMix = 1.0f; }) > 1.05f;
        clicks += knobClick ("Delay mix",  [] (SynthEngine&) {}, [] (SynthEngine& e) { e.params.delayMix = 1.0f; }) > 1.05f;
        clicks += knobClick ("Reverb mix", [] (SynthEngine&) {}, [] (SynthEngine& e) { e.params.reverbMix = 1.0f; }) > 1.05f;
        clicks += knobClick ("Pan",        [] (SynthEngine&) {}, [] (SynthEngine& e) { e.params.pan = 1.0f; }) > 1.05f; // left (measured) fades out
        clicks += knobClick ("Osc 2 mix",  [] (SynthEngine& e) { e.params.osc2Wave = 0; e.params.osc2Tune = -12.0f; }, [] (SynthEngine& e) { e.params.osc2Mix = 1.0f; }) > 1.05f; // to a sine an octave down
        clicks += knobClick ("Pan back",   [] (SynthEngine& e) { e.params.pan = 1.0f; }, [] (SynthEngine& e) { e.params.pan = 0.0f; }) > 1.05f; // left fades in
        clicks += knobClick ("Drive",      [] (SynthEngine&) {}, [] (SynthEngine& e) { e.params.drive = 12.0f; }) > 1.05f; // 0.13 -> 0.50: below the clip knee, a pure level jump
        CHECK (clicks == 0);
        // Negative control: switching sine -> square mid-note is a real discontinuity; the metric must flag it
        const float control = knobClick ("(control)", [] (SynthEngine&) {}, [] (SynthEngine& e) { e.params.wave = 2; });
        CHECK (control > 1.5f);
    }

    // Drive pushes the track into its safety clip. Held sine A4 at sustain: at 0 dB a clean sine (crest sqrt 2),
    // at +36 dB a near-square (crest ~1), much louder, never above 1.
    {
        auto held = [] (float driveDb)
        {
            auto e = fresh (0);
            e->params.gain = 1.0f;
            e->params.drive = driveDb;
            e->prepare (sr);
            juce::AudioBuffer<float> b (2, block);
            juce::MidiBuffer ev;
            ev.addEvent (M::noteOn (1, 69, 1.0f), 0);
            double sum = 0;
            float peak = 0;
            int n = 0;
            for (int i = 0; i < (int) (0.6 * sr / block); ++i)
            {
                e->render (b, 0, block, ev);
                ev.clear();
                if (i < (int) (0.4 * sr / block)) continue; // past attack and decay
                for (int s = 0; s < block; ++s) { const float x = b.getSample (0, s); sum += x * x; peak = std::max (peak, std::abs (x)); ++n; }
            }
            return std::pair { peak, (float) std::sqrt (sum / n) };
        };
        const auto [p0, r0] = held (0.0f);
        const auto [p36, r36] = held (36.0f);
        std::printf ("Drive: 0 dB peak %.3f crest %.3f | +36 dB peak %.3f crest %.3f, %+.1f dB louder\n",
                     p0, p0 / r0, p36, p36 / r36, juce::Decibels::gainToDecibels (r36 / r0));
        CHECK (p0 < 0.8f && std::abs (p0 / r0 - std::sqrt (2.0f)) < 0.01f);
        CHECK (p36 <= 1.0f && p36 / r36 < 1.1f && r36 / r0 > 3.0f);
    }

    // Voice stealing must not click: 1-voice engine, held sine, a second note steals the voice.
    // Measure the largest sample-to-sample jump in the steal block across 20 waveform phases,
    // against the steady slope of the sine before the steal.
    {
        float worstJump = 0, steadySlope = 0;
        for (int k = 0; k < 20; ++k)
        {
            SynthEngine one (1);
            one.params.wave = 0;
            one.params.cutoff = 20000.0f;
            one.prepare (sr);
            juce::AudioBuffer<float> b (2, block);
            juce::MidiBuffer ev;
            ev.addEvent (M::noteOn (1, 60, 1.0f), 0);
            float prev = 0;
            for (int i = 0; i < 40 + k; ++i) // ~0.2 s: past attack/decay, at sustain
            {
                one.render (b, 0, block, ev);
                ev.clear();
                for (int s = 0; s < block; ++s) { steadySlope = std::max (steadySlope, std::abs (b.getSample (0, s) - prev)); prev = b.getSample (0, s); }
            }
            ev.addEvent (M::noteOn (1, 72, 1.0f), 37 + k * 9);
            for (int i = 0; i < 2; ++i) // the steal block and the next one
            {
                one.render (b, 0, block, ev);
                ev.clear();
                for (int s = 0; s < block; ++s) { worstJump = std::max (worstJump, std::abs (b.getSample (0, s) - prev)); prev = b.getSample (0, s); }
            }
        }
        std::printf ("Voice steal: worst jump %.4f, steady sine slope %.4f (ratio %.1f)\n", worstJump, steadySlope, worstJump / steadySlope);
        CHECK (worstJump < 2.0f * steadySlope * 1.05f); // the new note is an octave up, so its own slope is 2x; before the fix: 20x
    }

    // ---- Recording ----
    juce::MidiMessageSequence takeSeq;
    takeSeq.addEvent (M::noteOn (1, 60, 0.8f).withTimeStamp (0.5));
    takeSeq.addEvent (M::noteOff (1, 60).withTimeStamp (1.0));
    takeSeq.addEvent (M::noteOn (1, 64, 0.8f).withTimeStamp (1.25));
    takeSeq.addEvent (M::noteOff (1, 64).withTimeStamp (1.5));
    takeSeq.updateMatchedPairs();

    // Playback placement: an event at 0.010 s (sample 480) lands in block [256, 512) at offset 224 (+ buffer offset)
    {
        juce::MidiMessageSequence one;
        one.addEvent (M::noteOn (1, 60, 1.0f).withTimeStamp (0.010));
        juce::MidiBuffer b;
        int idx = addEventsInRange (one, 0, 0, 256, sr, b);
        CHECK (idx == 0 && b.getNumEvents() == 0);
        idx = addEventsInRange (one, idx, 256, 256, sr, b, 7);
        CHECK (idx == 1 && b.getNumEvents() == 1 && b.getFirstEventTime() == 224 + 7);
    }

    // MIDI file round trip keeps notes and timing (to 1 ms)
    {
        juce::MemoryOutputStream mos;
        writeMidiFile (takeSeq, mos);
        juce::MemoryInputStream mis (mos.getData(), mos.getDataSize(), false);
        juce::MidiFile file;
        CHECK (file.readFrom (mis));
        file.convertTimestampTicksToSeconds();
        std::vector<std::pair<int, double>> notes;
        for (auto* e : *file.getTrack (0))
            if (e->message.isNoteOnOrOff()) notes.push_back ({ e->message.getNoteNumber(), e->message.getTimeStamp() });
        CHECK (notes.size() == 4);
        const double want[] { 0.5, 1.0, 1.25, 1.5 };
        for (size_t i = 0; i < notes.size() && i < 4; ++i) CHECK (std::abs (notes[i].second - want[i]) < 0.001);
    }

    // Opening a type-1 file: tempo from track 0, channel 10 -> drums from any track, empty tracks skipped, times in seconds
    {
        juce::MidiMessageSequence conductor, bass, kit, empty;
        conductor.addEvent (M::tempoMetaEvent (666667), 0); // 90 BPM
        bass.addEvent (M::textMetaEvent (3, "Bass"), 0);
        bass.addEvent (M::noteOn (2, 40, 0.8f), 960);       // beat 2 = 0.667 s at 90 BPM
        bass.addEvent (M::noteOff (2, 40), 1920);
        kit.addEvent (M::noteOn (10, 36, 1.0f), 0);
        kit.addEvent (M::noteOff (10, 36), 240);
        kit.addEvent (M::noteOn (3, 72, 0.5f), 480);        // a melody note sharing the drum track stays a part
        kit.addEvent (M::noteOff (3, 72), 720);
        empty.addEvent (M::textMetaEvent (3, "Nothing"), 0);
        juce::MidiFile f;
        f.setTicksPerQuarterNote (960);
        for (auto* s : { &conductor, &bass, &kit, &empty }) f.addTrack (*s);
        juce::MemoryOutputStream mos;
        f.writeTo (mos);
        juce::MemoryInputStream mis (mos.getData(), mos.getDataSize(), false);
        MidiParts mp;
        CHECK (readMidiParts (mis, mp));
        CHECK (std::abs (mp.bpm - 90.0) < 0.01);
        CHECK (mp.drums.getNumEvents() == 2 && mp.drums.getEventPointer (0)->message.getNoteNumber() == 36);
        CHECK (mp.parts.size() == 2 && mp.parts[0].name == "Bass" && mp.parts[1].name.isEmpty());
        if (mp.parts.size() == 2)
        {
            CHECK (std::abs (mp.parts[0].seq.getEventPointer (0)->message.getTimeStamp() - 2.0 / 3.0) < 0.001);
            CHECK (mp.parts[0].seq.getIndexOfMatchingKeyUp (0) == 1);
            CHECK (mp.parts[1].seq.getNumEvents() == 2);
        }
        juce::MemoryInputStream junk ("not midi", 8, false);
        CHECK (! readMidiParts (junk, mp));
    }

    // Offline render (WAV export path): sound where notes are, silence before and after the tail
    {
        SynthParams p;
        const auto audio = renderOffline (takeSeq, p, sr);
        auto section = [&] (double a, double b)
        {
            std::vector<float> v (audio.getReadPointer (0) + (int) (a * sr), audio.getReadPointer (0) + (int) (b * sr));
            return v;
        };
        CHECK (audio.getNumSamples() == (int) ((1.5 + p.release + 0.5) * sr));
        CHECK (peak (section (0.0, 0.49)) < 1e-6f);
        CHECK (rms (section (0.6, 0.9)) > 0.01f);
        CHECK (peak (section (2.2, 2.29)) < 1e-4f);

        // WAV file round trip: format and length preserved
        const auto wavFile = juce::File::createTempFile (".wav");
        CHECK (writeWav (audio, sr, wavFile));
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (wavFile.createInputStream().release(), true));
        CHECK (reader != nullptr && reader->sampleRate == sr && reader->numChannels == 2 && reader->bitsPerSample == 24
               && reader->lengthInSamples == audio.getNumSamples());
        reader.reset();
        wavFile.deleteFile();
    }

    // ---- Presets: round trip, validation at the file boundary, factory sounds ----
    {
        auto values = [] (SynthParams& p) { std::vector<double> v; p.forEach ([&] (const char*, auto& x, auto, auto) { v.push_back ((double) x.load()); }); return v; };
        SynthParams a;
        a.wave = 5; a.filterType = 2; a.lfoTarget = 3; a.attack = 0.7f; a.decay = 1.3f; a.sustain = 0.25f; a.release = 2.0f;
        a.cutoff = 1234.5f; a.resonance = 6.5f; a.lfoRate = 3.3f; a.lfoDepth = 0.4f; a.pulseWidth = 0.2f; a.gain = 0.9f;
        SynthParams b;
        juce::String name;
        CHECK (Presets::fromJson (Presets::toJson (a, "Test"), b, name).isEmpty() && name == "Test");
        CHECK (values (a) == values (b));

        SynthParams c; // out of range clamped, missing keys untouched, unknown keys ignored
        c.decay = 0.9f;
        CHECK (Presets::fromJson (R"({"format":"LocalMIDIStudio.preset","version":1,"name":"x","params":{"cutoff":99999,"wave":9,"sustain":-3,"bogus":1}})", c, name).isEmpty());
        CHECK (c.cutoff == 20000.0f && c.wave == 5 && c.sustain == 0.0f && c.decay == 0.9f);

        SynthParams d; // refused files leave the sound alone
        const auto before = values (d);
        CHECK (Presets::fromJson (R"({"format":"LocalMIDIStudio.preset","version":2,"params":{"cutoff":100}})", d, name).isNotEmpty());
        CHECK (Presets::fromJson ("not json at all {", d, name).isNotEmpty());
        CHECK (Presets::fromJson (R"({"format":"SomethingElse","version":1,"params":{"cutoff":100}})", d, name).isNotEmpty());
        CHECK (Presets::fromJson (R"({"format":"LocalMIDIStudio.preset","version":1})", d, name).isNotEmpty());
        CHECK (values (d) == before);

        int ok = 0; // every factory sound loads and plays: finite, bounded, audible, releases
        for (const auto& f : Presets::factory())
        {
            auto e = fresh();
            juce::String n;
            const bool loaded = Presets::fromJson (Presets::factoryJson (f), e->params, n).isEmpty() && n == f.name;
            const auto x = run (*e, 1.5, { M::noteOn (1, 48, 0.9f), M::noteOn (1, 55, 0.9f), M::noteOn (1, 64, 0.9f) });
            run (*e, 0.005, { M::allNotesOff (1) });
            run (*e, e->params.release + 0.5);
            bool finite = true;
            for (float v : x) finite &= std::isfinite (v);
            ok += (loaded && finite && peak (x) <= 1.0f && rms (x) > 0.005f && e->activeVoices() == 0) ? 1 : 0;
        }
        std::printf ("Presets: round trip, validation ok; %d/%zu factory presets load and play\n", ok, Presets::factory().size());
        CHECK (ok == (int) Presets::factory().size());
    }

    // ---- MIDI Learn map ----
    {
        MidiMap m;
        m.bind (1, 21, "cutoff");
        m.bind (1, 22, "resonance");
        CHECK (m.find (1, 21) == "cutoff" && m.find (2, 21).isEmpty() && m.find (1, 99).isEmpty());
        m.bind (1, 23, "cutoff");                 // re-learning a parameter moves it to the new knob
        CHECK (m.find (1, 21).isEmpty() && m.find (1, 23) == "cutoff");
        m.bind (1, 22, "attack");                 // re-using a knob takes it from the old parameter
        CHECK (m.find (1, 22) == "attack" && m.forParam ("resonance") == nullptr && m.bindings.size() == 2);
        const auto back = MidiMap::fromJson (m.toJson());
        CHECK (back.bindings.size() == 2 && back.find (1, 23) == "cutoff" && back.find (1, 22) == "attack");
        m.forget ("attack");
        CHECK (m.find (1, 22).isEmpty() && m.bindings.size() == 1);
        // hand-edited files: bad entries skipped, wrong format -> empty
        const auto mixed = MidiMap::fromJson (R"({"format":"LocalMIDIStudio.midimap","version":1,"bindings":[{"channel":1,"cc":20,"param":"gain"},{"channel":17,"cc":5,"param":"x"},{"channel":1,"cc":200,"param":"y"},{"channel":2,"cc":7}]})");
        CHECK (mixed.bindings.size() == 1 && mixed.find (1, 20) == "gain");
        CHECK (MidiMap::fromJson ("garbage").bindings.empty() && MidiMap::fromJson (R"({"format":"other","version":1})").bindings.empty());
        std::printf ("MIDI map: bind/rebind/forget/persist/validation ok\n");
    }

    // ---- Sampler: SFZ subset, pitch, velocity layers, one-shot, loops, interpolation quality, errors ----
    {
        CHECK (Sfz::noteNumber ("c4") == 60 && Sfz::noteNumber ("C#4") == 61 && Sfz::noteNumber ("db4") == 61 && Sfz::noteNumber ("a0") == 21
               && Sfz::noteNumber ("c-1") == 0 && Sfz::noteNumber ("bb3") == 58 && Sfz::noteNumber ("b3") == 59 && Sfz::noteNumber ("64") == 64
               && Sfz::noteNumber ("h4") == -1 && Sfz::noteNumber ("") == -1);

        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("lms-sampler-test");
        dir.deleteRecursively();
        dir.getChildFile ("samples").createDirectory();
        auto writeTone = [&] (const char* name, float amp, double seconds, bool noise)
        {
            juce::AudioBuffer<float> b (2, (int) (seconds * 44100));
            juce::Random r (7);
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const float v = amp * (noise ? r.nextFloat() * 2 - 1 : (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * i / 44100.0));
                b.setSample (0, i, v); b.setSample (1, i, v);
            }
            writeWav (b, 44100.0, dir.getChildFile ("samples").getChildFile (name));
        };
        writeTone ("loud.wav", 0.8f, 1.0, false);
        writeTone ("soft layer.wav", 0.2f, 1.0, false); // a space in the path
        writeTone ("drum.wav", 0.8f, 0.2, true);
        writeTone ("loop.wav", 0.5f, 1.0, false);      // 44100 samples = exactly 440 cycles: seamless loop
        const auto sfz = dir.getChildFile ("test.sfz");
        sfz.replaceWithText (R"(// test instrument
<control> default_path=samples/
<group> lokey=c4 hikey=c6 pitch_keycenter=a4   /* inherited
   by the next two regions */
<region> sample=loud.wav lovel=64
<region> sample=soft layer.wav hivel=63
<group>
<region> key=36 sample=drum.wav loop_mode=one_shot
<region> key=d2 sample=loop.wav loop_mode=loop_continuous loop_start=0 loop_end=44099
<region> key=40 sample=missing-release.wav trigger=release
)");
        juce::String err;
        const auto regions = Sfz::parse (sfz.loadFileAsString(), dir, err);
        CHECK (err.isEmpty() && regions.size() == 4);
        if (regions.size() == 4)
        {
            CHECK (regions[0].lokey == 60 && regions[0].hikey == 84 && regions[0].root == 69 && regions[0].lovel == 64);
            CHECK (regions[1].file.getFileName() == "soft layer.wav" && regions[1].hivel == 63);
            CHECK (regions[2].lokey == 36 && regions[2].hikey == 36 && regions[2].root == 36 && regions[2].oneShot);
            CHECK (regions[3].root == 38 && regions[3].loop && regions[3].loopEnd == 44100);
        }
        auto inst = Sfz::load (sfz, err);
        CHECK (inst != nullptr && err.isEmpty());

        auto engineWith = [&] { auto e = fresh(); e->setInstrument (inst); return e; };
        // pitch: A4 sample (44.1 kHz) played 3 semitones up at 48 kHz -> 523.25 Hz
        {
            auto e = engineWith();
            const auto x = run (*e, 1.2, { M::noteOn (1, 72, 1.0f) });
            int crossings = 0;
            for (size_t i = (size_t) (0.1 * sr); i < (size_t) (0.6 * sr); ++i) crossings += (x[i - 1] < 0 && x[i] >= 0) ? 1 : 0; // the 1 s sample lasts 0.84 s up here
            std::printf ("Sampler: A4 sample played as C5 -> %d cycles in 0.5 s (want 261.6 = 523.25 Hz)\n", crossings);
            CHECK (std::abs (crossings - 261.6) <= 1.0);
        }
        // velocity layers: vel 1.0 -> loud layer (0.8), vel 0.4 -> soft layer (0.2), times the vel^2 curve: ratio 25
        {
            auto a = engineWith(), b = engineWith();
            const float ra = rms (run (*a, 0.5, { M::noteOn (1, 69, 1.0f) })), rb = rms (run (*b, 0.5, { M::noteOn (1, 69, 0.4f) }));
            std::printf ("Sampler: velocity layers level ratio %.2f (want 25.0)\n", ra / rb);
            CHECK (std::abs (ra / rb / 25.0f - 1.0f) < 0.05f);
        }
        // one-shot drum ignores an early note-off; a normal region releases
        {
            auto d = engineWith();
            run (*d, 0.01, { M::noteOn (1, 36, 1.0f) });
            const auto tailD = run (*d, 0.15, { M::noteOff (1, 36) });
            auto n = engineWith();
            run (*n, 0.05, { M::noteOn (1, 69, 1.0f) });
            run (*n, 0.5, { M::noteOff (1, 69) }); // release 0.3 s
            CHECK (rms ({ tailD.end() - 2400, tailD.end() }) > 0.01f && n->activeVoices() == 0);
        }
        // loop: held 3 s on a 1 s sample keeps its level, and the loop seam doesn't click
        {
            auto l = engineWith();
            const auto x = run (*l, 3.0, { M::noteOn (1, 38, 1.0f) });
            const float early = rms ({ x.begin() + (long) (0.2 * sr), x.begin() + (long) (0.7 * sr) }),
                        late = rms ({ x.begin() + (long) (2.4 * sr), x.begin() + (long) (2.9 * sr) });
            float worst = 0, pk = 0;
            for (size_t i = (size_t) (0.1 * sr); i < x.size(); ++i) { worst = std::max (worst, std::abs (x[i] - x[i - 1])); pk = std::max (pk, std::abs (x[i])); }
            const float vsIdeal = (worst / pk) / (2.0f * std::sin (juce::MathConstants<float>::pi * 440.0f / (float) sr));
            std::printf ("Sampler: loop level %.3f -> %.3f, worst step %.2fx a clean sine's\n", early, late, vsIdeal);
            CHECK (std::abs (late / early - 1.0f) < 0.01f && vsIdeal < 1.05f);
        }
        // interpolation quality: +5 semitones (resampling ratio 1.226) vs the ideal sine
        {
            auto e = engineWith();
            const auto x = run (*e, 0.6, { M::noteOn (1, 74, 1.0f) });
            // the file rate cancels out (the pitch is musical); the set is normalized so its loudest sample (0.8) hits full scale
            const double f = 440.0 * std::pow (2.0, 5.0 / 12.0), A = 0.8 * 0.3 * 0.6 * static_cast<InstrumentSound*> (inst.get())->gain;
            CHECK (std::abs (static_cast<InstrumentSound*> (inst.get())->gain - 1.0f / 0.8f) < 1e-4f);
            double errSq = 0, sigSq = 0;
            for (size_t i = (size_t) (0.1 * sr); i < (size_t) (0.5 * sr); ++i)
            {
                const double ideal = A * std::sin (juce::MathConstants<double>::twoPi * f * (double) i / sr);
                errSq += (x[i] - ideal) * (x[i] - ideal); sigSq += ideal * ideal;
            }
            const double errDb = 10.0 * std::log10 (errSq / sigSq);
            std::printf ("Sampler: Hermite interpolation error at +5 semitones %.1f dB\n", errDb);
            CHECK (errDb < -60.0);
        }
        // switching instrument mid-note is safe and leaves nothing sounding
        {
            auto e = engineWith();
            run (*e, 0.1, { M::noteOn (1, 69, 1.0f), M::noteOn (1, 38, 1.0f) });
            e->setInstrument (nullptr);
            run (*e, 0.1);
            CHECK (e->activeVoices() == 0);
        }
        // Real libraries' extras: round robin, random takes, amp_veltrack, ampeg_release, pitch_keytrack, choke
        {
            const auto feat = dir.getChildFile ("feat.sfz");
            feat.replaceWithText (R"(<control> default_path=samples/
<region> key=50 seq_length=2 seq_position=1 sample=loud.wav
<region> key=50 seq_length=2 seq_position=2 sample=soft layer.wav
<region> key=52 lorand=0 hirand=0.5 sample=loud.wav
<region> key=52 lorand=0.5 hirand=1 sample=soft layer.wav
<region> key=54 amp_veltrack=0 sample=loud.wav
<region> key=56 sample=loop.wav loop_mode=loop_continuous loop_start=0 loop_end=44099 ampeg_release=0.05
<region> lokey=90 hikey=95 pitch_keycenter=90 pitch_keytrack=0 sample=loud.wav
<region> key=40 sample=loop.wav loop_mode=loop_continuous loop_start=0 loop_end=44099 group=1 off_by=2
<region> key=41 sample=drum.wav loop_mode=one_shot group=2
)");
            juce::String e2;
            auto fi = Sfz::load (feat, e2);
            CHECK (fi != nullptr);
            auto en = fresh();
            en->setInstrument (fi);
            auto hitLevel = [&] (int note, float vel)
            {
                const float v = rms (run (*en, 0.1, { M::noteOn (1, note, vel) }));
                run (*en, 0.005, { M::noteOff (1, note) });
                run (*en, 0.6);
                return v;
            };
            const float r1 = hitLevel (50, 1.0f), r2 = hitLevel (50, 1.0f), r3 = hitLevel (50, 1.0f);
            int loud = 0, soft = 0;
            for (int k = 0; k < 40; ++k) (hitLevel (52, 1.0f) > (r1 + r2) / 2 ? loud : soft)++;
            const float v1 = hitLevel (54, 1.0f), v2 = hitLevel (54, 0.3f);
            std::printf ("Sampler extras: round robin %.3f/%.3f/%.3f, random takes %d loud / %d soft, veltrack 0 ratio %.2f\n",
                         r1, r2, r3, loud, soft, v1 / v2);
            CHECK (r1 > 3 * r2 && r3 > 3 * r2 && loud >= 10 && soft >= 10 && std::abs (v1 / v2 - 1.0f) < 0.02f);

            en->params.release = 0.3f; // ampeg_release=0.05 must win over the knob
            run (*en, 0.2, { M::noteOn (1, 56, 1.0f) });
            const auto relTail = run (*en, 0.1, { M::noteOff (1, 56) });
            const float relPeak = peak ({ relTail.begin() + (long) (0.07 * sr), relTail.end() });
            CHECK (relPeak < 1e-3f);

            const auto kt = run (*en, 0.6, { M::noteOn (1, 95, 1.0f) }); // 5 semitones above the root, keytrack off: still 440 Hz
            run (*en, 0.005, { M::noteOff (1, 95) }); run (*en, 0.6);
            int crossings = 0;
            for (size_t i = (size_t) (0.1 * sr); i < (size_t) (0.6 * sr); ++i) crossings += (kt[i - 1] < 0 && kt[i] >= 0) ? 1 : 0;
            CHECK (std::abs (crossings - 220) <= 1);

            run (*en, 0.2, { M::noteOn (1, 40, 1.0f) });                 // "open hi-hat" ringing
            const auto ch = run (*en, 0.35, { M::noteOn (1, 41, 1.0f) }); // "closed hi-hat" chokes it; its 0.2 s hit ends
            const float after = rms ({ ch.begin() + (long) (0.25 * sr), ch.begin() + (long) (0.33 * sr) });
            std::printf ("Sampler extras: keytrack off %d Hz (440), release override tail %.1e, choked level %.1e\n", crossings * 2, relPeak, after);
            CHECK (after < 1e-3f && en->activeVoices() == 0);
        }
        // Karoryfer-style files (as in Weresax): #include/#define, <master>, set_cc defaults driving _oncc, CC crossfades,
        // amplitude_oncc, built-in *noise, keyswitch default articulation, note_offset
        {
            dir.getChildFile ("maps").createDirectory();
            dir.getChildFile ("maps/condenser.sfz").replaceWithText ("<group> xfout_locc120=0\n<region> sample=$S/loud.wav key=60\n");
            dir.getChildFile ("maps/dynamic.sfz").replaceWithText ("<group> xfin_hicc120=127\n<region> sample=$S/soft layer.wav key=60\n");
            const auto k = dir.getChildFile ("karo.sfz");
            k.replaceWithText (R"(#define $S samples
<control>
set_cc104=20
note_offset=2
<global> ampeg_release=0.001 ampeg_release_oncc104=2 sw_default=24
<master>
<region> sample=*noise lokey=0 hikey=127 amplitude_oncc122=100
#include "maps/dynamic.sfz"
#include "maps/condenser.sfz"
<group> sw_last=25
<region> sample=$S/drum.wav key=70
<group> sw_last=24
<region> sample=$S/loop.wav key=70
)");
            juce::String ek;
            const auto kr = Sfz::parse (k.loadFileAsString(), dir, ek);
            std::printf ("Karoryfer-style: %zu regions, error '%s'\n", kr.size(), ek.toRawUTF8());
            CHECK (ek.isEmpty() && kr.size() == 2);                       // noise (silent) and dynamic (xfin at cc 0) and articulation 25 skipped
            if (kr.size() == 2)
            {
                CHECK (kr[0].file.getFileName() == "loud.wav" && kr[0].lokey == 62 && kr[0].root == 62); // condenser, shifted by note_offset
                CHECK (std::abs (kr[0].release - (0.001f + 2.0f * 20.0f / 127.0f)) < 1e-4f);         // ampeg_release via set_cc104
                CHECK (kr[1].file.getFileName() == "loop.wav" && kr[1].lokey == 72);                   // the default articulation
            }
            dir.getChildFile ("maps/bad.sfz").replaceWithText ("#include \"nowhere.sfz\"\n");
            juce::String eb;
            Sfz::parse ("#include \"maps/bad.sfz\"", dir, eb);
            CHECK (eb.contains ("nowhere.sfz"));
        }

        // bad input: missing sample, unreadable numbers, no regions -> clear errors, nothing loaded
        auto loadText = [&] (const char* text) { sfz.replaceWithText (text); juce::String e; auto p = Sfz::load (sfz, e); return std::make_pair (p == nullptr, e); };
        const auto missing = loadText ("<region> sample=nope.wav");
        const auto garbage = loadText ("<region> sample=samples/loud.wav lovel=abc");
        const auto empty = loadText ("// nothing here");
        std::printf ("Sampler errors: '%s' | '%s' | '%s'\n", missing.second.toRawUTF8(), garbage.second.toRawUTF8(), empty.second.toRawUTF8());
        CHECK (missing.first && garbage.first && empty.first && missing.second.isNotEmpty() && garbage.second.isNotEmpty() && empty.second.isNotEmpty());
        dir.deleteRecursively();
    }

    // ---- Drum pad names: from the kit's sample names, else General MIDI, else the note name ----
    {
        InstrumentSound kit;
        SampleRegion k; k.file = juce::File::getCurrentWorkingDirectory().getChildFile ("OH/kick_OH_FF_1.wav"); k.lokey = k.hikey = 36;
        SampleRegion h; h.file = juce::File::getCurrentWorkingDirectory().getChildFile ("hihatClosed_OH_P_3.wav"); h.lokey = h.hikey = 42;
        SampleRegion p; p.file = juce::File::getCurrentWorkingDirectory().getChildFile ("C4v8.wav"); p.lokey = 40; p.hikey = 50; // keyed range: not a drum
        kit.regions = { k, h, p };
        std::printf ("Pad names: '%s' '%s' '%s' '%s' '%s'\n", Sfz::drumName (36, &kit).toRawUTF8(), Sfz::drumName (42, &kit).toRawUTF8(),
                     Sfz::drumName (45, &kit).toRawUTF8(), Sfz::drumName (38, nullptr).toRawUTF8(), Sfz::drumName (100, nullptr).toRawUTF8());
        CHECK (Sfz::drumName (36, &kit) == "kick" && Sfz::drumName (42, &kit) == "hihat Closed" && Sfz::drumName (45, &kit) == "Low Tom"
               && Sfz::drumName (38, nullptr) == "Snare" && Sfz::drumName (35, nullptr) == "Acoustic Bass Drum" && Sfz::drumName (81, nullptr) == "Open Triangle"
               && Sfz::drumName (100, nullptr) == "E6"); // same octave naming as the on-screen keyboard (middle C = C3)
    }

    // ---- Instrument library: catalog sanity, install from a ZIP (offline, file URL), zip-slip refused, cancel ----
    {
        std::set<std::string> ids;
        for (auto& it : Library::catalog())
        {
            CHECK (juce::String (it.url).startsWith ("https://github.com/sfzinstruments/") && juce::String (it.url).endsWith ("/archive/HEAD.zip"));
            CHECK (juce::String (it.licence) == "CC0" && it.approxMb > 0 && ids.insert (it.id).second);
        }
        const auto root = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("lms-library-test");
        root.deleteRecursively();
        root.createDirectory();
        const auto src = root.getChildFile ("src");
        src.getChildFile ("Programs").createDirectory();
        src.getChildFile ("Programs/test.sfz").replaceWithText ("<region> sample=../Samples/t.wav\n");
        juce::AudioBuffer<float> tone (2, 4410);
        for (int i = 0; i < tone.getNumSamples(); ++i) tone.setSample (0, i, 0.5f * std::sin (i * 0.0627f)), tone.setSample (1, i, tone.getSample (0, i));
        src.getChildFile ("Samples").createDirectory();
        writeWav (tone, 44100.0, src.getChildFile ("Samples/t.wav"));
        auto makeZip = [&] (const juce::File& zip, std::vector<std::pair<juce::File, juce::String>> entries)
        {
            juce::ZipFile::Builder b;
            for (auto& [f, path] : entries) b.addFile (f, 6, path);
            juce::FileOutputStream out (zip);
            return b.writeToStream (out, nullptr);
        };
        const auto good = root.getChildFile ("good.zip");
        CHECK (makeZip (good, { { src.getChildFile ("Programs/test.sfz"), "repo-master/Programs/test.sfz" },
                                { src.getChildFile ("Samples/t.wav"), "repo-master/Samples/t.wav" } }));
        const auto lib = root.getChildFile ("lib");
        std::atomic<bool> noCancel { false };
        juce::int64 seen = 0;
        const auto err = Library::install (juce::URL (good).toString (false), "test", lib, [&] (juce::int64 n) { seen = n; }, noCancel);
        const auto found = Library::installed (lib);
        juce::String le;
        const bool loads = found.size() == 1 && Sfz::load (found[0], le) != nullptr;
        std::printf ("Library: install '%s', %lld bytes reported, %d .sfz found, loads %d, zip removed %d\n",
                     err.toRawUTF8(), (long long) seen, found.size(), (int) loads, (int) ! lib.getChildFile ("test.zip").exists());
        CHECK (err.isEmpty() && seen == good.getSize() && loads && ! lib.getChildFile ("test.zip").exists());

        const auto evil = root.getChildFile ("evil.zip"); // an entry pointing outside the target folder
        CHECK (makeZip (evil, { { src.getChildFile ("Programs/test.sfz"), "../escaped.sfz" } }));
        const auto evilErr = Library::install (juce::URL (evil).toString (false), "evil", lib, [] (juce::int64) {}, noCancel);
        std::printf ("Library: malicious entry -> '%s'\n", evilErr.toRawUTF8());
        CHECK (evilErr.isNotEmpty() && ! lib.getChildFile ("escaped.sfz").exists() && ! root.getChildFile ("escaped.sfz").exists());

        std::atomic<bool> cancel { true };
        CHECK (Library::install (juce::URL (good).toString (false), "c", lib, [] (juce::int64) {}, cancel) == "cancelled"
               && ! lib.getChildFile ("c.zip").exists());
        root.deleteRecursively();
    }

    // ---- Split: the program it runs (progress, errors, cancel) and what it reads back; no models needed ----
    {
        Separate::Job job;
        double part = 0; juce::String what;
        auto note = [&] (double p, const juce::String& w) { part = p; what = w; };
        const auto ok = Separate::run (job, { "cmd", "/c", "echo @ 0.25 half way&echo a warning" }, note);
        CHECK (ok.isEmpty() && part == 0.25 && what == "half way");
        CHECK (Separate::run (job, { "cmd", "/c", "echo something&echo the reason&exit 3" }, note) == "the reason"); // the last line, only if it failed
        CHECK (Separate::run (job, { "no-such-program-here" }, note).startsWith ("cannot start"));
        std::thread user ([&] { juce::Thread::sleep (300); job.cancel(); });
        const auto t0 = juce::Time::getMillisecondCounter();
        const auto stopped = Separate::run (job, { "ping", "-n", "20", "127.0.0.1" }, note); // 19 s if nobody stops it
        const auto ms = (int) (juce::Time::getMillisecondCounter() - t0);
        user.join();
        std::printf ("Split: cancelled after %d ms\n", ms);
        CHECK (stopped == "cancelled" && ms < 5000 && Separate::run (job, { "cmd", "/c", "echo" }, note) == "cancelled"); // and nothing starts after

        const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("lms-split-test");
        dir.deleteRecursively();
        dir.createDirectory();
        CHECK (Separate::read (dir).empty()); // not finished
        dir.getChildFile ("elements.json").replaceWithText (R"({"elements":[{"name":"Crash","file":"crash.wav","found":true,"db":-20.5,"peaks":[0,1,7]},{"name":"Ride","file":"ride.wav","found":false,"db":-80,"peaks":[]}]})");
        const auto all = Separate::read (dir);
        CHECK (all.size() == 2 && all[0].found && all[0].name == "Crash" && all[0].file == dir.getChildFile ("Audio/crash.wav") && all[0].db == -20.5f
               && all[0].peaks == std::vector<float> ({ 0.0f, 1.0f, 1.0f }) && ! all[1].found);
        for (auto* name : { "older", "newer", "unfinished" }) dir.getChildFile (name).createDirectory();
        for (auto* name : { "older", "newer" }) dir.getChildFile (name).getChildFile ("elements.json").replaceWithText ("{}");
        dir.getChildFile ("older/elements.json").setLastModificationTime (juce::Time::getCurrentTime() - juce::RelativeTime::days (1));
        CHECK (Separate::done (dir) == juce::Array<juce::File> ({ dir.getChildFile ("newer"), dir.getChildFile ("older") }) && Separate::done (dir.getChildFile ("none")).isEmpty());
        dir.deleteRecursively();

        SongFile::Loaded l; // the song separa.py writes: names and whole files, nothing else
        CHECK (SongFile::parse (R"({"format":"LocalMIDIStudio.song","version":1,"metronome":false,"tracks":[{"name":"Bass","audio":"bass.wav"},{"name":"Kick","audio":"kick.wav"}]})", l).isEmpty()
               && l.tracks.size() == 2 && l.tracks[1]->name == "Kick" && l.tracks[1]->audio == "kick.wav" && l.tracks[1]->regions.size() == 1 && l.tracks[1]->regions[0][2] == -1.0);
        CHECK (Song::maxTracks >= 11); // room for every element
    }

    // ---- Song: tracks, mute/solo, live input routing, count-in + metronome, timing of recorded notes, stop, mixdown ----
    {
        auto song = std::make_unique<Song>();
        song->count = 2;
        song->prepare (sr, block);
        song->metronome = false;
        auto& t0 = *song->tracks[0];
        auto& t1 = *song->tracks[1];
        t0.engine.params.wave = 0; t1.engine.params.wave = 1;
        t0.clip.addEvent (M::noteOn (1, 69, 1.0f).withTimeStamp (0.5)); t0.clip.addEvent (M::noteOff (1, 69).withTimeStamp (0.6));
        t1.clip.addEvent (M::noteOn (1, 57, 1.0f).withTimeStamp (1.0)); t1.clip.addEvent (M::noteOff (1, 57).withTimeStamp (1.1));
        t0.clip.updateMatchedPairs(); t1.clip.updateMatchedPairs();
        t0.engine.params.release = t1.engine.params.release = 0.05f;
        auto play = [&] (double seconds, juce::MidiBuffer live = {})
        {
            std::vector<float> x;
            juce::AudioBuffer<float> b (2, block);
            for (int done = 0; done < seconds * sr; done += block)
            {
                song->render (b, 0, block, live, 100.0 + done / sr);
                live.clear();
                x.insert (x.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
            }
            return x;
        };
        auto win = [&] (const std::vector<float>& x, double a, double b2) { return rms ({ x.begin() + (long) (a * sr), x.begin() + (long) (b2 * sr) }); };
        song->startPos = 0; song->run = true;
        const auto both = play (1.5);
        song->run = false; play (0.3);
        std::printf ("Song: quiet %.4f, track 0 at 0.5 s %.3f, track 1 at 1.0 s %.3f\n", win (both, 0.1, 0.45), win (both, 0.52, 0.58), win (both, 1.02, 1.08));
        CHECK (win (both, 0.1, 0.45) < 1e-4f && win (both, 0.52, 0.58) > 0.01f && win (both, 1.02, 1.08) > 0.01f);

        t1.mute = true; song->run = true;
        const auto muted = play (1.5);
        song->run = false; play (0.3); t1.mute = false;
        t1.solo = true; song->run = true;
        const auto solo = play (1.5);
        song->run = false; play (0.3); t1.solo = false;
        CHECK (win (muted, 0.52, 0.58) > 0.01f && win (muted, 1.02, 1.08) < 1e-4f && win (solo, 0.52, 0.58) < 1e-4f && win (solo, 1.02, 1.08) > 0.01f);

        // Resuming mid-song (an edit while playing): notes already passed must not all fire at once.
        const auto keep = t0.clip;
        t0.clip.clear(); // a note held across the resume point: the old code fired it at once
        t0.clip.addEvent (M::noteOn (1, 69, 1.0f).withTimeStamp (0.5)); t0.clip.addEvent (M::noteOff (1, 69).withTimeStamp (1.2));
        t0.clip.updateMatchedPairs();
        song->startPos = (juce::int64) (0.8 * sr); song->run = true;
        const auto resumed = play (0.5);
        song->run = false; play (0.3);
        t0.clip = keep;
        std::printf ("Song resume at 0.8 s: start %.4f (want silence), track 1 at +0.2 s %.3f\n", win (resumed, 0.0, 0.15), win (resumed, 0.22, 0.28));
        CHECK (win (resumed, 0.0, 0.15) < 1e-4f && win (resumed, 0.22, 0.28) > 0.01f);

        { // << / >> and where Play starts: 120 BPM, bars of 2 s
            song->bpm = 120.0;
            const double fwd[] { song->stepBar (0.0, 1), song->stepBar (3.9, 1), song->stepBar (3.995, 1), song->stepBar (4.0, 1) };
            const double back[] { song->stepBar (5.0, -1), song->stepBar (4.3, -1), song->stepBar (4.0, -1), song->stepBar (0.1, -1) };
            const double from[] { song->startPoint (3.3, 7.0), song->startPoint (-1.0, 7.0), song->startPoint (9.0, 7.0), song->startPoint (8.0, 8.0), song->startPoint (5.0, 0.0) };
            std::printf ("Seek: >> %.1f %.1f %.1f %.1f (want 2 4 6 6), << %.1f %.1f %.1f %.1f (want 4 2 2 0), start %.1f %.1f %.1f %.1f %.1f (want 3.3 0 6 6 0)\n",
                         fwd[0], fwd[1], fwd[2], fwd[3], back[0], back[1], back[2], back[3], from[0], from[1], from[2], from[3], from[4]);
            CHECK (fwd[0] == 2.0 && fwd[1] == 4.0 && fwd[2] == 6.0 && fwd[3] == 6.0); // 3.995: Play starts 5 ms early, that is already bar 3
            CHECK (back[0] == 4.0 && back[1] == 2.0 && back[2] == 2.0 && back[3] == 0.0);
            CHECK (from[0] == 3.3 && from[1] == 0.0 && from[2] == 6.0 && from[3] == 6.0 && from[4] == 0.0);
        }

        t0.engine.params.gain = 0.0f; // live notes go to the selected track only
        play (0.1);                   // let the 20 ms Volume smoothing reach 0 first
        juce::MidiBuffer live; live.addEvent (M::noteOn (1, 60, 1.0f), 0);
        song->selected = 0; const float toSilent = rms (play (0.2, live));
        juce::MidiBuffer off; off.addEvent (M::allNotesOff (1), 0); play (0.3, off);
        song->selected = 1; const float toAudible = rms (play (0.2, live));
        play (0.3, off);
        t0.engine.params.gain = 0.6f;
        CHECK (toSilent < 1e-4f && toAudible > 0.01f);

        // count-in: one bar of clicks before bar 1, then the clip starts exactly at the bar line
        song->metronome = true; song->bpm = 120.0; song->selected = 0;
        t0.clip.clear(); t0.clip.addEvent (M::noteOn (1, 69, 1.0f).withTimeStamp (0.0)); t0.clip.addEvent (M::noteOff (1, 69).withTimeStamp (0.2)); t0.clip.updateMatchedPairs();
        song->startPos = -(juce::int64) std::llround (song->barSeconds() * sr); song->run = true;
        juce::AudioBuffer<float> b (2, block);
        song->render (b, 0, block, {}, 200.0);
        const float firstClick = b.getMagnitude (0, 0, 64);
        const double zero = song->songZeroWall; // event arriving at wall time a lands at song time a - zero
        const auto rest = play (2.2);
        song->run = false; play (0.3);
        // the first block began at -2 s (bar of 4 beats at 120 BPM); the note is at song 0 s = 2 s after the start
        const auto noteStart = (size_t) std::llround ((2.0 - (double) block / sr) * sr); // rest[] starts one block in
        float before = 0; for (size_t i = noteStart - 400; i < noteStart - 10; ++i) before = std::max (before, std::abs (rest[i]));
        std::printf ("Song: count-in click %.3f, zero at wall %.4f (want %.4f), sound before bar 1 %.4f, at bar 1 %.3f\n",
                     firstClick, zero, 200.0 - (-2.0 * sr + block - 1) / sr, before, rms ({ rest.begin() + (long) noteStart + 200, rest.begin() + (long) noteStart + 2400 }));
        CHECK (firstClick > 0.1f && std::abs (zero - (200.0 - (-2.0 * sr + block - 1) / sr)) < 1e-9);
        CHECK (rms ({ rest.begin() + (long) noteStart + 200, rest.begin() + (long) noteStart + 2400 }) > 0.01f);

        // timing identity: a note arriving at wall time a, placed by MidiQueue in the block that starts at song sample p0,
        // sits at song sample p0 + (n-1) - (now-a)*rate; recording it as a - songZeroWall gives exactly that position
        {
            const double now = 300.0, a = now - 0.004; const juce::int64 p0 = 96000;
            const double zeroW = now - (double) (p0 + block - 1) / sr;
            const double heard = (double) (p0 + block - 1 - std::llround ((now - a) * sr)) / sr, recorded = a - zeroW;
            CHECK (std::abs (heard - recorded) < 0.5 / sr);
        }

        // stop releases everything; a track being recorded does not play its old clip
        song->metronome = false;
        song->recordTrack = 0; song->startPos = 0; song->run = true;
        const auto recording = play (0.3);
        song->run = false; song->recordTrack = -1; play (0.3);
        CHECK (peak (recording) < 1e-4f && song->activeVoices() == 0);

        // mixdown = the audible tracks rendered offline and summed
        t1.mute = true;
        const auto mixMuted = song->mixdown (sr);
        t1.mute = false;
        const auto mixAll = song->mixdown (sr);
        std::printf ("Song mixdown: %.2f s (all) vs %.2f s (track 1 muted)\n", mixAll.getNumSamples() / sr, mixMuted.getNumSamples() / sr);
        CHECK (mixAll.getNumSamples() > mixMuted.getNumSamples() && mixAll.getMagnitude (0, mixAll.getNumSamples()) <= 1.0f);

        // Pad router: a pad (channel 10, note 36) plays kit sound 35 on the drum track; keys and CCs stay on the keys track
        PadRouter router;
        router.set (10, 36, 35);
        juce::MidiBuffer in, keysOut, padsOut;
        in.addEvent (M::noteOn (10, 36, 0.9f), 3); in.addEvent (M::noteOn (1, 60, 0.9f), 5);
        in.addEvent (M::controllerEvent (1, 1, 64), 7); in.addEvent (M::noteOff (10, 36), 9);
        router.split (in, keysOut, padsOut);
        std::vector<std::pair<int, int>> pd, kd; // (note or -cc, position)
        for (const auto m : padsOut) pd.push_back ({ m.getMessage().getNoteNumber(), m.samplePosition });
        for (const auto m : keysOut) kd.push_back ({ m.getMessage().isController() ? -m.getMessage().getControllerNumber() : m.getMessage().getNoteNumber(), m.samplePosition });
        CHECK ((pd == std::vector<std::pair<int, int>> { { 35, 3 }, { 35, 9 } }) && (kd == std::vector<std::pair<int, int>> { { 60, 5 }, { -1, 7 } }));
        CHECK (router.soundFor (1, 36) == -1); // same note on another channel is not a pad

        // pads reach their track while another track is selected
        song->selected = 0; t0.engine.params.gain = 0.0f; t1.engine.params.gain = 0.6f;
        play (0.1);
        juce::MidiBuffer padHit; padHit.addEvent (M::noteOn (10, 60, 1.0f), 0);
        std::vector<float> px;
        juce::AudioBuffer<float> pb (2, block);
        for (int k = 0; k < 20; ++k) { song->render (pb, 0, block, {}, 400.0, 1, k == 0 ? &padHit : nullptr); px.insert (px.end(), pb.getReadPointer (0), pb.getReadPointer (0) + block); }
        CHECK (rms (px) > 0.01f);
    }

    // ---- Song file: round trip, and bad files are refused as a whole ----
    {
        auto a = std::make_unique<Song>();
        a->count = 3; a->bpm = 97.0; a->metronome = false; a->selected = 2; a->master = 0.25f;
        a->tracks[2]->engine.params.pan = -0.5f;
        a->tracks[0]->engine.params.cutoff = 1234.0f; a->tracks[1]->engine.params.wave = 3; a->tracks[2]->engine.params.reverbMix = 0.4f;
        a->tracks[1]->mute = true; a->tracks[2]->solo = true;
        a->tracks[0]->clip.addEvent (M::noteOn (1, 60, 0.7f).withTimeStamp (0.25));
        a->tracks[0]->clip.addEvent (M::noteOff (1, 60).withTimeStamp (0.75));
        a->tracks[0]->clip.addEvent (M::pitchWheel (1, 9000).withTimeStamp (0.5));
        a->tracks[1]->clip.addEvent (M::controllerEvent (10, 64, 127).withTimeStamp (1.0));
        a->tracks[1]->clip.addEvent (M::channelPressureChange (1, 33).withTimeStamp (1.1));
        std::array<juce::File, Song::maxTracks> inst;
        inst[1] = juce::File::getCurrentWorkingDirectory().getChildFile ("kit.sfz"); // not loaded: saved as empty
        const auto json = SongFile::toJson (*a, inst);
        SongFile::Loaded b;
        const auto err = SongFile::parse (json, b);
        auto sameClip = [] (const juce::MidiMessageSequence& x, const juce::MidiMessageSequence& y)
        {
            if (x.getNumEvents() != y.getNumEvents()) return false;
            for (int i = 0; i < x.getNumEvents(); ++i)
            {
                const auto& p = x.getEventPointer (i)->message; const auto& q = y.getEventPointer (i)->message;
                if (std::abs (p.getTimeStamp() - q.getTimeStamp()) > 1e-9 || p.getRawDataSize() != q.getRawDataSize()
                    || std::memcmp (p.getRawData(), q.getRawData(), (size_t) p.getRawDataSize()) != 0) return false;
            }
            return true;
        };
        a->tracks[1]->name = "Kick";
        SongFile::Loaded named, unnamed; // the names are saved with the song, not with the default setup
        CHECK (SongFile::parse (SongFile::toJson (*a, inst), named).isEmpty() && named.tracks[1]->name == "Kick" && named.tracks[0]->name.isEmpty()
               && SongFile::parse (SongFile::toJson (*a, inst, false), unnamed).isEmpty() && unnamed.tracks[1]->name.isEmpty());
        CHECK (err.isEmpty() && b.tracks.size() == 3 && b.bpm == 97.0 && ! b.metronome && b.selected == 2 && b.master == 0.25f);
        if (b.tracks.size() == 3)
        {
            CHECK (b.tracks[2]->params.pan == -0.5f && b.tracks[0]->params.pan == 0.0f);
            CHECK (b.tracks[0]->params.cutoff == 1234.0f && b.tracks[1]->params.wave == 3 && std::abs (b.tracks[2]->params.reverbMix - 0.4f) < 1e-6f);
            CHECK (b.tracks[1]->mute && ! b.tracks[0]->mute && b.tracks[2]->solo && b.tracks[1]->instrument.isEmpty());
            CHECK (sameClip (a->tracks[0]->clip, b.tracks[0]->clip) && sameClip (a->tracks[1]->clip, b.tracks[1]->clip) && b.tracks[2]->clip.getNumEvents() == 0);
        }
        SongFile::Loaded d; // the default setup: same sounds, no notes
        CHECK (SongFile::parse (SongFile::toJson (*a, inst, false), d).isEmpty() && d.tracks.size() == 3
               && d.tracks[0]->clip.getNumEvents() == 0 && d.tracks[1]->clip.getNumEvents() == 0 && d.tracks[0]->params.cutoff == 1234.0f);
        SongFile::Loaded f; // the built-in default New song falls back to
        CHECK (SongFile::parse (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{},{}]})", f).isEmpty() && f.tracks.size() == 2
               && f.master == 1.0f && f.tracks[0]->params.pan == 0.0f); // songs saved before the mixer: full master, centred
        auto refused = [] (const juce::String& text) { SongFile::Loaded l; const auto e = SongFile::parse (text, l); return e.isNotEmpty() ? e : juce::String ("ACCEPTED"); };
        const juce::String bad[] {
            R"({"format":"Other","version":1,"tracks":[{}]})",
            R"({"format":"LocalMIDIStudio.song","version":2,"tracks":[{}]})",
            R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[)" + juce::String::repeatedString ("{},", Song::maxTracks) + "{}]}", // one too many
            R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"events":[[0.5,240,1,2]]}]})",   // sysex status
            R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"events":[[-1,144,60,100]]}]})", // negative time
            R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"events":[[0.5,144,60]]}]})",    // note-on missing a byte
            R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"events":[[0.5,144,200,100]]}]})", // data byte > 127
            "not json {" };
        int refusedCount = 0;
        for (auto& text : bad) { const auto e = refused (text); refusedCount += e != "ACCEPTED" ? 1 : 0; if (e == "ACCEPTED") std::printf ("  accepted bad song: %s\n", text.toRawUTF8()); }
        std::printf ("Song file: round trip ok, %d/%d bad files refused (e.g. '%s')\n", refusedCount, (int) std::size (bad), refused (bad[3]).toRawUTF8());
        CHECK (refusedCount == (int) std::size (bad));
    }

    // Note grid: a cell on and off, a long note removed whole from any of its cells, a bar repeated, the tempo changed.
    {
        const double bar = 2.0, step = bar / Grid::steps; // 120 BPM
        std::vector<Notes::Note> notes;
        CHECK (Grid::toggle (notes, 60, 4, step, false) == 0 && std::abs (notes[0].start - 0.5) < 1e-9 && std::abs (notes[0].end - 0.625) < 1e-9);
        CHECK (Grid::toggle (notes, 60, 4, step, false) == -1 && notes.empty());
        notes.push_back ({ 0.01, 0.49, 60, 90, 1 }); // played by hand: cells 0..3
        CHECK (Grid::covers (notes[0], 60, 3, step, false) && ! Grid::covers (notes[0], 60, 4, step, false) && ! Grid::covers (notes[0], 60, 3, step, true));
        CHECK (Grid::toggle (notes, 60, 2, step, false) == -1 && notes.empty());

        notes = { { -0.0 + 0.0, 0.1, 36, 100, 10 }, { 1.99, 2.1, 38, 100, 10 }, { 4.5, 4.6, 42, 100, 10 }, { 8.0, 8.1, 49, 100, 10 } }; // the second: bar 2, slightly early
        Grid::repeatBar (notes, 0, 4, bar); // bars 2-4 become bar 1; bar 5 is out of the range
        int kicks = 0; for (auto& n : notes) kicks += n.note == 36 ? 1 : 0;
        CHECK (notes.size() == 5 && kicks == 4 && std::any_of (notes.begin(), notes.end(), [] (const Notes::Note& n) { return n.note == 49; }));

        const auto slow = Grid::retimed (Notes::write (notes, {}), 2.0);
        CHECK (Notes::read (slow).size() == notes.size() && std::abs (slow.getEndTime() - 16.2) < 1e-9);
        std::printf ("Note grid: toggle, long notes, repeat a bar, retime ok\n");
    }

    // Piano roll: read -> write keeps every note and the non-note events; back-to-back repeats of one key both sound;
    // quantize snaps starts to the grid and lengths to whole steps.
    {
        juce::MidiMessageSequence clip;
        clip.addEvent (M::noteOn (1, 60, (juce::uint8) 90).withTimeStamp (0.13)); clip.addEvent (M::noteOff (1, 60).withTimeStamp (0.36));
        clip.addEvent (M::noteOn (1, 64, (juce::uint8) 70).withTimeStamp (0.49)); // never released
        clip.addEvent (M::controllerEvent (1, 64, 127).withTimeStamp (0.2));
        clip.addEvent (M::pitchWheel (1, 9000).withTimeStamp (0.3));
        clip.updateMatchedPairs();
        auto notes = Notes::read (clip);
        const auto back = Notes::write (notes, clip);
        int ons = 0, others = 0;
        for (auto* e : back) { ons += e->message.isNoteOn(); others += ! e->message.isNoteOnOrOff(); }
        const auto again = Notes::read (back);
        const bool kept = notes.size() == 2 && again.size() == 2 && ons == 2 && others == 2
                          && again[0].note == 60 && again[0].velocity == 90 && std::abs (again[0].end - 0.36) < 1e-9
                          && std::abs (again[1].end - 0.74) < 1e-9; // unreleased: given 0.25 s

        // Two 1/16 notes of the same key back to back: the first note's off must not cut the second
        const std::vector<Notes::Note> repeat { { 0.0, 0.125, 60, 100, 1 }, { 0.125, 0.25, 60, 100, 1 } };
        const auto rs = Notes::write (repeat, {});
        auto e = fresh (0);
        e->params.release = 0.01f;
        std::vector<float> x;
        juce::AudioBuffer<float> b (1, block);
        int idx = 0;
        for (juce::int64 p = 0; p < (juce::int64) (0.3 * sr); p += block)
        {
            juce::MidiBuffer mb;
            idx = addEventsInRange (rs, idx, p, block, sr, mb);
            e->render (b, 0, block, mb);
            x.insert (x.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
        }
        const float second = rms ({ x.begin() + (long) (0.17 * sr), x.begin() + (long) (0.23 * sr) });

        Notes::quantize (notes, 0.125);
        const bool snapped = std::abs (notes[0].start - 0.125) < 1e-9 && std::abs (notes[0].end - 0.375) < 1e-9  // 0.13..0.36 -> 0.125..0.375
                             && std::abs (notes[1].start - 0.5) < 1e-9 && std::abs (notes[1].end - 0.75) < 1e-9; // 0.49..0.74 -> 0.5..0.75
        std::printf ("Notes: round trip %d, repeated key second note %.3f (want sound), quantize %d\n", kept, second, snapped);
        CHECK (kept && second > 0.01f && snapped);

        // Piano-roll selection: Ctrl+D moves a copy by the bars the notes touch; an edit read back finds the selection again
        const std::vector<Notes::Note> inBar { { 0.5, 1.0, 60, 100, 1 }, { 1.0, 1.9, 62, 100, 1 } }, across { { 1.5, 2.5, 60, 100, 1 } }, toEnd { { 0.0, 2.0, 60, 100, 1 } };
        const double s1 = Notes::barsSpan (inBar, 2.0), s2 = Notes::barsSpan (across, 2.0), s3 = Notes::barsSpan (toEnd, 2.0);
        std::vector<Notes::Note> rolled { { 0.0, 0.5, 60, 100, 1 }, { 0.5, 1.0, 64, 90, 1 }, { 1.0, 1.5, 60, 80, 1 } }; // the same key twice
        auto reread = Notes::read (Notes::write (rolled, {}));
        std::reverse (reread.begin(), reread.end());              // another order
        reread[0].start += 1e-9;                                // a pattern's trip through beats
        const auto found = Notes::find (reread, { rolled[1], rolled[0] }); // 64 and the first 60: reread[1] and reread[2]
        std::printf ("Notes: Ctrl+D moves %.1f / %.1f / %.1f s (want 2 / 4 / 2), selection found again %d%d%d (want 011)\n", s1, s2, s3, found[0], found[1], found[2]);
        CHECK (s1 == 2.0 && s2 == 4.0 && s3 == 2.0 && (found == std::vector<char> { 0, 1, 1 }));
    }

    // ---- Patterns: playlist compiled into clips, notes cut at a pattern's end, PAT edits stored back, song files, PAT loop ----
    {
        auto note = [] (juce::MidiMessageSequence& s, double on, double off, int n)
        { s.addEvent (M::noteOn (1, n, 0.8f).withTimeStamp (on)); s.addEvent (M::noteOff (1, n).withTimeStamp (off)); s.updateMatchedPairs(); };
        auto onsets = [] (const juce::MidiMessageSequence& s) { std::vector<double> v; for (auto* e : s) if (e->message.isNoteOn()) v.push_back (e->message.getTimeStamp()); return v; };
        auto offOf = [] (const juce::MidiMessageSequence& s, int n) { for (auto* e : s) if (e->message.isNoteOff() && e->message.getNoteNumber() == n) return e->message.getTimeStamp(); return -1.0; };
        Patterns::Set set;
        Patterns::Pattern a, b;
        a.name = "A"; a.bars = 1;
        note (a.parts[0], 0.0, 1.0, 60); // beats
        note (a.parts[0], 2.0, 6.0, 64); // lasts past the 1-bar end (4 beats): cut there
        note (a.parts[0], 4.0, 5.0, 67); // starts at the end: not in the pattern
        b.name = "B"; b.bars = 2;
        note (b.parts[0], 1.0, 2.0, 72);
        set.patterns = { a, b };
        set.playlist = { { 0, 0, 0 }, { 0, 0, 2 }, { 1, 1, 2 } }; // A at bars 1 and 3, B at bar 3 on another lane, same track
        bool ok = true;
        for (double bpm : { 120.0, 90.0 }) // beats follow the tempo
        {
            const double beat = 60.0 / bpm;
            const auto on = onsets (Patterns::compile (set, 0, beat));
            const std::vector<double> want { 0, 2 * beat, 8 * beat, 9 * beat, 10 * beat };
            ok &= on.size() == want.size();
            for (size_t i = 0; ok && i < want.size(); ++i) ok &= std::abs (on[i] - want[i]) < 1e-9;
        }
        const auto c120 = Patterns::compile (set, 0, 0.5);
        const double cut = offOf (c120, 64);
        std::printf ("Patterns: %d notes placed at both tempos, a note past the pattern end cut at %.3f s (end 2.000)\n", (int) onsets (c120).size(), cut);
        CHECK (ok && std::abs (cut - 2.0) < 1e-9);
        CHECK (Patterns::compile (set, 1, 0.5).getNumEvents() == 0 && std::abs (Patterns::length (set, 0.5) - 8.0) < 1e-9);

        // PAT: the current pattern from 0; an edit goes back into it, what doesn't fit is dropped
        set.current = 1;
        auto part = Patterns::part (set, 0, 0.5);
        note (part, 3.0, 3.5, 74); // beat 6: inside B (8 beats)
        note (part, 4.5, 5.0, 76); // beat 9: past B's end
        Patterns::store (set, 0, part, 0.5);
        const auto back = onsets (set.patterns[1].parts[0]);
        std::printf ("Patterns: stored back %d notes at beats %.3f %.3f (want 2 at 1 and 6)\n", (int) back.size(), back.empty() ? -1.0 : back[0], back.size() < 2 ? -1.0 : back[1]);
        CHECK (back.size() == 2 && std::abs (back[0] - 1.0) < 1e-9 && std::abs (back[1] - 6.0) < 1e-9);

        // An existing song becomes one pattern holding every note
        auto song = std::make_unique<Song>();
        song->count = 2; song->bpm = 120.0;
        note (song->tracks[0]->clip, 0.1, 0.3, 60);
        note (song->tracks[1]->clip, 4.9, 5.2, 36); // ends in bar 3 (2 s bars)
        Patterns::Pattern whole;
        Patterns::Set ws;
        CHECK (Patterns::fromSong (*song, whole) && whole.bars == 3);
        ws.patterns = { whole };
        ws.playlist = { { 0, 0, 0 } };
        CHECK (sameClip (Patterns::compile (ws, 0, 0.5), song->tracks[0]->clip, 1e-9) && sameClip (Patterns::compile (ws, 1, 0.5), song->tracks[1]->clip, 1e-9));

        // Song file: patterns and playlist round trip, tracks' events = the compiled playlist, bad blocks refused
        song->tracks[0]->clip.clear(); // whatever the clips hold now, the file gets the compiled song
        std::array<juce::File, Song::maxTracks> none;
        const auto json = SongFile::toJson (*song, none, true, {}, &set);
        SongFile::Loaded l, old;
        CHECK (SongFile::parse (json, l).isEmpty() && l.patterns.patterns.size() == 2 && l.patterns.playlist.size() == 3
               && l.patterns.patterns[1].name == "B" && l.patterns.patterns[1].bars == 2 && l.patterns.playlist[2].lane == 1
               && sameClip (l.tracks[0]->clip, Patterns::compile (set, 0, 0.5), 1e-9)
               && sameClip (l.patterns.patterns[0].parts[0], set.patterns[0].parts[0], 1e-9));
        CHECK (SongFile::parse (SongFile::toJson (*song, none), old).isEmpty() && old.patterns.empty()); // songs without patterns stay so
        auto refused = [&] (int block, juce::Array<juce::var> bad, int bars)
        {
            auto v = juce::JSON::parse (json);
            if (block >= 0) v["playlist"].getArray()->set (block, bad);
            if (bars >= 0) v["patterns"].getArray()->getReference (0).getDynamicObject()->setProperty ("bars", bars);
            SongFile::Loaded x;
            return SongFile::parse (juce::JSON::toString (v), x).isNotEmpty();
        };
        CHECK (refused (0, { 5, 0, 0 }, -1) && refused (0, { 0, 8, 0 }, -1) && refused (0, { 0, 0, -1 }, -1) && refused (-1, {}, 0) && ! refused (-1, {}, 1));

        // PAT playback: the transport loops over the pattern (Song::loopLen, nothing recording)
        auto ps = std::make_unique<Song>();
        ps->count = 1; ps->prepare (sr, block); ps->metronome = false;
        ps->tracks[0]->engine.params.wave = 0;
        ps->tracks[0]->engine.params.release = 0.02f;
        note (ps->tracks[0]->clip, 0.0, 0.1, 69);
        auto hits = [&] (juce::int64 loop) // notes heard in 3 s
        {
            ps->loopLen = loop; ps->recordTrack = -1; ps->startPos = 0; ps->run = true;
            juce::AudioBuffer<float> buf (2, block);
            int n = 0;
            bool was = false;
            for (int done = 0; done < 3.0 * sr; done += block)
            {
                ps->render (buf, 0, block, {}, 200.0 + done / sr);
                const bool loud = buf.getMagnitude (0, 0, block) > 0.01f;
                n += loud && ! was;
                was = loud;
            }
            ps->run = false;
            for (int k = 0; k < 20; ++k) ps->render (buf, 0, block, {}, 300.0); // stopped, tails gone
            return n;
        };
        const int looped = hits (std::llround (1.0 * sr)), once = hits (0);
        std::printf ("Patterns: a 1 s loop over 3 s plays the note %d times (no loop: %d)\n", looped, once);
        CHECK (looped == 3 && once == 1);
    }

    // ---- Voice tracks: playback on the song timeline, mic capture, export, song file ----
    {
        auto vs = std::make_unique<Song>();
        vs->count = 2; vs->metronome = false; vs->prepare (sr, block);
        auto& v0 = *vs->tracks[0];
        juce::AudioBuffer<float> voice (1, (int) sr); // 1 s voice: silent, then a 440 Hz tone from 0.5 s
        voice.clear();
        for (int i = (int) (0.5 * sr); i < (int) sr; ++i) voice.setSample (0, i, 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * i / sr));
        v0.audio.add (voice, 0);
        auto play = [&] (double seconds, juce::int64 start, std::function<float (juce::int64)> micAt = {})
        {
            std::vector<float> x, mic ((size_t) block);
            juce::AudioBuffer<float> b (2, block);
            vs->startPos = start; vs->run = true;
            for (int done = 0; done < seconds * sr; done += block)
            {
                if (micAt) for (int k = 0; k < block; ++k) mic[(size_t) k] = micAt (start + done + k); // what the mic hears at that song sample
                vs->render (b, 0, block, {}, 100.0 + done / sr, -1, nullptr, micAt ? mic.data() : nullptr);
                x.insert (x.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
            }
            vs->run = false;
            vs->render (b, 0, block, {}, 0.0); // the audio thread sees the stop
            return x;
        };
        auto win = [&] (const std::vector<float>& x, double a, double b2) { return rms ({ x.begin() + (long) (a * sr), x.begin() + (long) (b2 * sr) }); };
        const auto heard = play (1.2, 0);
        v0.engine.params.gain = 0.3f; v0.engine.prepare (sr); // half the default 0.6, without a smoothing ramp
        const auto half = play (1.2, 0);
        v0.engine.params.gain = 0.6f; v0.engine.prepare (sr);
        v0.mute = true;
        const auto muted = play (1.2, 0);
        v0.mute = false;
        std::printf ("Voice: before 0.5 s %.5f, tone %.4f, Volume 0.3 ratio %.3f (want 0.5), muted %.5f, song length %.2f s\n",
                     win (heard, 0.1, 0.45), win (heard, 0.6, 0.9), win (half, 0.6, 0.9) / win (heard, 0.6, 0.9), win (muted, 0.6, 0.9), vs->length());
        CHECK (win (heard, 0.1, 0.45) < 1e-6f && win (heard, 0.6, 0.9) > 0.1f && std::abs (win (half, 0.6, 0.9) / win (heard, 0.6, 0.9) - 0.5f) < 1e-3f
               && win (muted, 0.6, 0.9) == 0.0f && std::abs (vs->length() - 1.0) < 1e-9);

        // Mic capture: one bar-like count-in of 12000 samples first; each mic sample encodes its song position
        vs->voiceTake.setSize (1, (int) (2 * sr), false, true);
        vs->voiceTake.clear();
        vs->voiceEnd = 0;
        vs->voiceTrack = 0;
        auto code = [] (juce::int64 p) { return (float) (p % 1000) / 1000.0f + 0.0005f; };
        const auto during = play (1.0, -12000, code);
        vs->voiceTrack = -1;
        bool aligned = true;
        for (int p = 0; p < 36000; ++p) aligned &= vs->voiceTake.getSample (0, p) == code (p);
        std::printf ("Voice take: %lld samples written (want %d), aligned to the song sample %d, old voice silent while recording %.5f\n",
                     (long long) vs->voiceEnd.load(), (int) (std::ceil (sr / block) * block) - 12000, aligned, win (during, 0.85, 0.95)); // during = song 0.6..0.7 s
        CHECK (vs->voiceEnd == (juce::int64) (std::ceil (sr / block) * block) - 12000 && aligned && win (during, 0.85, 0.95) < 1e-6f);

        // Export: the mixdown includes the voice, through the track's engine
        const auto mix = vs->mixdown (sr);
        float mixPeak = 0;
        for (int i = (int) (0.6 * sr); i < (int) (0.9 * sr); ++i) mixPeak = std::max (mixPeak, std::abs (mix.getSample (0, i)));
        std::printf ("Voice in the exported mixdown: %.2f s long, tone peak %.3f\n", mix.getNumSamples() / sr, mixPeak);
        CHECK (mix.getNumSamples() >= (int) sr && mixPeak > 0.1f);

        // Song file: the voice is a WAV next to the song; anything that could point elsewhere is refused
        std::array<juce::File, Song::maxTracks> none;
        SongFile::Loaded lv;
        CHECK (SongFile::parse (SongFile::toJson (*vs, none, true, "my song"), lv).isEmpty() && lv.tracks[0]->audio == "my song-track1.wav" && lv.tracks[1]->audio.isEmpty());
        int refusedVoice = 0;
        for (auto bad : { R"(..\\x.wav)", R"(C:/x.wav)", R"(sub/x.wav)", R"(x.exe)" })
        {
            SongFile::Loaded l;
            const auto text = juce::String (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"audio":")") + juce::String (bad).replace ("\\", "\\\\") + "\"}]}";
            refusedVoice += SongFile::parse (text, l).isNotEmpty() ? 1 : 0;
        }
        std::printf ("Voice in song file: round trip ok, %d/4 bad audio names refused\n", refusedVoice);
        CHECK (refusedVoice == 4);

        // Audio regions: moved on the song (the tone that started at 0.5 s starts at 0.75 s), position kept in the song file
        auto& r0 = v0.audio.regions[0];
        r0.start = (juce::int64) (0.25 * sr);
        const auto moved = play (1.4, 0);
        std::printf ("Audio moved to 0.25 s: before 0.75 s %.5f, tone %.4f, song length %.2f s\n", win (moved, 0.3, 0.7), win (moved, 0.85, 1.15), vs->length());
        CHECK (win (moved, 0.3, 0.7) < 1e-6f && win (moved, 0.85, 1.15) > 0.1f && std::abs (vs->length() - 1.25) < 1e-9);
        r0.in = (int) (0.1 * sr); r0.out = (int) (0.9 * sr);
        v0.audio.duplicate (0, (juce::int64) (2.0 * sr));
        SongFile::Loaded la;
        CHECK (SongFile::parse (SongFile::toJson (*vs, none, true, "my song"), la).isEmpty());
        const auto& lt = *la.tracks[0];
        const bool two = lt.regions.size() == 2;
        std::printf ("Audio regions in song file: %d, first start %.3f in %.3f out %.3f lo %.3f hi %.3f s (want 0.250 0.100 0.900 0 1), second start %.3f\n", (int) lt.regions.size(),
                     two ? lt.regions[0][0] : -9, two ? lt.regions[0][1] : -9, two ? lt.regions[0][2] : -9, two ? lt.regions[0][3] : -9, two ? lt.regions[0][4] : -9, two ? lt.regions[1][0] : -9);
        CHECK (two && std::abs (lt.regions[0][0] - 0.25) < 1e-9 && std::abs (lt.regions[0][1] - 0.1) < 1e-9 && std::abs (lt.regions[0][2] - 0.9) < 1e-9
               && lt.regions[0][3] == 0.0 && std::abs (lt.regions[0][4] - 1.0) < 1e-9 && std::abs (lt.regions[1][0] - 2.0) < 1e-9);
        SongFile::Loaded old; // a song from before regions: one region over the whole file
        CHECK (SongFile::parse (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"audio":"a.wav","audioStart":0.5}]})", old).isEmpty()
               && old.tracks[0]->regions.size() == 1 && old.tracks[0]->regions[0][0] == 0.5 && old.tracks[0]->regions[0][2] == -1.0 && old.tracks[0]->regions[0][4] == -1.0);
        int refusedPos = 0;
        for (auto bad : { R"("audioStart":-1)", R"("audioIn":-0.5)", R"("audioOut":1e9)", R"("regions":[[0,0,-2,0,-1]])", R"("regions":[[0,0,1,0]])", R"("regions":[[-1,0,1,0,1]])" })
        {
            SongFile::Loaded l;
            refusedPos += SongFile::parse (juce::String (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"audio":"a.wav",)") + bad + "}]}", l).isNotEmpty() ? 1 : 0;
        }
        std::printf ("Audio positions: %d/6 bad ones refused\n", refusedPos);
        CHECK (refusedPos == 6);
    }

    // ---- AudioClip: what is heard where, trim, fades at the cuts, stereo, loop wrap ----
    {
        juce::AudioBuffer<float> src (2, (int) sr); // 440 Hz: left +, right -
        for (int i = 0; i < src.getNumSamples(); ++i)
        {
            const float x = 0.8f * (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * i / sr);
            src.setSample (0, i, x); src.setSample (1, i, -x);
        }
        AudioClip a;
        a.add (src, 4800);
        a.regions[0].in = 2427; a.regions[0].out = 24027; // both cuts near a peak of the sine: without fades they would click
        juce::AudioBuffer<float> dst (2, (int) sr);
        dst.clear();
        a.addTo (dst, 0, dst.getNumSamples(), 0, sr);
        const int fade = (int) (AudioClip::fadeSeconds * sr), len = 24027 - 2427;
        bool placed = true, silentOutside = true, stereo = true;
        for (int k = fade; k < len - fade; ++k) placed &= dst.getSample (0, 4800 + k) == src.getSample (0, 2427 + k);
        for (int i = 0; i < dst.getNumSamples(); ++i)
        {
            if (i < 4800 || i >= 4800 + len) silentOutside &= dst.getSample (0, i) == 0.0f;
            stereo &= dst.getSample (1, i) == -dst.getSample (0, i);
        }
        float worst = 0, peak = 0;
        for (int i = 1; i < dst.getNumSamples(); ++i) { worst = std::max (worst, std::abs (dst.getSample (0, i) - dst.getSample (0, i - 1))); peak = std::max (peak, std::abs (dst.getSample (0, i))); }
        const float clickRatio = worst / peak / (2.0f * (float) std::sin (juce::MathConstants<double>::pi * 440.0 / sr));
        std::printf ("AudioClip: placed %d, silent outside %d, stereo %d, end %lld (want %d), worst step at the cuts %.2fx a clean sine (want <= 1.05)\n",
                     placed, silentOutside, stereo, (long long) a.end(), 4800 + len, clickRatio);
        CHECK (placed && silentOutside && stereo && a.end() == 4800 + len && clickRatio <= 1.05f);

        // Loop: song samples from wrapAt on are heard from song 0 again
        AudioClip w;
        w.add (src, 0);
        juce::AudioBuffer<float> lb (1, 600);
        lb.clear();
        w.addTo (lb, 0, 600, 10000 - 300, sr, 10000); // 300 samples before the wrap, 300 after
        bool wrapped = true;
        for (int k = 300 + fade; k < 600; ++k) wrapped &= lb.getSample (0, k) == src.getSample (0, k - 300);
        for (int k = 0; k < 300; ++k) wrapped &= lb.getSample (0, k) == src.getSample (0, 10000 - 300 + k);
        std::printf ("AudioClip loop wrap: heard from the start again %d\n", wrapped);
        CHECK (wrapped);

        // Cost: 8 tracks of stereo audio, 256-sample blocks (budget 5.33 ms at 48 kHz)
        juce::AudioBuffer<float> blockBuf (2, 256);
        const auto t0 = juce::Time::getHighResolutionTicks();
        for (int p = 0; p + 256 <= (int) sr; p += 256)
            for (int t = 0; t < 8; ++t) { blockBuf.clear(); w.addTo (blockBuf, 0, 256, p, sr); }
        const double perBlock = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0 / ((int) sr / 256);
        std::printf ("AudioClip cost: %.4f ms per 256-sample block for 8 stereo tracks\n", perBlock);
        CHECK (perBlock < 0.5);

        // Split, duplicate, delete: a split plays exactly what the whole region played (no fades at the joint)
        auto render = [&] (const AudioClip& c) { juce::AudioBuffer<float> o (2, 3 * (int) sr); o.clear(); c.addTo (o, 0, o.getNumSamples(), 0, sr); return o; };
        AudioClip whole, cut;
        whole.add (src, 1000);
        cut.add (src, 1000);
        const int right = cut.split (0, 1000 + 20027); // near a peak
        const auto before = render (whole), after = render (cut);
        bool same = right == 1 && cut.count == 2;
        for (int i = 0; i < before.getNumSamples(); ++i) same &= before.getSample (0, i) == after.getSample (0, i);
        CHECK (cut.split (0, 1000) == -1 && cut.split (0, 999) == -1); // at or outside an edge: nothing
        const int copy = cut.duplicate (1, cut.end()); // the right half again, right after the end
        const auto dup = render (cut);
        const juce::int64 rs = cut.regions[1].start.load(), cs = cut.regions[(size_t) copy].start.load();
        bool copied = copy == 2 && cs == 1000 + (int) sr;
        for (int k = fade; k < (int) sr - 20027 - fade; ++k) copied &= dup.getSample (1, (int) (cs + k)) == dup.getSample (1, (int) (rs + k));
        cut.remove (0);
        const auto removed = render (cut);
        bool gone = cut.count == 2;
        for (int i = 0; i < 1000 + 20027; ++i) gone &= removed.getSample (0, i) == 0.0f;
        std::printf ("Regions: split plays the same as unsplit %d, duplicate right after %d, delete silences it %d, %d samples of audio kept once\n",
                     same, copied, gone, cut.buf.getNumSamples());
        CHECK (same && copied && gone && cut.buf.getNumSamples() == (int) sr);
        AudioClip two; // a second file on the same track: appended, mono joins stereo
        juce::AudioBuffer<float> mono (1, 1000);
        for (int i = 0; i < 1000; ++i) mono.setSample (0, i, 0.25f);
        two.add (src, 0);
        const int second = two.add (mono, (juce::int64) (2 * sr));
        const auto both = render (two);
        std::printf ("Second file on a track: region %d, pool %d samples x %d ch, heard at 2 s on both channels %d\n", second, two.buf.getNumSamples(), two.buf.getNumChannels(),
                     both.getSample (0, (int) (2 * sr) + 500) == 0.25f && both.getSample (1, (int) (2 * sr) + 500) == 0.25f);
        CHECK (second == 1 && two.buf.getNumSamples() == (int) sr + 1000 && two.buf.getNumChannels() == 2
               && both.getSample (0, (int) (2 * sr) + 500) == 0.25f && both.getSample (1, (int) (2 * sr) + 500) == 0.25f && two.regions[1].lo == (int) sr);

        // Reading a dropped file: a 44.1 kHz stereo WAV comes back at 48 kHz, still stereo, same duration and pitch
        juce::AudioBuffer<float> cd (2, 44100);
        for (int i = 0; i < 44100; ++i) { const float x = 0.5f * (float) std::sin (juce::MathConstants<double>::twoPi * 440.0 * i / 44100.0); cd.setSample (0, i, x); cd.setSample (1, i, -x); }
        const auto cdFile = juce::File::createTempFile (".wav");
        CHECK (writeWav (cd, 44100.0, cdFile));
        const auto got = readAudioFile (cdFile, 48000.0, 600.0);
        cdFile.deleteFile();
        int ups = 0; // zero crossings upwards in 0.5 s of the middle: 220 for 440 Hz at the right rate
        for (int i = 12000; i < 36000; ++i) ups += got.getSample (0, i - 1) < 0.0f && got.getSample (0, i) >= 0.0f;
        std::printf ("Audio file 44.1 kHz stereo read at 48 kHz: %d channels, %d samples (want ~48000), %d cycles in 0.5 s (want 220), right = -left %d\n",
                     got.getNumChannels(), got.getNumSamples(), ups, std::abs (got.getSample (1, 20000) + got.getSample (0, 20000)) < 1e-6f);
        CHECK (got.getNumChannels() == 2 && std::abs (got.getNumSamples() - 48000) <= 2 && std::abs (ups - 220) <= 1
               && std::abs (got.getSample (1, 20000) + got.getSample (0, 20000)) < 1e-6f && got.getSample (0, 20000) != 0.0f);
        CHECK (readAudioFile (juce::File::getCurrentWorkingDirectory().getChildFile ("no such file.mp3"), 48000.0, 600.0).getNumSamples() == 0);
        if (const auto mp3 = juce::SystemStats::getEnvironmentVariable ("LMS_MP3", {}); mp3.isNotEmpty()) // optional: an MP3 made with ffmpeg
        {
            const auto m = readAudioFile (juce::File (mp3), 48000.0, 600.0);
            std::printf ("MP3 %s: %d channels, %.2f s, peak %.3f\n", mp3.toRawUTF8(), m.getNumChannels(), m.getNumSamples() / 48000.0, m.getMagnitude (0, m.getNumSamples()));
            CHECK (m.getNumSamples() > 0);
        }
    }

    // ---- Autotune: in tune, same length, timbre kept, breaths untouched, original kept, saved with the song ----
    {
        // A sung "a": harmonics shaped by two formants; `pitch` = MIDI note at each second. Noise (a breath) before 0.3 s and after 1.7 s.
        auto sing = [&] (std::function<double (double)> pitch, double rate)
        {
            juce::AudioBuffer<float> b (1, (int) (2 * rate));
            juce::Random rnd (1);
            double phase = 0;
            for (int i = 0; i < b.getNumSamples(); ++i)
            {
                const double t = i / rate, hz = Autotune::toHz (pitch (t));
                double v = 0;
                phase += hz / rate;
                if (t >= 0.3 && t < 1.7)
                    for (int h = 1; h * hz < 8000.0; ++h)
                    {
                        auto formant = [&] (double f, double w) { return std::exp (-0.5 * std::pow ((h * hz - f) / w, 2.0)); };
                        v += (0.1 / h + formant (700, 130) + 0.5 * formant (1200, 150)) * std::sin (juce::MathConstants<double>::twoPi * h * phase);
                    }
                b.setSample (0, i, t >= 0.3 && t < 1.7 ? 0.12f * (float) (v * juce::jmin (1.0, (t - 0.3) / 0.02, (1.7 - t) / 0.02)) : 0.02f * (rnd.nextFloat() - 0.5f));
            }
            return b;
        };
        auto pitchOf = [] (const juce::AudioBuffer<float>& b, double rate)
        { return Autotune::findPitch ({ b.getReadPointer (0), b.getReadPointer (0) + b.getNumSamples() }, rate); };
        auto worstCents = [&] (const juce::AudioBuffer<float>& b, double rate, std::function<double (double)> want, double from, double to)
        {
            const auto p = pitchOf (b, rate);
            double w = 0;
            for (double t = from; t < to; t += Autotune::hopSeconds) w = juce::jmax (w, std::abs (p[(size_t) std::lround (t / Autotune::hopSeconds)] - want (t)) * 100.0);
            return w;
        };

        for (double rate : { 44100.0, 48000.0, 96000.0 })
            for (double note : { 43.0, 57.0, 69.0, 81.0 }) // G2 .. A5
            {
                const auto flat = sing ([&] (double) { return note - 0.4; }, rate);
                const auto robot = Autotune::process (flat, rate, { 3, 0 });
                const double found = worstCents (flat, rate, [&] (double) { return note - 0.4; }, 0.4, 1.6), left = worstCents (robot, rate, [&] (double) { return note; }, 0.4, 1.6);
                std::printf ("Autotune %.0f Hz, note %.0f sung 40 cents flat: pitch found within %.1f cents, after Robot %.1f cents off\n", rate, note, found, left);
                CHECK (found < 5.0 && left < 8.0 && robot.getNumSamples() == flat.getNumSamples());
            }

        // Vibrato, wide enough to pass halfway to the next note: Strong and Robot reduce it, Natural keeps most of it, all around the right note
        auto vibrato = [] (double t) { return 57.3 + 0.4 * std::sin (juce::MathConstants<double>::twoPi * 5.5 * t); };
        auto swing = [&] (const juce::AudioBuffer<float>& b, double& mean)
        {
            const auto p = pitchOf (b, sr);
            const auto r = std::minmax_element (p.begin() + 160, p.begin() + 320); // 0.8 .. 1.6 s
            mean = std::accumulate (p.begin() + 160, p.begin() + 320, 0.0) / 160.0;
            return *r.second - *r.first;
        };
        const auto sung = sing (vibrato, sr);
        double m0, m1, m2, m3;
        const double s0 = swing (sung, m0), s1 = swing (Autotune::process (sung, sr, { 1, 0 }), m1), s2 = swing (Autotune::process (sung, sr, { 2, 0 }), m2);
        const auto calm = sing ([] (double t) { return 57.2 + 0.3 * std::sin (juce::MathConstants<double>::twoPi * 5.5 * t); }, sr);
        const double s3 = swing (Autotune::process (calm, sr, { 3, 0 }), m3);
        std::printf ("Autotune vibrato, semitones: sung %.2f around %.2f, Natural %.2f around %.2f, Strong %.2f around %.2f, Robot (0.60 sung) %.2f around %.2f\n", s0, m0, s1, m1, s2, m2, s3, m3);
        CHECK (s1 > 0.5 * s0 && std::abs (m1 - 57.0) < 0.1 && s2 < s1 && std::abs (m2 - 57.0) < 0.1 && s3 < 0.15 && std::abs (m3 - 57.0) < 0.05);

        // Key: a C# goes to C or D in C major, stays in any note
        const auto sharp = sing ([] (double) { return 61.1; }, sr);
        CHECK (worstCents (Autotune::process (sharp, sr, { 3, 1 }), sr, [] (double) { return 62.0; }, 0.4, 1.6) < 8.0
               && worstCents (Autotune::process (sharp, sr, { 3, 0 }), sr, [] (double) { return 61.0; }, 0.4, 1.6) < 8.0);
        CHECK (Autotune::keyName (1) == "C major" && Autotune::keyName (22) == "A minor" && Autotune::inKey (57, 22) && Autotune::inKey (60, 22) && ! Autotune::inKey (61, 22));

        // Breaths come out sample for sample; the voice has the same level, no clicks, and both formants where they were
        const auto flat = sing ([] (double) { return 56.6; }, sr), done = Autotune::process (flat, sr, { 3, 0 });
        bool breaths = true;
        for (int i = 0; i < done.getNumSamples(); ++i) if (i < 0.28 * sr || i > 1.74 * sr) breaths &= done.getSample (0, i) == flat.getSample (0, i);
        auto step = [&] (const juce::AudioBuffer<float>& b) { float w = 0; for (int i = 1; i < b.getNumSamples(); ++i) w = std::max (w, std::abs (b.getSample (0, i) - b.getSample (0, i - 1))); return w; };
        auto band = [&] (const juce::AudioBuffer<float>& b, double hz) // energy at the harmonics within 150 Hz, relative to the whole
        {
            constexpr int n = 32768;
            juce::dsp::FFT fft (15);
            std::vector<float> x (2 * n, 0.0f);
            for (int i = 0; i < n; ++i) x[(size_t) i] = b.getSample (0, (int) (0.5 * sr) + i) * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / n));
            fft.performFrequencyOnlyForwardTransform (x.data());
            double in = 0, all = 0;
            for (int i = 0; i < n / 2; ++i) { const double e = x[(size_t) i] * x[(size_t) i]; all += e; if (std::abs (i * sr / n - hz) < 150.0) in += e; }
            return juce::Decibels::gainToDecibels (in / all) * 0.5;
        };
        const float level = juce::Decibels::gainToDecibels (done.getRMSLevel (0, (int) (0.4 * sr), (int) sr) / flat.getRMSLevel (0, (int) (0.4 * sr), (int) sr)), clicks = step (done) / step (flat);
        const double f1 = band (done, 700) - band (flat, 700), f2 = band (done, 1200) - band (flat, 1200);
        std::printf ("Autotune: breaths untouched %d, level %+.2f dB, biggest step %.2fx the original, formants %+.2f / %+.2f dB\n", breaths, level, clicks, f1, f2);
        CHECK (breaths && std::abs (level) < 1.0f && clicks < 1.3f && std::abs (f1) < 1.5 && std::abs (f2) < 1.5);

        // On a track: set before recording it applies to the take; heard live and in the export; Off gives the original back
        auto ts = std::make_unique<Song>();
        ts->prepare (sr, block);
        auto& ta = ts->tracks[0]->audio;
        ta.tune = { 3, 10 };
        ta.add (flat, 0);
        juce::AudioBuffer<float> heard (1, flat.getNumSamples());
        heard.clear();
        ta.addTo (heard, 0, heard.getNumSamples(), 0, sr);
        CHECK (heard.getSample (0, 48000) == ta.tuned.getSample (0, 48000) && ta.buf.getSample (0, 48000) == flat.getSample (0, 48000));
        CHECK (worstCents (ts->mixdown (sr), sr, [] (double) { return 57.0; }, 0.4, 1.6) < 8.0);
        std::array<juce::File, Song::maxTracks> none;
        SongFile::Loaded lt, off;
        CHECK (SongFile::parse (SongFile::toJson (*ts, none, true, "s"), lt).isEmpty() && lt.tracks[0]->tune.mode == 3 && lt.tracks[0]->tune.key == 10);
        ta.clear();
        CHECK (ta.tune.mode == 0 && ta.tuned.getNumSamples() == 0 && SongFile::parse (SongFile::toJson (*ts, none), off).isEmpty() && off.tracks[0]->tune.mode == 0);
        for (auto bad : { "[4,0]", "[-1,0]", "[1,25]", "[1]", "3" })
        {
            SongFile::Loaded l;
            CHECK (SongFile::parse (juce::String (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"autotune":)") + bad + "}]}", l).isNotEmpty());
        }

        // Notes chosen by hand: the part between two times goes to that note, far ones included, and the rest stays automatic
        auto s = Autotune::Settings { 3, 1 };
        s.setNote (0.8, 1.2, 64);
        const auto mine = Autotune::process (flat, sr, s);
        CHECK (worstCents (mine, sr, [] (double) { return 57.0; }, 0.4, 0.75) < 8.0 && worstCents (mine, sr, [] (double) { return 64.0; }, 0.85, 1.15) < 8.0
               && worstCents (mine, sr, [] (double) { return 57.0; }, 1.25, 1.6) < 8.0);
        for (int to : { 45, 50, 52, 54, 60, 64, 69 }) // an octave down .. an octave up
        {
            auto away = Autotune::Settings { 3, 0 };
            away.setNote (0.0, 2.0, to);
            const auto out = Autotune::process (flat, sr, away);
            const double off = worstCents (out, sr, [&] (double) { return to; }, 0.4, 1.6), lv = juce::Decibels::gainToDecibels (out.getRMSLevel (0, 19200, 48000) / flat.getRMSLevel (0, 19200, 48000));
            std::printf ("Autotune by hand, %+d semitones: %.1f cents off, level %+.1f dB, biggest step %.2fx\n", to - 57, off, lv, step (out) / step (flat));
            CHECK (off < 10.0 && std::abs (lv) < 4.0 && step (out) / step (flat) < 1.5f);
        }
        const auto sungPitch = pitchOf (flat, sr);
        auto parts = Autotune::blocks (Autotune::targets (sungPitch, s));
        CHECK (parts.size() == 3 && parts[0].note == 57 && ! parts[0].fixed && parts[1].note == 64 && parts[1].fixed && std::abs (parts[1].from - 0.8) < 1e-6 && std::abs (parts[1].to - 1.2) < 1e-6);
        s.setNote (0.9, 1.0, 62); // inside the first: it stays on both sides
        CHECK (s.fixed.size() == 3 && s.fixed[0].to == 0.9 && s.fixed[1].note == 62 && s.fixed[2].from == 1.0 && s.fixed[2].to == 1.2 && s.fixed[2].note == 64);
        ts->tracks[0]->audio.tune = s;
        ts->tracks[0]->audio.add (flat, 0);
        SongFile::Loaded lh, ld;
        CHECK (SongFile::parse (SongFile::toJson (*ts, none, true, "s"), lh).isEmpty() && lh.tracks[0]->tune.fixed.size() == 3 && lh.tracks[0]->tune.fixed[1].note == 62
               && lh.tracks[0]->tune.fixed[1].from == 0.9 && SongFile::parse (SongFile::toJson (*ts, none, false), ld).isEmpty() && ld.tracks[0]->tune.fixed.empty());
        for (auto bad : { "[[0,1]]", "[[1,1,60]]", "[[-1,1,60]]", "[[0,1,128]]", "[5]" })
        {
            SongFile::Loaded l;
            CHECK (SongFile::parse (juce::String (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{"autotuneNotes":)") + bad + "}]}", l).isNotEmpty());
        }
        auto back = lh.tracks[0]->tune;
        back.setNote (0.9 + 1e-12, 1.0 - 1e-12, -1); // times as read back from a file: no sliver of it left
        CHECK (back.fixed.size() == 2);
        s.setNote (0.0, 2.0, -1);
        CHECK (s.fixed.empty());

        // Odd inputs: silence, a few samples, stereo; and the time it takes
        juce::AudioBuffer<float> silence (1, 48000), tiny (1, 10), wide (2, flat.getNumSamples()), minute (1, 60 * 48000);
        silence.clear(); tiny.clear();
        for (int c = 0; c < 2; ++c) wide.copyFrom (c, 0, flat, 0, 0, flat.getNumSamples());
        for (int i = 0; i < 30; ++i) minute.copyFrom (0, i * 2 * 48000, flat, 0, 0, 2 * 48000);
        const auto both = Autotune::process (wide, sr, { 3, 0 });
        CHECK (Autotune::process (silence, sr, { 3, 0 }).getMagnitude (0, 48000) == 0.0f && Autotune::process (tiny, sr, { 3, 0 }).getNumSamples() == 10
               && both.getSample (0, 48000) == both.getSample (1, 48000) && Autotune::process (flat, sr, { 0, 0 }).getNumSamples() == 0);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        Autotune::process (minute, sr, { 2, 0 });
        const double ms = juce::Time::getMillisecondCounterHiRes() - t0;
        const auto minutePitch = pitchOf (minute, sr);
        const double t1 = juce::Time::getMillisecondCounterHiRes();
        Autotune::process (minute, sr, { 2, 0 }, minutePitch);
        std::printf ("Autotune cost: %.0f ms per minute of voice, %.0f after moving a note\n", ms, juce::Time::getMillisecondCounterHiRes() - t1);
        CHECK (ms < 3000.0);
        if (const auto wav = juce::SystemStats::getEnvironmentVariable ("LMS_AUTOTUNE", {}); wav.isNotEmpty()) // optional: a real voice, tuned in every mode next to it
            for (int mode = 1; mode < Autotune::modeNames.size(); ++mode)
            {
                const auto v = readAudioFile (juce::File (wav), sr, 600.0);
                writeWav (Autotune::process (v, sr, { mode, 0 }), sr, juce::File (wav).getSiblingFile (juce::File (wav).getFileNameWithoutExtension() + "-" + Autotune::modeNames[mode] + ".wav"));
            }
    }

    // ---- Deleting a track: the later ones move up, the freed one comes back clean ----
    {
        auto ds = std::make_unique<Song>();
        ds->count = 4; ds->prepare (sr, block);
        for (int i = 0; i < 4; ++i) { ds->tracks[(size_t) i]->engine.params.gain = 0.1f * (float) (i + 1); ds->tracks[(size_t) i]->clip.addEvent (juce::MidiMessage::noteOn (1, 60 + i, 1.0f)); }
        auto* third = ds->tracks[2].get();
        ds->selected = 3;
        ds->removeTrack (1);
        const auto& freed = *ds->tracks[3];
        const bool moved = ds->count == 3 && ds->tracks[1].get() == third && ds->tracks[1]->clip.getEventPointer (0)->message.getNoteNumber() == 62
                           && std::abs (ds->tracks[2]->engine.params.gain.load() - 0.4f) < 1e-6f && ds->selected == 2;
        const bool clean = freed.clip.getNumEvents() == 0 && freed.audio.empty() && std::abs (freed.engine.params.gain.load() - SynthParams().gain.load()) < 1e-6f;
        std::printf ("Delete track: later tracks moved up %d, freed track reset %d\n", moved, clean);
        CHECK (moved && clean);
    }

    // ---- Undo/redo history, loop recording ----
    {
        auto clipOf = [] (double t) { juce::MidiMessageSequence s; s.addEvent (M::noteOn (1, 60, 0.5f).withTimeStamp (t)); return s; };
        std::array<juce::MidiMessageSequence, 2> tr { clipOf (0.0), clipOf (10.0) };
        Notes::History h;
        auto change = [&] (int t, double v) { h.changed (t, tr[(size_t) t]); tr[(size_t) t] = clipOf (v); };
        const auto current = [&] (int t) { return tr[(size_t) t]; };
        auto first = [&] (int t) { return tr[(size_t) t].getEventTime (0); };
        Notes::History::Step s;
        change (0, 1.0); change (1, 11.0); change (0, 2.0);
        bool ok = true;
        for (auto [track, want] : { std::pair { 0, 1.0 }, std::pair { 1, 10.0 }, std::pair { 0, 0.0 } }) // three undos, newest first
        { ok &= h.undo (current, s) && s.track == track; tr[(size_t) s.track] = s.clip; ok &= first (track) == want; }
        ok &= ! h.undo (current, s);
        ok &= h.redo (current, s) && s.track == 0 && (tr[0] = s.clip, first (0) == 1.0); // redo the oldest undone change first
        change (1, 12.0);
        ok &= ! h.redo (current, s); // a new change clears redo
        for (int i = 0; i < 60; ++i) change (0, 100.0 + i);
        ok &= h.undos.size() == Notes::History::maxSteps;
        std::printf ("History: 3 undos back to the start, redo, new change clears redo, capped at %zu: %d\n", Notes::History::maxSteps, ok);
        CHECK (ok);

        std::vector<Notes::Note> passes { { 0.25, 0.5, 60, 100, 1 }, { 2.25, 2.5, 62, 100, 1 }, { 4.75, 5.4, 64, 100, 1 } }; // 2 s loop, passes 0/1/2
        Notes::fold (passes, 2.0);
        auto same = [] (double v, double want) { return std::abs (v - want) < 1e-9; };
        const bool folded = same (passes[0].start, 0.25) && same (passes[1].start, 0.25) && same (passes[1].end, 0.5) && same (passes[2].start, 0.75)
                            && same (passes[2].end, 1.4) && passes[1].note == 62;
        auto cross = std::vector<Notes::Note> { { 1.75, 2.5, 60, 100, 1 } }; // runs past the loop end: cut there
        Notes::fold (cross, 2.0);
        std::printf ("Fold: passes folded %d, note past the loop end ends at %.2f s (want 2.00)\n", folded, cross[0].end);
        CHECK (folded && cross[0].end == 2.0);

        // Loop recording in the engine: 0.5 s loop (24000 samples, so the wrap falls inside a 256-sample block).
        auto loopSong = [&] (int recTrack)
        {
            auto sg = std::make_unique<Song>();
            sg->count = 2; sg->metronome = false; sg->prepare (sr, block);
            for (auto& t : sg->tracks) { t->engine.params.wave = 0; t->engine.params.release = 0.02f; }
            sg->selected = recTrack; sg->recordTrack = recTrack;
            sg->loopLen = (juce::int64) (0.5 * sr); sg->startPos = 0; sg->run = true;
            return sg;
        };
        auto renderLoop = [&] (Song& sg, double seconds, std::vector<std::pair<int, M>> liveAt) // (absolute sample, message)
        {
            std::vector<float> x;
            juce::AudioBuffer<float> b (2, block);
            for (int done = 0; done < seconds * sr; done += block)
            {
                juce::MidiBuffer live;
                for (auto& [at, m] : liveAt) if (at >= done && at < done + block) live.addEvent (m, at - done);
                sg.render (b, 0, block, live, 100.0 + done / sr);
                x.insert (x.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
            }
            return x;
        };
        auto onset = [] (const std::vector<float>& x, double from) { size_t i = (size_t) (from * sr); while (i < x.size() && std::abs (x[i]) < 1e-6f) ++i; return (juce::int64) i; };
        auto win = [&] (const std::vector<float>& x, double a, double b2) { return rms ({ x.begin() + (long) (a * sr), x.begin() + (long) (b2 * sr) }); };
        auto sg = loopSong (0);
        const auto x = renderLoop (*sg, 1.3, { { 4900, M::noteOn (1, 69, 1.0f) }, { 9700, M::noteOff (1, 69) } }); // pass 0 only: 0.102 .. 0.202 s
        const auto o0 = onset (x, 0.05), o1 = onset (x, 0.55), o2 = onset (x, 1.05);
        std::printf ("Loop take: stored %d events, onsets %lld / %lld / %lld (pass length 24000: %lld, %lld), between notes %.5f\n",
                     sg->loopCount.load(), (long long) o0, (long long) o1, (long long) o2, (long long) (o1 - o0), (long long) (o2 - o1), win (x, 0.30, 0.45));
        CHECK (sg->loopCount == 2 && o1 - o0 == 24000 && o2 - o1 == 24000 && win (x, 0.62, 0.68) > 0.01f && win (x, 0.30, 0.45) < 1e-5f);

        // A clip note running past the loop end (0.3 .. 0.9 s) is ended at the wrap, not left hanging
        auto sg2 = loopSong (1);
        auto& t0 = sg2->tracks[0]->clip;
        t0.addEvent (M::noteOn (1, 69, 1.0f).withTimeStamp (0.3)); t0.addEvent (M::noteOff (1, 69).withTimeStamp (0.9)); t0.updateMatchedPairs();
        const auto y = renderLoop (*sg2, 1.0, {});
        std::printf ("Loop wrap: clip note sounding at 0.45 s %.3f, after the wrap (0.56..0.78 s) %.6f (want 0)\n", win (y, 0.40, 0.45), win (y, 0.56, 0.78));
        CHECK (win (y, 0.40, 0.45) > 0.01f && win (y, 0.56, 0.78) < 1e-5f);

        // Worst case for the audio thread: a full loop take is scanned every block
        auto sg3 = loopSong (0);
        juce::AudioBuffer<float> b3 (2, block);
        sg3->render (b3, 0, block, {}, 100.0); // transport start resets the take: fill it after
        for (auto& e : sg3->loopTake) { e.pos = (juce::int64) (0.25 * sr); e.size = 3; e.data[0] = 0xB0; e.data[1] = 7; e.data[2] = 100; } // a CC each
        sg3->loopCount = Song::loopTakeMax;
        double worstMs = 0;
        for (int i = 0; i < 200; ++i)
        {
            const auto t0 = juce::Time::getMillisecondCounterHiRes();
            sg3->render (b3, 0, block, {}, 100.0);
            worstMs = std::max (worstMs, juce::Time::getMillisecondCounterHiRes() - t0);
        }
        std::printf ("Loop take full (%d events): worst block %.3f ms (a %d-sample block lasts %.2f ms)\n", Song::loopTakeMax, worstMs, block, block * 1000.0 / sr);
        CHECK (worstMs < 2.0);
    }

    // ---- Oscillator tuning, second oscillator + mix ----
    {
        auto hz = [] (const std::vector<float>& x, double from, double to) // rising zero crossings, interpolated
        {
            double first = -1, lastT = 0; int n = 0;
            for (size_t i = (size_t) (from * sr) + 1; i < (size_t) (to * sr); ++i)
                if (x[i - 1] < 0 && x[i] >= 0)
                {
                    const double t = (i - 1 + x[i - 1] / (x[i - 1] - x[i])) / sr;
                    if (first < 0) first = t; else ++n;
                    lastT = t;
                }
            return n / (lastT - first);
        };
        auto tone = [] (auto setup, double seconds, int note = 69)
        {
            auto e = fresh (0);
            e->params.cutoff = 20000.0f;
            setup (e->params);
            return run (*e, seconds, { M::noteOn (1, note, 1.0f) });
        };
        const double octUp = hz (tone ([] (SynthParams& p) { p.tune = 12.0f; }, 1.2), 0.1, 1.1);
        const double down = hz (tone ([] (SynthParams& p) { p.tune = -1.0f; p.fine = 50.0f; }, 1.2), 0.1, 1.1);
        const double fifth = hz (tone ([] (SynthParams& p) { p.osc2Wave = 0; p.osc2Tune = 7.0f; p.osc2Mix = 1.0f; }, 1.2), 0.1, 1.1);
        std::printf ("Tuning: +12 st %.2f Hz (880), -1 st +50 c %.2f Hz (427.47), osc 2 alone +7 st %.2f Hz (659.26)\n", octUp, down, fifth);
        CHECK (std::abs (octUp - 880.0) < 0.05 && std::abs (down - 427.474) < 0.05 && std::abs (fifth - 659.255) < 0.05);

        // Tune on a held note acts at once (next block), the note keeps sounding
        auto e = fresh (0);
        auto x = run (*e, 0.6, { M::noteOn (1, 69, 1.0f) });
        e->params.tune = 12.0f;
        const auto y = run (*e, 0.6);
        x.insert (x.end(), y.begin(), y.end());
        const double before = hz (x, 0.1, 0.55), after = hz (x, 0.65, 1.15);
        std::printf ("Tune on a held note: %.2f -> %.2f Hz\n", before, after);
        CHECK (std::abs (before - 440.0) < 0.05 && std::abs (after - 880.0) < 0.05);

        // Mix 0: osc 2 (even noise) changes nothing, bit for bit
        const auto plain = tone ([] (SynthParams& p) { p.wave = 1; }, 0.5);
        const auto off = tone ([] (SynthParams& p) { p.wave = 1; p.osc2Wave = 4; p.osc2Tune = 5.0f; }, 0.5);
        CHECK (plain == off);

        // Osc 2 transposed up uses its own band-limited table: saw +24 st on A6 = 7040 Hz. With osc 1's table the 5th
        // harmonic (35.2 kHz) would fold back to 12.8 kHz at -14 dBc.
        const auto hi = tone ([] (SynthParams& p) { p.osc2Wave = 1; p.osc2Tune = 24.0f; p.osc2Mix = 1.0f; }, 1.2, 93);
        auto bin = [&] (double f) // Hann-windowed DFT magnitude over 0.1..1.1 s
        {
            double re = 0, im = 0;
            const int a = (int) (0.1 * sr), n = (int) sr;
            for (int i = 0; i < n; ++i)
            {
                const double w = 0.5 - 0.5 * std::cos (juce::MathConstants<double>::twoPi * i / n), ph = juce::MathConstants<double>::twoPi * f * i / sr;
                re += w * hi[(size_t) (a + i)] * std::cos (ph); im -= w * hi[(size_t) (a + i)] * std::sin (ph);
            }
            return std::sqrt (re * re + im * im);
        };
        const double alias = 20.0 * std::log10 (bin (12800.0) / bin (7040.0) + 1e-12);
        std::printf ("Osc 2 saw +24 st on A6: fold-back at 12.8 kHz %.1f dBc (wrong table: about -14)\n", alias);
        CHECK (alias < -90.0);
    }

    // ---- Mixer: balance pan per track, master volume (live and in the exported mixdown) ----
    {
        auto lr = [] (float pan) // L and R RMS of a held sine A4, 0.5..1 s, after the pan smoothing
        {
            auto e = fresh (0);
            e->params.pan = pan;
            e->prepare (sr);
            juce::AudioBuffer<float> b (2, block);
            juce::MidiBuffer ev;
            ev.addEvent (M::noteOn (1, 69, 1.0f), 0);
            std::vector<float> l, r;
            for (int done = 0; done < sr; done += block)
            {
                e->render (b, 0, block, ev);
                ev.clear();
                if (done >= sr / 2) { l.insert (l.end(), b.getReadPointer (0), b.getReadPointer (0) + block); r.insert (r.end(), b.getReadPointer (1), b.getReadPointer (1) + block); }
            }
            return std::pair { rms (l), rms (r) };
        };
        const auto c = lr (0.0f), hl = lr (-1.0f), q = lr (0.5f);
        std::printf ("Pan: centre L/R %.4f/%.4f, hard left %.4f/%.4f, +0.5 L/R ratio to centre %.3f/%.3f (want 0.5/1)\n",
                     c.first, c.second, hl.first, hl.second, q.first / c.first, q.second / c.second);
        CHECK (c.first > 0.01f && c.first == c.second && hl.first == c.first && hl.second == 0.0f
               && std::abs (q.first / c.first - 0.5f) < 1e-3f && q.second == c.second);

        auto masterRun = [] (float master) // song level (block peak of channel 0 at 0.5..1 s) and mixdown peak
        {
            auto s = std::make_unique<Song>();
            s->metronome = false;
            s->master = master;
            s->prepare (sr, block);
            auto& t = *s->tracks[0];
            t.engine.params.wave = 0;
            t.clip.addEvent (M::noteOn (1, 69, 1.0f).withTimeStamp (0.0)); t.clip.addEvent (M::noteOff (1, 69).withTimeStamp (1.0));
            t.clip.updateMatchedPairs();
            s->startPos = 0; s->run = true;
            juce::AudioBuffer<float> b (2, block);
            std::vector<float> x;
            for (int done = 0; done < sr; done += block)
            {
                s->render (b, 0, block, {}, 100.0 + done / sr);
                if (done >= sr / 2) x.insert (x.end(), b.getReadPointer (0), b.getReadPointer (0) + block);
            }
            s->run = false;
            const auto mix = s->mixdown (sr);
            return std::pair { peak (x), mix.getMagnitude (0, 0, mix.getNumSamples()) };
        };
        const auto full = masterRun (1.0f), half = masterRun (0.5f);
        std::printf ("Master 0.5: live %.3f, mixdown %.3f of master 1 (want 0.5)\n", half.first / full.first, half.second / full.second);
        CHECK (full.first > 0.01f && std::abs (half.first / full.first - 0.5f) < 1e-3f && std::abs (half.second / full.second - 0.5f) < 1e-3f);
    }

    // Not a pass/fail check: proves JUCE can see the real MIDI hardware on this machine
    for (auto& d : juce::MidiInput::getAvailableDevices())
        std::printf ("MIDI input found: %s\n", d.name.toRawUTF8());

    std::printf (failures == 0 ? "ALL TESTS PASSED\n" : "%d FAILURE(S)\n", failures);
    return failures == 0 ? 0 : 1;
}
