#pragma once
#include "Song.h"
#include "Presets.h"
#include "Patterns.h"

// Song file (.lmsong): {"format":"LocalMIDIStudio.song","version":1,"bpm","metronome","master","selected",
//   "tracks":[{"name":"<shown instead of the instrument's; optional>","sound":<preset JSON>,"instrument":"<.sfz path or empty>","mute","solo","events":[[seconds,b0,b1,b2],...],
//   "audio":"<song name>-trackN.wav" (recorded voice or dropped file, in the Audio folder next to the song; optional),
//   "regions":[[start,in,out,lo,hi],...] seconds: where each part sounds in the song, the part of the WAV heard, and
//   the extent of its original file in the WAV (-1 = the end). Songs from before regions: "audioStart","audioIn","audioOut"}],
//   A track's optional "autotune":[mode,key] (Autotune::Settings) is applied to "audio", which is always the original voice;
//   "autotuneNotes":[[from,to,note],...] are the notes chosen by hand, in seconds of the WAV.
//   "patterns":[{"name","bars","parts":[[[beats,b0,b1,b2],...] per track]}],"playlist":[[pattern,lane,bar],...]} (optional).
// With patterns, each track's "events" are the compiled playlist: an app without patterns still plays the song.
// A track's optional "fx" (Fx::toVar), "output" (1-4: a group instead of the master) and "sends" ([A,B,C,D], 0..1); the song's
// "buses":[{"gain","fx"} x4] and "masterFx".
// Files may be hand-edited: loading validates everything into a separate copy first, so a bad file never leaves a
// half-loaded song.
namespace SongFile
{
constexpr int version = 1;

// audioStem: the song file's name without extension; tracks with a voice then refer to "<audioStem>-trackN.wav".
inline juce::String audioName (const juce::String& audioStem, int track) { return audioStem + "-track" + juce::String (track + 1) + ".wav"; }

inline juce::Array<juce::var> eventsJson (const juce::MidiMessageSequence& seq)
{
    juce::Array<juce::var> events;
    for (auto* e : seq)
    {
        const auto& m = e->message;
        if (m.getRawDataSize() > 3 || m.isMetaEvent()) continue;
        juce::Array<juce::var> ev { m.getTimeStamp() };
        for (int k = 0; k < m.getRawDataSize(); ++k) ev.add ((int) m.getRawData()[k]);
        events.add (ev);
    }
    return events;
}

// patterns: the song's patterns, if it has any; its tracks' events are then the compiled playlist, whatever the clips hold now.
inline juce::String toJson (Song& song, const std::array<juce::File, Song::maxTracks>& instruments, bool notes = true, const juce::String& audioStem = {},
                            const Patterns::Set* patterns = nullptr)
{
    const bool pats = notes && patterns != nullptr && ! patterns->empty();
    juce::Array<juce::var> tracks;
    for (int i = 0; i < song.count; ++i)
    {
        auto& t = *song.tracks[(size_t) i];
        const auto events = ! notes ? juce::Array<juce::var>() : eventsJson (pats ? Patterns::compile (*patterns, i, song.beatSeconds()) : t.clip);
        auto* o = new juce::DynamicObject();
        if (notes && t.name.isNotEmpty()) o->setProperty ("name", t.name);
        o->setProperty ("sound", juce::JSON::parse (Presets::toJson (t.engine.params, "track " + juce::String (i + 1))));
        o->setProperty ("instrument", t.engine.instrument() != nullptr ? instruments[(size_t) i].getFullPathName() : juce::String());
        o->setProperty ("mute", t.mute.load());
        o->setProperty ("solo", t.solo.load());
        o->setProperty ("events", events);
        if (! t.fx.empty()) o->setProperty ("fx", Fx::toVar (t.fx.chain()));
        if (t.output >= 0) o->setProperty ("output", t.output + 1);
        if (std::any_of (t.sends.begin(), t.sends.end(), [] (auto& s) { return s > 0.0f; }))
        {
            juce::Array<juce::var> sends;
            for (auto& s : t.sends) sends.add (s.load());
            o->setProperty ("sends", sends);
        }
        if (t.audio.tune.mode > 0 || t.audio.tune.key > 0) o->setProperty ("autotune", juce::Array<juce::var> { t.audio.tune.mode, t.audio.tune.key });
        if (notes && ! t.audio.tune.fixed.empty())
        {
            juce::Array<juce::var> chosen;
            for (const auto& f : t.audio.tune.fixed) chosen.add (juce::Array<juce::var> { f.from, f.to, f.note });
            o->setProperty ("autotuneNotes", chosen);
        }
        if (notes && audioStem.isNotEmpty() && ! t.audio.empty())
        {
            o->setProperty ("audio", audioName (audioStem, i));
            juce::Array<juce::var> regions;
            for (int k = 0; k < t.audio.count; ++k)
            {
                const auto& r = t.audio.regions[(size_t) k];
                regions.add (juce::Array<juce::var> { (double) r.start.load() / song.rate, r.in.load() / song.rate, r.out.load() / song.rate, r.lo / song.rate, r.hi / song.rate });
            }
            o->setProperty ("regions", regions);
        }
        tracks.add (juce::var (o));
    }
    auto* root = new juce::DynamicObject();
    root->setProperty ("format", "LocalMIDIStudio.song");
    root->setProperty ("version", version);
    root->setProperty ("bpm", song.bpm.load());
    root->setProperty ("metronome", song.metronome.load());
    root->setProperty ("master", song.master.load());
    root->setProperty ("selected", song.selected.load());
    root->setProperty ("tracks", tracks);
    if (! song.masterFx.empty()) root->setProperty ("masterFx", Fx::toVar (song.masterFx.chain()));
    if (std::any_of (song.buses.begin(), song.buses.end(), [] (auto& b) { return ! b.fx.empty() || b.gain != 1.0f; }))
    {
        juce::Array<juce::var> buses;
        for (auto& b : song.buses)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("gain", b.gain.load());
            o->setProperty ("fx", Fx::toVar (b.fx.chain()));
            buses.add (juce::var (o));
        }
        root->setProperty ("buses", buses);
    }
    if (pats)
    {
        juce::Array<juce::var> list, playlist;
        for (const auto& p : patterns->patterns)
        {
            juce::Array<juce::var> parts;
            for (int i = 0; i < song.count; ++i) parts.add (eventsJson (p.parts[(size_t) i]));
            auto* o = new juce::DynamicObject();
            o->setProperty ("name", p.name);
            o->setProperty ("bars", p.bars);
            o->setProperty ("parts", parts);
            list.add (juce::var (o));
        }
        for (const auto& b : patterns->playlist) playlist.add (juce::Array<juce::var> { b.pattern, b.lane, b.bar });
        root->setProperty ("patterns", list);
        root->setProperty ("playlist", playlist);
    }
    return juce::JSON::toString (juce::var (root));
}

struct Loaded // a fully validated song, applied by the caller while the transport is stopped
{
    struct Track { SynthParams params; juce::MidiMessageSequence clip; juce::String name, instrument, audio; std::vector<std::array<double, 5>> regions; Autotune::Settings tune; bool mute = false, solo = false; Fx::Chain fx; int output = -1; std::array<float, Song::busCount> sends {}; };
    std::vector<std::unique_ptr<Track>> tracks;
    Patterns::Set patterns; // empty: a song without patterns
    double bpm = 120.0;
    bool metronome = true;
    float master = 1.0f;
    int selected = 0;
    Fx::Chain masterFx;
    std::array<Fx::Chain, Song::busCount> busFx;
    std::array<float, Song::busCount> busGain { 1, 1, 1, 1 };
};

// A loaded track's audio file, already read, with its regions. Transport stopped.
inline void placeAudio (AudioClip& a, const Loaded::Track& src, const juce::AudioBuffer<float>& pool, double rate)
{
    a.append (pool);
    const int len = pool.getNumSamples();
    auto smp = [&] (double sec) { return sec < 0.0 ? len : (int) juce::jmin<juce::int64> (len, std::llround (sec * rate)); }; // -1: the end
    for (const auto& r : src.regions) a.addRegion (std::llround (r[0] * rate), smp (r[1]), smp (r[2]), smp (r[3]), smp (r[4]));
}

// Every chain, group and send of a loaded song into the one that plays.
inline void applyFx (const Loaded& l, Song& song)
{
    for (size_t i = 0; i < song.tracks.size(); ++i)
    {
        auto& t = *song.tracks[i];
        const auto* src = i < l.tracks.size() ? l.tracks[i].get() : nullptr;
        t.fx.set (src != nullptr ? src->fx : Fx::Chain());
        t.fx.compare = false;
        t.output = src != nullptr ? src->output : -1;
        for (size_t b = 0; b < t.sends.size(); ++b) t.sends[b] = src != nullptr ? src->sends[b] : 0.0f;
    }
    for (size_t b = 0; b < song.buses.size(); ++b) { song.buses[b].fx.set (l.busFx[b]); song.buses[b].fx.compare = false; song.buses[b].gain = l.busGain[b]; }
    song.masterFx.set (l.masterFx);
    song.masterFx.compare = false;
}

// [[time,b0,b1,b2],...] -> seq. Returns an error message (empty on success).
inline juce::String readEvents (const juce::var& events, juce::MidiMessageSequence& seq)
{
    if (const auto* list = events.getArray())
        for (const auto& ev : *list)
        {
            const auto* a = ev.getArray();
            if (a == nullptr || a->size() < 2 || a->size() > 4) return "malformed event";
            const double time = (*a)[0];
            juce::uint8 bytes[3] {};
            for (int k = 1; k < a->size(); ++k)
            {
                const int b = (*a)[k];
                if (b < 0 || b > 255) return "byte out of range";
                bytes[k - 1] = (juce::uint8) b;
            }
            const int size = a->size() - 1;
            const bool channelMessage = bytes[0] >= 0x80 && bytes[0] <= 0xEF;
            const int expected = (bytes[0] & 0xF0) == 0xC0 || (bytes[0] & 0xF0) == 0xD0 ? 2 : 3;
            if (! std::isfinite (time) || time < 0.0 || time > 24 * 3600.0 || ! channelMessage || size != expected
                || bytes[1] > 127 || bytes[2] > 127)
                return "invalid event";
            seq.addEvent (juce::MidiMessage (bytes, size, time));
        }
    seq.updateMatchedPairs();
    return {};
}

// Returns an error message (empty on success).
inline juce::String parse (const juce::String& text, Loaded& out)
{
    const auto root = juce::JSON::parse (text);
    if (root["format"].toString() != "LocalMIDIStudio.song") return "not a Local MIDI Studio song";
    const int v = root["version"];
    if (v < 1 || v > version) return "song version " + root["version"].toString() + " is not supported";
    const auto* tracks = root["tracks"].getArray();
    if (tracks == nullptr || tracks->isEmpty()) return "the song has no tracks";
    if (tracks->size() > Song::maxTracks) return "the song has " + juce::String (tracks->size()) + " tracks (max " + juce::String (Song::maxTracks) + ")";
    out.bpm = juce::jlimit (30.0, 300.0, root.getProperty ("bpm", 120.0).operator double());
    out.metronome = root.getProperty ("metronome", true);
    out.master = juce::jlimit (0.0f, 1.0f, (float) root.getProperty ("master", 1.0).operator double()); // older songs: full
    out.selected = juce::jlimit (0, tracks->size() - 1, (int) root.getProperty ("selected", 0));
    for (int i = 0; i < tracks->size(); ++i)
    {
        const auto& tv = (*tracks)[i];
        auto t = std::make_unique<Loaded::Track>();
        juce::String name;
        if (tv["sound"].isObject())
            if (const auto e = Presets::fromJson (juce::JSON::toString (tv["sound"]), t->params, name); e.isNotEmpty())
                return "track " + juce::String (i + 1) + ": " + e;
        t->name = tv["name"].toString().substring (0, 40);
        t->instrument = tv["instrument"].toString();
        t->mute = tv["mute"];
        t->solo = tv["solo"];
        if (tv.hasProperty ("fx"))
            if (const auto e = Fx::fromVar (tv["fx"], t->fx, Song::maxTracks); e.isNotEmpty()) return "track " + juce::String (i + 1) + ": " + e;
        t->output = juce::jlimit (0, Song::busCount, (int) tv.getProperty ("output", 0)) - 1;
        if (const auto* s = tv["sends"].getArray())
            for (int b = 0; b < juce::jmin (Song::busCount, s->size()); ++b)
                if (const double x = (*s)[b]; std::isfinite (x)) t->sends[(size_t) b] = (float) juce::jlimit (0.0, 1.0, x);
        t->audio = tv["audio"].toString();
        if (t->audio.isNotEmpty() && (juce::File::createLegalFileName (t->audio) != t->audio || ! t->audio.endsWithIgnoreCase (".wav")))
            return "track " + juce::String (i + 1) + ": audio must be a .wav file name next to the song"; // no paths: a song can't point elsewhere
        if (tv.hasProperty ("autotune"))
        {
            const auto* a = tv["autotune"].getArray();
            if (a == nullptr || a->size() != 2) return "track " + juce::String (i + 1) + ": malformed autotune";
            t->tune.mode = (*a)[0];
            t->tune.key = (*a)[1];
            if (t->tune.mode < 0 || t->tune.mode >= Autotune::modeNames.size() || t->tune.key < 0 || t->tune.key >= Autotune::keys)
                return "track " + juce::String (i + 1) + ": invalid autotune";
        }
        if (const auto* chosen = tv["autotuneNotes"].getArray())
            for (const auto& fv : *chosen)
            {
                const auto* a = fv.getArray();
                if (a == nullptr || a->size() != 3) return "track " + juce::String (i + 1) + ": malformed autotune note";
                const Autotune::Fixed f { (*a)[0], (*a)[1], (*a)[2] };
                if (! (f.from >= 0.0 && f.from < f.to && f.to <= 24 * 3600.0) || f.note < 0 || f.note > 127) return "track " + juce::String (i + 1) + ": invalid autotune note";
                t->tune.setNote (f.from, f.to, f.note); // sorts them, and overlaps can't get in
            }
        if (const auto* regions = tv["regions"].getArray())
        {
            if (regions->size() > AudioClip::maxRegions) return "track " + juce::String (i + 1) + ": more than " + juce::String (AudioClip::maxRegions) + " audio regions";
            for (const auto& rv : *regions)
            {
                const auto* a = rv.getArray();
                if (a == nullptr || a->size() != 5) return "track " + juce::String (i + 1) + ": malformed audio region";
                t->regions.push_back ({ (*a)[0], (*a)[1], (*a)[2], (*a)[3], (*a)[4] });
            }
        }
        else if (t->audio.isNotEmpty()) // older songs: one region, by default the whole file from 0 s
            t->regions.push_back ({ tv.getProperty ("audioStart", 0.0), tv.getProperty ("audioIn", 0.0), tv.getProperty ("audioOut", -1.0), 0.0, -1.0 });
        for (const auto& r : t->regions)
            for (int k = 0; k < 5; ++k) // start, in, lo >= 0; out and hi may be -1 (the end)
                if (! std::isfinite (r[(size_t) k]) || r[(size_t) k] > 24 * 3600.0 || r[(size_t) k] < ((k == 2 || k == 4) && r[(size_t) k] == -1.0 ? -1.0 : 0.0))
                    return "track " + juce::String (i + 1) + ": invalid audio position";
        if (const auto e = readEvents (tv["events"], t->clip); e.isNotEmpty()) return "track " + juce::String (i + 1) + ": " + e;
        out.tracks.push_back (std::move (t));
    }
    if (root.hasProperty ("masterFx"))
        if (const auto e = Fx::fromVar (root["masterFx"], out.masterFx, Song::maxTracks); e.isNotEmpty()) return "master: " + e;
    if (const auto* buses = root["buses"].getArray())
        for (int b = 0; b < juce::jmin (Song::busCount, buses->size()); ++b)
        {
            const auto where = "group " + juce::String::charToString ('A' + b) + ": ";
            if (const auto e = Fx::fromVar ((*buses)[b]["fx"], out.busFx[(size_t) b], Song::maxTracks); e.isNotEmpty()) return where + e;
            const double g = (*buses)[b].getProperty ("gain", 1.0);
            if (! std::isfinite (g)) return where + "invalid gain";
            out.busGain[(size_t) b] = (float) juce::jlimit (0.0, 2.0, g);
        }
    if (const auto* list = root["patterns"].getArray())
    {
        for (const auto& pv : *list)
        {
            Patterns::Pattern p;
            const auto where = "pattern " + juce::String (out.patterns.patterns.size() + 1);
            p.name = pv["name"].toString();
            p.bars = pv.getProperty ("bars", 0);
            if (p.bars < 1 || p.bars > Patterns::maxBars) return where + ": length out of range";
            const auto* parts = pv["parts"].getArray();
            if (parts == nullptr || parts->size() > tracks->size()) return where + ": malformed parts";
            for (int i = 0; i < parts->size(); ++i)
                if (const auto e = readEvents ((*parts)[i], p.parts[(size_t) i]); e.isNotEmpty()) return where + ", track " + juce::String (i + 1) + ": " + e;
            out.patterns.patterns.push_back (std::move (p));
        }
        if (const auto* playlist = root["playlist"].getArray())
            for (const auto& bv : *playlist)
            {
                const auto* a = bv.getArray();
                if (a == nullptr || a->size() != 3) return "malformed playlist block";
                const Patterns::Block b { (*a)[0], (*a)[1], (*a)[2] };
                if (b.pattern < 0 || b.pattern >= (int) out.patterns.patterns.size() || b.lane < 0 || b.lane >= Patterns::lanes
                    || b.bar < 0 || b.bar >= Patterns::maxBars)
                    return "invalid playlist block";
                out.patterns.playlist.push_back (b);
            }
    }
    return {};
}
} // namespace SongFile
