#pragma once
#include "Synth.h"
#include "MidiQueue.h"
#include "Recording.h"
#include "Fx.h"

// Which incoming (channel, note) is a drum pad and which kit sound it plays. The GUI writes it (learn / assign),
// the audio thread reads it: plain atomics, no lock.
struct PadRouter
{
    PadRouter() { clear(); }
    void clear()                            { for (auto& r : route) r = -1; }
    void set (int channel, int note, int sound) { route[index (channel, note)] = juce::jlimit (-1, 127, sound); }
    int soundFor (int channel, int note) const { return route[index (channel, note)].load(); }

    // Pad notes, re-mapped to their kit sound, go to `pads`; everything else to `keys`.
    void split (const juce::MidiBuffer& in, juce::MidiBuffer& keys, juce::MidiBuffer& pads) const
    {
        for (const auto meta : in)
        {
            const auto& m = meta.getMessage();
            const int sound = m.isNoteOnOrOff() ? soundFor (m.getChannel(), m.getNoteNumber()) : -1;
            if (sound < 0) { keys.addEvent (m, meta.samplePosition); continue; }
            pads.addEvent (m.isNoteOn() ? juce::MidiMessage::noteOn (m.getChannel(), sound, m.getVelocity())
                                        : juce::MidiMessage::noteOff (m.getChannel(), sound), meta.samplePosition);
        }
    }

private:
    static size_t index (int channel, int note) { return (size_t) (juce::jlimit (1, 16, channel) - 1) * 128 + (size_t) juce::jlimit (0, 127, note); }
    std::array<std::atomic<int>, 16 * 128> route;
};

// A song: up to maxTracks tracks, each its own SynthEngine (sound, instrument, effects) playing a MIDI clip timed in
// seconds from bar 1. Live MIDI goes to the selected track. The audio thread mixes all tracks, adds the metronome and
// runs a master safety clip. GUI-independent so it can be tested offline.
struct Song
{
    static constexpr int maxTracks = 16; // shortcut: fixed and built up front (no allocation when adding); raise if needed
    static constexpr int busCount = 4;   // groups A-D: a track can play into one instead of the master (group), or send it a part (send/return)

    struct Track
    {
        SynthEngine engine;
        juce::String name;                           // GUI only; empty: named after its instrument
        juce::MidiMessageSequence clip;              // GUI changes it only while the transport is stopped
        std::atomic<bool> mute { false }, solo { false };
        int idx = 0;                                 // audio thread: next clip event
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> scratch;
        AudioClip audio;                             // recorded voice or dropped file, at `rate`
        juce::AudioBuffer<float> in;                 // audio thread: this block of `audio`
        const AudioClip* borrowed = nullptr;         // offline copies play the original's audio
        const AudioClip& sound() const { return borrowed != nullptr ? *borrowed : audio; }

        Fx::Rack fx;                                 // between the sound and its built-in effects and Volume
        std::atomic<int> output { -1 };              // -1 the master, else a group
        std::array<std::atomic<float>, busCount> sends {}; // 0..1 of what comes out of the track, after Volume
        juce::AudioBuffer<float> raw;                // audio thread: this block before the effects, for sidechains
        Fx::Ring late[2];                            // audio thread: waits for the tracks with slower effects
        std::array<Fx::Ramp, busCount> sendRamps;
    };

    struct Bus
    {
        Fx::Rack fx;
        std::atomic<float> gain { 1.0f };
        juce::AudioBuffer<float> buf;
        Fx::Ring late[2];
        Fx::Ramp ramp;
    };

    Song() { for (auto& t : tracks) t = std::make_unique<Track>(); }

    void prepare (double sampleRate, int maxBlock)
    {
        rate = sampleRate;
        masterSmoothed.reset (sampleRate, 0.02); // same ramp as each track's Volume
        masterSmoothed.setCurrentAndTargetValue (master);
        for (auto& t : tracks)
        {
            t->engine.prepare (sampleRate);
            t->scratch.setSize (2, juce::jmax (maxBlock, 1));
            t->midi.ensureSize (MidiQueue::capacity * 16);
            t->in.setSize (2, juce::jmax (maxBlock, 1));
            t->raw.setSize (2, juce::jmax (maxBlock, 1));
            t->audio.rate = sampleRate;
            t->fx.prepare (sampleRate);
            for (auto& d : t->late) d.prepare (maxLate);
            t->sendRamps = {};
        }
        for (auto& b : buses)
        {
            b.fx.prepare (sampleRate);
            b.buf.setSize (2, juce::jmax (maxBlock, 1));
            for (auto& d : b.late) d.prepare (maxLate);
            b.ramp = {};
        }
        masterFx.prepare (sampleRate);
        clickLate.prepare (maxLate);
        spare.setSize (2, juce::jmax (maxBlock, 1));
    }

    double beatSeconds() const { return 60.0 / juce::jlimit (30.0, 300.0, bpm.load()); }
    double barSeconds() const  { return 4.0 * beatSeconds(); }

    // Where << (dir -1) and >> (dir 1) go from `at`: the next bar line, or this bar's start; the previous bar's if this
    // one has only just begun, so pressing << again while playing keeps going back.
    double stepBar (double at, int dir) const
    {
        const double b = at / barSeconds();
        return barSeconds() * juce::jmax (0.0, dir > 0 ? std::floor (b + 0.01) + 1.0 : std::ceil (b - 0.25) - 1.0);
    }

    // `t` as a place to play from in a song `len` seconds long: past the end there is nothing to hear, so its last bar.
    double startPoint (double t, double len) const
    {
        return juce::jmax (0.0, t < len ? t : barSeconds() * (std::ceil (len / barSeconds() - 0.01) - 1.0));
    }

    // Audio thread. `live` = what is being played now (placed by MidiQueue), for the selected track; `padLive` = the
    // drum pads, for track padTrack whatever is selected. Timing: see songZeroWall.
    void render (juce::AudioBuffer<float>& out, int start, int n, const juce::MidiBuffer& live, double nowWall,
                 int padTrack = -1, const juce::MidiBuffer* padLive = nullptr, const float* mic = nullptr)
    {
        const bool running = run.load();
        const bool starting = running && ! audioRunning, stopping = ! running && audioRunning;
        const juce::int64 L = running ? loopLen.load() : 0;
        if (starting)
        {
            pos = startPos.load();
            loopBase = 0;
            if (L > 0) loopCount = 0;
            for (auto& t : tracks) // resuming mid-song: skip what is already past, or it would all sound at once
                for (t->idx = 0; t->idx < t->clip.getNumEvents() && std::llround (t->clip.getEventTime (t->idx) * rate) < pos;) ++t->idx;
        }
        audioRunning = running;
        int trackLate = 0, busLate = 0; // effects that take time: everything waits for the slowest, so the song stays together
        unsigned keyed = masterFx.keys();
        for (int i = 0; i < count; ++i) { trackLate = juce::jmax (trackLate, tracks[(size_t) i]->fx.latency()); keyed |= tracks[(size_t) i]->fx.keys(); }
        for (auto& b : buses) { busLate = juce::jmax (busLate, b.fx.latency()); keyed |= b.fx.keys(); }
        const int allLate = trackLate + busLate + masterFx.latency();
        if (running) songZeroWall = nowWall - (double) (pos + n - 1 - allLate) / rate; // MidiQueue puts an event from time a at n-1-(now-a)*rate

        bool anySolo = false;
        for (int i = 0; i < count; ++i) anySolo |= tracks[(size_t) i]->solo.load();
        out.clear (start, n);
        const int sel = selected.load(), rec = recordTrack.load();
        const int cut = L > 0 && pos + n > L ? (int) (L - pos) : n; // samples before the loop wraps (n = no wrap here)
        for (int i = 0; i < count; ++i)
        {
            auto& t = *tracks[(size_t) i];
            keyOf[i][0] = keyOf[i][1] = nullptr;
            if (t.scratch.getNumSamples() < n) continue; // not prepared for this block size (never in practice)
            t.midi.clear();
            if (i == sel) t.midi.addEvents (live, 0, n, 0);
            if (i == padTrack && padLive != nullptr) t.midi.addEvents (*padLive, 0, n, 0);
            if (stopping) for (int ch = 1; ch <= 16; ++ch) t.midi.addEvent (juce::MidiMessage::allNotesOff (ch), 0);
            if (running && (i != rec || L > 0)) // a recording track doesn't play its old clip, unless looping (overdub)
            {
                t.idx = addEventsInRange (t.clip, t.idx, pos, cut, rate, t.midi);
                if (cut < n) // wrap: end the clip's notes still sounding at the loop end (not live keys), start again at 0
                {
                    for (int j = 0; j < t.idx; ++j)
                        if (const auto* e = t.clip.getEventPointer (j); e->message.isNoteOn()
                            && (e->noteOffObject == nullptr || std::llround (e->noteOffObject->message.getTimeStamp() * rate) >= L))
                            t.midi.addEvent (juce::MidiMessage::noteOff (e->message.getChannel(), e->message.getNoteNumber()), cut);
                    t.idx = addEventsInRange (t.clip, 0, 0, n - cut, rate, t.midi, cut);
                }
            }
            if (running && L > 0 && i == rec) loopOverdub (t.midi, L, cut, n, i == sel ? &live : nullptr, i == padTrack ? padLive : nullptr, allLate);
            const juce::AudioBuffer<float>* in = nullptr;
            if (running && i != voiceTrack.load() && ! t.sound().empty() && t.in.getNumSamples() >= n) // a voice take doesn't play the old voice
            {
                t.in.clear (0, n);
                t.sound().addTo (t.in, 0, n, pos, rate, L);
                in = &t.in;
            }
            t.engine.renderSound (t.scratch, 0, n, t.midi, in);
            if ((keyed >> i & 1) != 0) for (int c = 0; c < 2; ++c) { t.raw.copyFrom (c, 0, t.scratch, c, 0, n); keyOf[i][c] = t.raw.getReadPointer (c); }
        }

        // Second pass: every sidechain can now hear every track before its effects, whatever the order.
        auto moment = [&] (int behind)
        {
            Fx::Moment m;
            m.bpm = bpm.load(); m.running = running; m.keys = keyOf; m.keyLate = behind;
            m.loop = (double) L / rate; m.again = loopBase > 0;
            m.time = (double) (pos - behind) / rate;
            return m;
        };
        for (auto& b : buses) if (b.buf.getNumSamples() >= n) b.buf.clear (0, n);
        for (int i = 0; i < count; ++i)
        {
            auto& t = *tracks[(size_t) i];
            if (t.scratch.getNumSamples() < n) continue;
            t.fx.process (t.scratch.getWritePointer (0), t.scratch.getWritePointer (1), n, moment (0));
            t.engine.finish (t.scratch, 0, n);
            if (onlyTrack >= 0 ? i != onlyTrack : (t.mute || (anySolo && ! t.solo)))
            {
                if (allLate > 0) for (int c = 0; c < 2; ++c) for (int k = 0; k < n; ++k) t.late[c].push (0.0f); // unmuted later: no old sound
                continue; // still rendered, so envelopes stay consistent when unmuted
            }
            const int wait = trackLate - t.fx.latency(), to = t.output.load();
            if (allLate > 0) for (int c = 0; c < 2; ++c) for (int k = 0; k < n; ++k) t.late[c].push (t.scratch.getSample (c, k));
            auto fetch = [&] (int d) // the track as it was d samples ago, in scratch
            {
                if (allLate > 0) for (int c = 0; c < 2; ++c) for (int k = 0; k < n; ++k) t.scratch.setSample (c, k, t.late[c].back (juce::jmin (d, maxLate - n) + n - 1 - k));
            };
            if (onlyTrack < 0)
            {
                fetch (wait);
                for (size_t b = 0; b < buses.size(); ++b)
                {
                    t.sendRamps[b].to (t.sends[b].load() + (to == (int) b ? 1.0f : 0.0f), n);
                    if (t.sendRamps[b].last == 0.0f && t.sendRamps[b].step == 0.0f) continue;
                    for (int k = 0; k < n; ++k) { const float g = t.sendRamps[b].next(); for (int c = 0; c < 2; ++c) buses[b].buf.addSample (c, k, g * t.scratch.getSample (c, k)); }
                }
                if (to >= 0 || onlyBus >= 0) continue;
            }
            fetch (wait + busLate);
            for (int c = 0; c < out.getNumChannels(); ++c) out.addFrom (c, start, t.scratch, juce::jmin (c, 1), 0, n);
        }
        for (int b = 0; b < busCount && onlyTrack < 0; ++b)
        {
            auto& u = buses[(size_t) b];
            if (u.buf.getNumSamples() < n) continue;
            u.fx.process (u.buf.getWritePointer (0), u.buf.getWritePointer (1), n, moment (trackLate));
            u.ramp.to (u.gain.load(), n);
            const int wait = busLate - u.fx.latency();
            for (int k = 0; k < n; ++k)
            {
                const float g = u.ramp.next();
                for (int c = 0; c < 2; ++c)
                {
                    float x = g * u.buf.getSample (c, k);
                    if (busLate > 0) { u.late[c].push (x); x = u.late[c].back (wait); }
                    if (c < out.getNumChannels() && (onlyBus < 0 || onlyBus == b)) out.addSample (c, start + k, x);
                }
            }
        }
        if (onlyTrack >= 0 || onlyBus >= 0) { pos += running ? n : 0; return; } // a stem: as it reaches the master, nothing after
        if (! masterFx.empty() && spare.getNumSamples() >= n)
        {
            float* right = spare.getWritePointer (1); // a mono output still needs two channels here
            if (out.getNumChannels() > 1) right = out.getWritePointer (1, start); else spare.copyFrom (1, 0, out, 0, start, n);
            masterFx.process (out.getWritePointer (0, start), right, n, moment (trackLate + busLate));
        }
        if (const int v = voiceTrack.load(); running && v >= 0 && mic != nullptr) // voice take: the mic, placed on the song's timeline
        {
            auto* w = voiceTake.getWritePointer (0);
            for (int k = 0; k < n; ++k)
                if (const auto p = pos + k; p >= 0 && p < voiceTake.getNumSamples()) w[p] = mic[k];
            voiceEnd = juce::jlimit<juce::int64> (0, voiceTake.getNumSamples(), pos + n);
        }

        if (running && metronome)
        {
            const auto beat = (juce::int64) std::llround (beatSeconds() * rate);
            for (int i = 0; i < n; ++i)
            {
                const auto p = L > 0 && pos + i >= L ? pos + i - L : pos + i;
                float click = 0;
                if (beat > 0 && p % beat == 0) { clickLeft = (int) (0.03 * rate); clickHz = (p / beat) % 4 == 0 ? 1500.0 : 1000.0; clickPhase = 0; }
                if (clickLeft > 0)
                {
                    const float v = 0.25f * (float) std::sin (clickPhase) * (float) clickLeft / (float) (0.03 * rate);
                    clickPhase += juce::MathConstants<double>::twoPi * clickHz / rate;
                    --clickLeft;
                    if (allLate == 0) { for (int c = 0; c < out.getNumChannels(); ++c) out.addSample (c, start + i, v); }
                    else click = v;
                }
                if (allLate > 0) { clickLate.push (click); for (int c = 0; c < out.getNumChannels(); ++c) out.addSample (c, start + i, clickLate.back (juce::jmin (allLate, maxLate - 1))); }
            }
        }

        float pk = 0;
        int hits = 0;
        masterSmoothed.setTargetValue (master);
        for (int i = start; i < start + n; ++i)
        {
            const float g = masterSmoothed.getNextValue();
            for (int c = 0; c < out.getNumChannels(); ++c)
            {
                const float x = out.getSample (c, i) * g, a = std::abs (x);
                pk = juce::jmax (pk, a);
                hits += a > 0.8f ? 1 : 0;
                out.setSample (c, i, SynthEngine::safetyClip (x)); // tracks are each clipped already; the sum can still overload
            }
        }
        if (pk > peakLevel.load()) peakLevel = pk;
        if (hits > 0) limiterHits += hits;
        if (running) pos += n;
        if (L > 0 && pos >= L) { pos -= L; loopBase += L; }
        position = (double) pos / rate;
    }

    // Loop recording, audio thread: plays this take's earlier passes into `midi`, then stores what is played live now
    // (absolute sample position since bar 1 of the first pass) in the preallocated loopTake. No allocation, no lock.
    void loopOverdub (juce::MidiBuffer& midi, juce::int64 L, int cut, int n, const juce::MidiBuffer* live, const juce::MidiBuffer* pads, int late = 0)
    {
        const auto pass = loopBase / L;
        const int stored = loopCount.load();
        // MidiBuffer::addEvent is O(n) per insert and the buffer holds about MidiQueue's cap: past it, a flood of
        // replayed events in one block is dropped (measured: 8192 at once took 45 ms in a 5 ms block)
        for (int k = 0, added = 0; k < stored && added < MidiQueue::maxPerBlock; ++k)
        {
            const auto& e = loopTake[(size_t) k];
            const auto p = e.pos / L, at = e.pos % L;
            if (p < pass && at >= pos && at < pos + cut) { midi.addEvent (e.data, e.size, (int) (at - pos)); ++added; }
            else if (cut < n && p <= pass && at < n - cut) { midi.addEvent (e.data, e.size, cut + (int) at); ++added; } // next pass, after the wrap
        }
        int k = stored;
        for (const auto* b : { live, pads })
            if (b != nullptr)
                for (const auto meta : *b)
                {
                    const auto& m = meta.getMessage();
                    const auto at = pos + meta.samplePosition - late; // played to what is heard, which is that much behind
                    if (loopBase + at < 0 || k >= loopTakeMax || m.getRawDataSize() > 3
                        || ! (m.isNoteOnOrOff() || m.isController() || m.isPitchWheel() || m.isChannelPressure())) continue; // count-in, full
                    auto& e = loopTake[(size_t) k++];
                    e.pos = loopBase + at;
                    e.size = m.getRawDataSize();
                    std::memcpy (e.data, m.getRawData(), (size_t) e.size);
                }
        loopCount = k;
    }

    // Removes track i: the ones after it move up, and the freed track (now last, beyond count) is reset so "+ Track"
    // gets a clean one. The caller makes sure the audio thread isn't rendering meanwhile.
    void removeTrack (int i)
    {
        if (i < 0 || i >= count || count <= 1) return;
        std::rotate (tracks.begin() + i, tracks.begin() + i + 1, tracks.begin() + count);
        auto& t = *tracks[(size_t) --count];
        t.engine.params.copyFrom (SynthParams());
        t.engine.setInstrument (nullptr);
        t.fx.set ({});
        t.output = -1;
        for (auto& s : t.sends) s = 0.0f;
        eachRack ([i] (Fx::Rack& r) // sidechains name tracks by number
        {
            auto c = r.chain();
            bool moved = false;
            for (auto& s : c) if (s.key >= i) { s.key = s.key == i ? -1 : s.key - 1; moved = true; }
            if (moved) r.set (std::move (c));
        });
        t.clip.clear();
        t.audio.clear();
        t.name.clear();
        t.mute = false; t.solo = false; t.idx = 0;
        if (selected >= count) selected = count - 1;
    }

    int activeVoices() const { int v = 0; for (int i = 0; i < count; ++i) v += tracks[(size_t) i]->engine.activeVoices(); return v; }

    double length() const // end of the last event of any track, seconds
    {
        double e = 0;
        for (int i = 0; i < count; ++i) e = juce::jmax (e, tracks[(size_t) i]->clip.getEndTime(), (double) tracks[(size_t) i]->audio.end() / rate);
        return e;
    }

    bool audible (int i) const
    {
        bool anySolo = false;
        for (int k = 0; k < count; ++k) anySolo |= tracks[(size_t) k]->solo.load();
        const auto& t = *tracks[(size_t) i];
        return ! t.mute && (! anySolo || t.solo) && (t.clip.getNumEvents() > 0 || ! t.audio.empty());
    }

    // One track alone, offline, as it reaches the master (its effects and Volume in, the master's not).
    juce::AudioBuffer<float> stem (int i, double sampleRate) const
    {
        auto& t = *tracks[(size_t) i];
        if (! t.fx.empty()) return bounce (sampleRate, i);
        return renderOffline (t.clip, t.engine.params, sampleRate, t.engine.instrument(), &t.audio); // shortcut: audio assumed at sampleRate (= rate)
    }

    // Offline mixdown of the audible tracks with the same engines' settings (no metronome).
    juce::AudioBuffer<float> mixdown (double sampleRate) const
    {
        if (usesFx()) return bounce (sampleRate);
        juce::AudioBuffer<float> mix (2, 0);
        for (int i = 0; i < count; ++i)
        {
            auto& t = *tracks[(size_t) i];
            if (! audible (i)) continue;
            const auto part = renderOffline (t.clip, t.engine.params, sampleRate, t.engine.instrument(), &t.audio); // shortcut: audio assumed at sampleRate (= rate)
            if (part.getNumSamples() > mix.getNumSamples()) mix.setSize (2, part.getNumSamples(), true, true);
            for (int c = 0; c < 2; ++c) mix.addFrom (c, 0, part, c, 0, part.getNumSamples());
        }
        for (int c = 0; c < 2; ++c)
            for (int i = 0; i < mix.getNumSamples(); ++i) mix.setSample (c, i, SynthEngine::safetyClip (mix.getSample (c, i) * master.load()));
        return mix;
    }

    template <typename F> void eachRack (F f) { for (auto& t : tracks) f (t->fx); for (auto& b : buses) f (b.fx); f (masterFx); }

    // Anything the plain mixdown doesn't know: chains, groups, sends.
    bool usesFx() const
    {
        bool any = ! masterFx.empty();
        for (int i = 0; i < count; ++i)
        {
            const auto& t = *tracks[(size_t) i];
            any |= ! t.fx.empty() || t.output >= 0;
            for (auto& s : t.sends) any |= s > 0.0f;
        }
        return any;
    }
    // before: as it arrives at its own effects, without them.
    // Offline with the very code that plays live: a copy of the song, run from 0. track / bus >= 0: that one alone, as it reaches the master.
    juce::AudioBuffer<float> bounce (double sampleRate, int track = -1, int bus = -1, bool before = false) const
    {
        auto s = std::make_unique<Song>();
        s->count = count.load(); s->bpm = bpm.load(); s->master = master.load(); s->metronome = false;
        s->onlyTrack = track; s->onlyBus = bus;
        double end = 0, tail = 0, busTail = 0;
        for (int i = 0; i < count; ++i)
        {
            const auto& a = *tracks[(size_t) i];
            auto& b = *s->tracks[(size_t) i];
            b.engine.params.copyFrom (a.engine.params);
            b.engine.setInstrument (a.engine.instrument());
            b.clip = a.clip;
            b.borrowed = &a.audio; // shortcut: audio assumed at sampleRate (= rate)
            b.mute = a.mute.load(); b.solo = a.solo.load(); b.output = a.output.load();
            for (size_t k = 0; k < a.sends.size(); ++k) b.sends[k] = a.sends[k].load();
            if (! before || i != track) b.fx.set (a.fx.chain());
            if (track >= 0 ? i != track : ! audible (i)) continue;
            end = juce::jmax (end, a.clip.getEndTime(), (double) a.audio.end() / sampleRate);
            tail = juce::jmax (tail, a.engine.params.release.load() + a.fx.tail (bpm));
        }
        for (size_t b = 0; b < buses.size(); ++b) { if (! before || (int) b != bus) s->buses[b].fx.set (buses[b].fx.chain()); s->buses[b].gain = buses[b].gain.load(); busTail = juce::jmax (busTail, buses[b].fx.tail (bpm)); }
        if (! before || track >= 0 || bus >= 0) s->masterFx.set (masterFx.chain());
        if (track < 0) tail += busTail + masterFx.tail (bpm);
        if (end <= 0) return { 2, 0 };
        s->prepare (sampleRate, 512);
        const int late = s->latency() - (track < 0 && bus < 0 ? 0 : s->masterFx.latency());
        const int total = (int) ((end + tail + 0.5) * sampleRate);
        juce::AudioBuffer<float> out (2, total), block (2, 512);
        const juce::MidiBuffer none;
        s->run = true;
        for (int p = 0; p < total + late; p += 512)
        {
            s->render (block, 0, 512, none, 0.0);
            for (int k = juce::jmax (0, late - p); k < 512 && p + k - late < total; ++k) for (int c = 0; c < 2; ++c) out.setSample (c, p + k - late, block.getSample (c, k));
        }
        return out;
    }

    // Every chain, group and send at once, for Undo.
    struct Mixer
    {
        std::array<Fx::Chain, maxTracks + busCount + 1> fx; // tracks, groups, master
        std::array<int, maxTracks> output {};
        std::array<std::array<float, busCount>, maxTracks> sends {};
        std::array<float, busCount> gain {};
        void retime (double factor) // the tempo changed: what is drawn stays on its bars
        {
            for (auto& c : fx) for (auto& s : c) { for (auto& l : s.lanes) for (auto& p : l.points) p.first *= factor; for (auto& p : s.spans) { p.first *= factor; p.second *= factor; } }
        }
    };
    Fx::Rack& rackAt (size_t i) { return i < maxTracks ? tracks[i]->fx : i < maxTracks + busCount ? buses[i - maxTracks].fx : masterFx; }
    Mixer mixer()
    {
        Mixer m;
        for (size_t i = 0; i < m.fx.size(); ++i) m.fx[i] = rackAt (i).chain();
        for (size_t i = 0; i < maxTracks; ++i) { m.output[i] = tracks[i]->output; for (size_t b = 0; b < busCount; ++b) m.sends[i][b] = tracks[i]->sends[b]; }
        for (size_t b = 0; b < busCount; ++b) m.gain[b] = buses[b].gain;
        return m;
    }
    void setMixer (const Mixer& m)
    {
        for (size_t i = 0; i < m.fx.size(); ++i) if (! m.fx[i].empty() || ! rackAt (i).empty()) rackAt (i).set (m.fx[i]);
        for (size_t i = 0; i < maxTracks; ++i) { tracks[i]->output = m.output[i]; for (size_t b = 0; b < busCount; ++b) tracks[i]->sends[b] = m.sends[i][b]; }
        for (size_t b = 0; b < busCount; ++b) buses[b].gain = m.gain[b];
    }

    int latency() const // samples the effects put between playing and hearing
    {
        int a = 0, b = 0;
        for (int i = 0; i < count; ++i) a = juce::jmax (a, tracks[(size_t) i]->fx.latency());
        for (auto& u : buses) b = juce::jmax (b, u.fx.latency());
        return a + b + masterFx.latency();
    }

    static constexpr int maxLate = 1 << 15; // samples of effects latency the song can line up
    std::array<Bus, busCount> buses;
    Fx::Rack masterFx;                      // before the master volume
    int onlyTrack = -1, onlyBus = -1;       // offline copies (bounce)
    const float* keyOf[maxTracks][2] {};    // audio thread: each track before its effects, this block
    juce::AudioBuffer<float> spare;
    Fx::Ring clickLate;

    std::array<std::unique_ptr<Track>, maxTracks> tracks;
    std::atomic<int> count { 1 }, selected { 0 }, recordTrack { -1 };
    std::atomic<double> bpm { 120.0 };
    std::atomic<bool> metronome { true };
    std::atomic<juce::int64> loopLen { 0 };     // samples; > 0 = the transport cycles over [0, loopLen) (loop recording)
    static constexpr int loopTakeMax = 8192;     // shortcut: events per loop take, more are dropped; raise if dense playing fills it
    struct LoopEvent { juce::int64 pos = 0; juce::uint8 data[3] {}; int size = 0; };
    std::vector<LoopEvent> loopTake = std::vector<LoopEvent> ((size_t) loopTakeMax); // written by the audio thread; GUI reads loopCount events once stopped
    std::atomic<int> loopCount { 0 };
    std::atomic<float> master { 1.0f };
    std::atomic<int> voiceTrack { -1 };          // >= 0: the mic is being recorded into voiceTake for this track
    juce::AudioBuffer<float> voiceTake { 1, 0 }; // allocated by the GUI before a voice take, never by the audio thread
    std::atomic<juce::int64> voiceEnd { 0 };     // samples of voiceTake written          // master volume 0..1, after the track sum (metronome included), before the master clip
    std::atomic<bool> run { false };
    std::atomic<juce::int64> startPos { 0 };    // where the transport starts, in samples (negative = count-in)
    std::atomic<double> songZeroWall { 0.0 };   // wall-clock time (MidiQueue::now) at which the song's 0 s is heard
    std::atomic<double> position { 0.0 };       // seconds, for the GUI's playhead
    std::atomic<float> peakLevel { 0.0f };      // master, before its safety clip
    std::atomic<juce::int64> limiterHits { 0 };
    std::atomic<bool> audioRunning { false };   // what the audio thread last did: the GUI waits for it before touching clips
    double rate = 48000.0;
    juce::int64 pos = 0;                         // audio thread
    juce::int64 loopBase = 0;                    // audio thread: samples of the loop passes already completed
    juce::SmoothedValue<float> masterSmoothed { 1.0f }; // audio thread
    int clickLeft = 0;
    double clickHz = 1000.0, clickPhase = 0.0;
};
