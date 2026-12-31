#pragma once
#include "FxDsp.h"
#include <atomic>
#include <functional>
#include <map>

// The effects engine: one registry (types), one description of a chain (Slot, Chain, JSON) and one player (Rack), the same for a
// track, a group, the master, a file on disk and an agent. A new effect is a Device in FxDsp.h plus one entry in types(): menus,
// knobs, graphs, automation, presets, song files, the command line and the tests take it from there. See docs/EFFECTS.md.
namespace Fx
{
inline juce::String operator""_fx (const char* s, std::size_t n) { return juce::String::fromUTF8 (s, (int) n); }

constexpr int maxParams = 10, maxSlots = 12, mixAt = maxParams, gainAt = maxParams + 1, values = maxParams + 2; // mix and gain are automated like a parameter

struct Param
{
    juce::String id, name, unit;
    float lo, hi, def, mid = 0;  // mid: the value at half the knob's turn, 0: the middle
    juce::StringArray choices {}; // not empty: a list, its value is the index
    float skew() const { return mid > 0 ? std::log (0.5f) / std::log ((mid - lo) / (hi - lo)) : 1.0f; }
    float turn (float v) const { return std::pow (juce::jlimit (0.0f, 1.0f, (v - lo) / (hi - lo)), skew()); } // value -> 0..1
    float value (float t) const { return lo + (hi - lo) * std::pow (juce::jlimit (0.0f, 1.0f, t), 1.0f / skew()); }
};

enum class Graph { response, dynamics, time, pitch };

struct Type
{
    juce::String id, name, what, how, good, limits, measure; // measure: how to tell whether it did its job
    Graph graph;
    bool adds;            // adds sound to the dry one (echo, room): mix at half keeps the dry whole
    float mix;            // default dry/wet, 0..1
    std::vector<Param> params;
    std::function<std::unique_ptr<Device>()> make;
    std::function<double (const float*, double bpm)> tail = [] (const float*, double) { return 0.0; }; // seconds it goes on after the sound
};

inline const Param& mixParam()  { static const Param p { "mix", "Miscela", "%", 0, 100, 100 }; return p; }
inline const Param& gainParam() { static const Param p { "gain", "Uscita", "dB", -24, 24, 0 }; return p; }

inline const std::vector<Type>& types()
{
    static const auto notes = juce::StringArray { "Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si" };
    static const std::vector<Type> all = []
    {
        std::vector<Type> t;
        t.push_back ({ "autopitch", "Intonazione", "Porta la voce sulle note della scala mentre suona, da naturale a robotica, e aggiunge voci in armonia.",
                       "YIN ogni 5 ms, nota della scala con isteresi, TD-PSOLA in tempo reale: durata e timbro restano.",
                       "voci e strumenti che suonano una nota alla volta", "accordi e batteria passano quasi intatti: non hanno una sola nota. Ritardo 50 ms, compensato nel brano ma non sotto le dita.",
                       "centesimi di scarto dalla nota, prima e dopo", Graph::pitch, false, 100,
                       { { "mode", "Modo", "", 0, 5, 0, 0, { "Classico", "Duetto", "Grande armonia", "Naturale", "Terza", "Chip" } }, { "key", "Tonalità"_fx, "", 0, 11, 0, 0, notes },
                         { "scale", "Scala", "", 0, 5, 1, 0, { "Ogni nota", "Maggiore", "Minore", "Pentatonica magg.", "Pentatonica min.", "Blues" } },
                         { "amount", "Intensità"_fx, "%", 0, 100, 88 }, { "voices", "Voci in più"_fx, "", 0, 1, 0.5f } }, [] { return std::make_unique<AutoPitch>(); } });
        {
            Type g { "graphiceq", "Equalizzatore grafico", "Alza o abbassa nove zone di frequenza.", "nove campane RBJ a un'ottava, più strette quanto più spingono."_fx, "qualsiasi suono", "a fase minima: sposta la fase dove agisce.",
                     "dB per banda, prima e dopo", Graph::response, false, 100, {}, [] { return std::make_unique<GraphicEq>(); } };
            for (auto* hz : { "63", "125", "250", "500", "1k", "2k", "4k", "8k", "16k" }) g.params.push_back ({ "hz" + juce::String (hz), hz, "dB", -15, 15, 0 });
            t.push_back (g);
        }
        t.push_back ({ "eq3", "Equalizzatore a 3 bande", "Bassi, medi e alti, con la frequenza dei medi e un taglio sotto.", "scaffale basso 160 Hz, campana mobile, scaffale alto 5 kHz, passa-alto 12 dB/ottava (RBJ).", "qualsiasi suono; il taglio toglie rimbombo alle voci",
                       "a fase minima.", "dB per banda, prima e dopo", Graph::response, false, 100,
                       { { "low", "Bassi", "dB", -18, 18, 0 }, { "mid", "Medi", "dB", -18, 18, 0 }, { "high", "Alti", "dB", -18, 18, 0 }, { "midHz", "Medi a", "Hz", 200, 6000, 1000, 1000 }, { "cut", "Taglia sotto", "Hz", 20, 500, 20, 100 } },
                       [] { return std::make_unique<EqThree>(); } });
        t.push_back ({ "compressor", "Compressore", "Abbassa i momenti più forti: il suono resta più costante. Può obbedire a un'altra traccia (sidechain)."_fx, "feed-forward in dB, ginocchio 6 dB, rilevatore disaccoppiato (Giannoulis 2012), canali legati.",
                       "voci, basso, batteria, master", "senza anticipo (lookahead): i primi istanti di un colpo passano.", "dB tolti; differenza tra momenti forti e piani", Graph::dynamics, false, 100,
                       { { "threshold", "Soglia", "dB", -60, 0, -20 }, { "ratio", "Rapporto", ":1", 1, 20, 4, 4 }, { "attack", "Attacco", "ms", 0.1f, 100, 5, 10 }, { "release", "Rilascio", "ms", 10, 1000, 100, 150 }, { "makeup", "Recupero", "dB", 0, 24, 0 } },
                       [] { return std::make_unique<Compressor>(); } });
        t.push_back ({ "tape", "Nastro", "Calore, saturazione e instabilità di un registratore a nastro."_fx, "pre-enfasi, tanh asimmetrica a 4x, gobba della testina, perdita degli acuti, wow 0,71 Hz e flutter 8,3 Hz.", "voci, batteria, basso, master, tastiere",
                       "la curva non ha isteresi magnetica.", "armoniche aggiunte (THD), aliasing, livello", Graph::response, false, 100,
                       { { "drive", "Spinta", "dB", 0, 30, 8 }, { "speed", "Velocità"_fx, "", 0, 2, 1, 0, { "9,5 cm/s", "19 cm/s", "38 cm/s" } }, { "wow", "Oscillazione", "%", 0, 100, 10 }, { "hiss", "Fruscio", "%", 0, 100, 0 }, { "age", "Usura", "%", 0, 100, 15 } },
                       [] { return std::make_unique<Tape>(); } });
        t.push_back ({ "exciter", "Eccitatore", "Aggiunge brillantezza creando armoniche che nella registrazione non ci sono.", "passa-alto, curva non lineare a 4x, di nuovo passa-alto: si aggiungono solo le armoniche.", "voci spente, chitarre, piatti, mix scuri",
                       "su suoni già brillanti rende aspre le esse."_fx, "energia sopra la frequenza scelta, prima e dopo", Graph::response, false, 100,
                       { { "hz", "Da", "Hz", 1000, 10000, 3000, 3000 }, { "drive", "Spinta", "dB", 0, 36, 18 }, { "colour", "Pari / dispari", "%", 0, 100, 35 }, { "amount", "Quantità"_fx, "%", 0, 100, 40 } }, [] { return std::make_unique<Exciter>(); } });
        t.push_back ({ "reverb", "Riverbero da studio", "Mette il suono in una stanza.", "quattro passa-tutto e una rete di otto ritardi (Hadamard) modulati, con decadimento esatto.", "voci, rullante, tastiere, canale di mandata", "stanza inventata, non misurata da un luogo vero.",
                       "tempo di decadimento (T60), larghezza stereo", Graph::time, true, 22,
                       { { "size", "Grandezza", "%", 0, 100, 45 }, { "decay", "Durata", "s", 0.2f, 12, 1.6f, 2 }, { "tone", "Luce", "Hz", 1000, 18000, 7000, 5000 }, { "before", "Anticipo", "ms", 0, 200, 18, 40 }, { "width", "Larghezza", "%", 0, 100, 100 }, { "cut", "Taglia sotto", "Hz", 20, 800, 180, 150 } },
                       [] { return std::make_unique<StudioReverb>(); }, [] (const float* p, double) { return (double) p[1] + 0.3; } });
        t.push_back ({ "delay", "Eco ritmico", "Ripetizioni a tempo con il brano, anche sincopate o da un lato all'altro.", "linea di ritardo stereo con più letture per giro e filtri nel ritorno."_fx, "voci, melodie, percussioni", "ritardo massimo 4 s.", "distanza tra le ripetizioni e quanto calano", Graph::time, true, 18,
                       { { "division", "Tempo", "", 0, 11, 5, 0, { "Libero (ms)", "1/32", "1/16", "1/8 terzina", "1/16 puntato", "1/8", "1/4 terzina", "1/8 puntato", "1/4", "1/4 puntato", "1/2", "1 battuta" } }, { "ms", "Libero", "ms", 5, 2000, 300, 300 },
                         { "feedback", "Ritorno", "%", 0, 98, 35 }, { "pattern", "Disegno", "", 0, 4, 1, 0, { "Dritto", "Ping-pong", "Sincopato", "Galoppo", "Terzine" } }, { "lowHz", "Taglia sotto", "Hz", 20, 1000, 200, 200 }, { "highHz", "Taglia sopra", "Hz", 1000, 18000, 6000, 5000 },
                         { "width", "Larghezza", "%", 0, 100, 80 }, { "wobble", "Oscillazione", "%", 0, 100, 10 }, { "duck", "Fai spazio", "%", 0, 100, 25 } },
                       [] { return std::make_unique<RhythmDelay>(); },
                       [] (const float* p, double bpm) { const double f = p[2] / 100.0, n = f < 0.01 ? 1.0 : 1.0 + std::log (0.001) / std::log (f); return juce::jmin (20.0, n * RhythmDelay::seconds (p, bpm)); } });
        return t;
    }();
    return all;
}
inline int typeIndex (const juce::String& id) { for (size_t i = 0; i < types().size(); ++i) if (types()[i].id == id) return (int) i; return -1; }

// ---------------------------------------------------------------- a chain, described: what the GUI edits, files keep and agents write

inline const juce::StringArray sources { "sine", "triangle", "square", "random", "envelope" };
struct Mod { int param = 0, source = 0; float rate = 1.0f, depth = 0.2f; };                      // rate: Hz (envelope: unused); depth: part of the knob's turn, -1..1
struct Lane { int param = 0; std::vector<std::pair<double, float>> points; };                    // seconds of the song and values, by time

struct Slot
{
    int type = 0, uid = 0;      // uid: which one it is while the app runs, so moving it keeps its sound going
    bool on = true, level = false, parallel = false; // level: as loud out as in; parallel: hears what the slot before hears, and adds to it
    int key = -1;               // sidechain: a track, -1: itself
    std::array<float, values> v {};
    std::vector<Mod> mods;
    std::vector<Lane> lanes;
    std::vector<std::pair<double, double>> spans; // seconds of the song where it works; empty: everywhere
};
using Chain = std::vector<Slot>;

inline int nextUid() { static std::atomic<int> n { 0 }; return ++n; }
inline Slot newSlot (int type)
{
    Slot s;
    s.type = type; s.uid = nextUid();
    const auto& t = types()[(size_t) type];
    for (size_t k = 0; k < t.params.size(); ++k) s.v[k] = t.params[k].def;
    s.v[mixAt] = t.mix;
    return s;
}
inline const Param& paramOf (int type, int k) { return k == mixAt ? mixParam() : k == gainAt ? gainParam() : types()[(size_t) type].params[(size_t) k]; }
inline int paramIndex (int type, const juce::String& id)
{
    if (id == "mix") return mixAt;
    if (id == "gain") return gainAt;
    const auto& p = types()[(size_t) type].params;
    for (size_t k = 0; k < p.size(); ++k) if (p[k].id == id) return (int) k;
    return -1;
}

inline juce::var toVar (const Chain& c)
{
    juce::Array<juce::var> out;
    for (const auto& s : c)
    {
        const auto& t = types()[(size_t) s.type];
        auto* o = new juce::DynamicObject();
        auto* p = new juce::DynamicObject();
        o->setProperty ("fx", t.id);
        o->setProperty ("on", s.on);
        for (size_t k = 0; k < t.params.size(); ++k) p->setProperty (t.params[k].id, s.v[k]);
        p->setProperty ("mix", s.v[mixAt]); p->setProperty ("gain", s.v[gainAt]);
        o->setProperty ("params", juce::var (p));
        if (s.level) o->setProperty ("level", true);
        if (s.parallel) o->setProperty ("parallel", true);
        if (s.key >= 0) o->setProperty ("sidechain", s.key + 1); // as numbered on screen
        juce::Array<juce::var> mods, lanes, spans;
        for (const auto& m : s.mods)
        {
            auto* q = new juce::DynamicObject();
            q->setProperty ("param", paramOf (s.type, m.param).id); q->setProperty ("source", sources[m.source]); q->setProperty ("rate", m.rate); q->setProperty ("depth", m.depth);
            mods.add (juce::var (q));
        }
        for (const auto& l : s.lanes)
        {
            auto* q = new juce::DynamicObject();
            juce::Array<juce::var> pts;
            for (auto [at, v] : l.points) pts.add (juce::Array<juce::var> { at, v });
            q->setProperty ("param", paramOf (s.type, l.param).id); q->setProperty ("points", pts);
            lanes.add (juce::var (q));
        }
        for (auto [a, b] : s.spans) spans.add (juce::Array<juce::var> { a, b });
        if (! mods.isEmpty()) o->setProperty ("mods", mods);
        if (! lanes.isEmpty()) o->setProperty ("automation", lanes);
        if (! spans.isEmpty()) o->setProperty ("spans", spans);
        out.add (juce::var (o));
    }
    return out;
}

// Checks everything: the text may come from a hand-edited file or from an agent. Values out of range are brought inside, a wrong name is an error.
inline juce::String fromVar (const juce::var& v, Chain& out, int maxTracks = 16)
{
    const auto* list = v.getArray();
    if (list == nullptr) return "effects: a list is expected";
    if (list->size() > maxSlots) return "effects: more than " + juce::String (maxSlots) + " in a chain";
    auto number = [] (const juce::var& x) { return x.isInt() || x.isInt64() || x.isDouble() ? (double) x : std::nan (""); };
    Chain c;
    for (const auto& sv : *list)
    {
        const auto id = sv["fx"].toString();
        const int type = typeIndex (id);
        if (type < 0) return "unknown effect \"" + id + "\"";
        auto s = newSlot (type);
        s.on = sv.getProperty ("on", true); s.level = sv["level"]; s.parallel = sv["parallel"];
        if (sv.hasProperty ("sidechain")) { s.key = (int) sv["sidechain"] - 1; if (s.key < 0 || s.key >= maxTracks) return id + ": sidechain is a track number"; }
        if (auto* p = sv["params"].getDynamicObject())
            for (const auto& q : p->getProperties())
            {
                const int k = paramIndex (type, q.name.toString());
                if (k < 0) return id + ": unknown parameter \"" + q.name.toString() + "\"";
                const double x = number (q.value);
                if (! std::isfinite (x)) return id + ": " + q.name.toString() + " is not a number";
                s.v[(size_t) k] = juce::jlimit (paramOf (type, k).lo, paramOf (type, k).hi, (float) x);
            }
        if (const auto* mods = sv["mods"].getArray())
            for (const auto& m : *mods)
            {
                Mod q { paramIndex (type, m["param"].toString()), sources.indexOf (m["source"].toString()), (float) number (m.getProperty ("rate", 1.0)), (float) number (m.getProperty ("depth", 0.2)) };
                if (q.param < 0 || q.source < 0 || ! std::isfinite (q.rate) || ! std::isfinite (q.depth) || s.mods.size() >= 8) return id + ": invalid modulation";
                q.rate = juce::jlimit (0.01f, 20.0f, q.rate); q.depth = juce::jlimit (-1.0f, 1.0f, q.depth);
                s.mods.push_back (q);
            }
        if (const auto* lanes = sv["automation"].getArray())
            for (const auto& l : *lanes)
            {
                Lane q { paramIndex (type, l["param"].toString()), {} };
                const auto* pts = l["points"].getArray();
                if (q.param < 0 || pts == nullptr || pts->isEmpty()) return id + ": invalid automation";
                for (const auto& pt : *pts)
                {
                    const auto* a = pt.getArray();
                    if (a == nullptr || a->size() != 2 || ! (number ((*a)[0]) >= 0 && number ((*a)[0]) <= 24 * 3600.0) || ! std::isfinite (number ((*a)[1]))) return id + ": invalid automation point";
                    q.points.push_back ({ (double) (*a)[0], juce::jlimit (paramOf (type, q.param).lo, paramOf (type, q.param).hi, (float) (double) (*a)[1]) });
                }
                std::stable_sort (q.points.begin(), q.points.end(), [] (auto& a, auto& b) { return a.first < b.first; });
                s.lanes.push_back (std::move (q));
            }
        if (const auto* spans = sv["spans"].getArray())
            for (const auto& p : *spans)
            {
                const auto* a = p.getArray();
                if (a == nullptr || a->size() != 2 || ! (number ((*a)[0]) >= 0 && number ((*a)[1]) > number ((*a)[0]))) return id + ": invalid span";
                s.spans.push_back ({ (double) (*a)[0], (double) (*a)[1] });
            }
        c.push_back (std::move (s));
    }
    out = std::move (c);
    return {};
}

// A preset: {"format":"LocalMIDIStudio.fx","version":1,"name","slots":[...]}
inline juce::String presetJson (const Chain& c, const juce::String& name)
{
    auto* o = new juce::DynamicObject();
    o->setProperty ("format", "LocalMIDIStudio.fx"); o->setProperty ("version", 1); o->setProperty ("name", name); o->setProperty ("slots", toVar (c));
    return juce::JSON::toString (juce::var (o));
}
inline juce::String readPreset (const juce::String& text, Chain& out, juce::String& name)
{
    const auto v = juce::JSON::parse (text);
    if (v["format"].toString() != "LocalMIDIStudio.fx") return "not an effects preset";
    if ((int) v["version"] != 1) return "effects preset version " + v["version"].toString() + " is not supported";
    if (const auto e = fromVar (v["slots"], out); e.isNotEmpty()) return e;
    name = v["name"].toString();
    return {};
}

// Ready-made chains, to start from.
inline const std::vector<std::pair<juce::String, juce::String>>& factory()
{
    static const auto all = []
    {
        std::vector<std::pair<juce::String, juce::String>> v;
        auto add = [&v] (const juce::String& name, const char* slots) { Chain c; const auto e = fromVar (juce::JSON::parse (juce::String::fromUTF8 (slots)), c); jassert (e.isEmpty()); v.push_back ({ name, presetJson (c, name) }); };
        // Set by measuring a dry voice against a finished one.
        add ("Voce moderna", R"([{"fx":"autopitch","params":{"amount":88,"scale":0}},{"fx":"eq3","params":{"low":-5,"mid":2,"high":6,"cut":80}},{"fx":"compressor","params":{"threshold":-26,"ratio":4,"attack":4,"release":90,"makeup":8}},
            {"fx":"tape","params":{"drive":9,"wow":8,"age":5}},{"fx":"exciter","params":{"hz":3500,"drive":24,"amount":70}},{"fx":"reverb","params":{"decay":1.4,"mix":8,"width":50}},{"fx":"delay","params":{"division":5,"pattern":2,"feedback":30,"width":50,"mix":5}}])");
        add ("Voce naturale", R"([{"fx":"autopitch","params":{"mode":3,"amount":45,"scale":0}},{"fx":"eq3","params":{"low":-2,"high":3,"cut":80}},{"fx":"compressor","params":{"threshold":-24,"ratio":2.5,"attack":12,"release":140,"makeup":3}},{"fx":"reverb","params":{"size":30,"decay":0.9,"mix":10}}])");
        add ("Batteria compatta (parallelo)", R"([{"fx":"compressor","params":{"threshold":-14,"ratio":2,"attack":20,"release":80}},{"fx":"compressor","parallel":true,"params":{"threshold":-38,"ratio":12,"attack":1,"release":120,"makeup":14,"mix":35}},{"fx":"tape","params":{"drive":6,"wow":0},"level":true}])");
        add ("Basso saldo", R"([{"fx":"eq3","params":{"low":2,"mid":-3,"midHz":350,"cut":35}},{"fx":"compressor","params":{"threshold":-24,"ratio":5,"attack":12,"release":120,"makeup":4}},{"fx":"tape","params":{"drive":10,"wow":0,"speed":0},"level":true}])");
        add ("Sala (per un gruppo di mandata)", R"([{"fx":"reverb","params":{"size":60,"decay":2.4,"before":25,"mix":100}},{"fx":"eq3","params":{"low":-6,"high":-2,"cut":200}}])");
        add ("Eco sincopato (per un gruppo di mandata)", R"([{"fx":"delay","params":{"division":8,"pattern":2,"feedback":45,"mix":100}},{"fx":"reverb","params":{"decay":1.2,"mix":15}}])");
        add ("Master delicato", R"([{"fx":"eq3","params":{"high":1.5,"cut":25}},{"fx":"compressor","params":{"threshold":-16,"ratio":1.8,"attack":30,"release":200,"makeup":1.5}},{"fx":"tape","params":{"drive":3,"wow":0,"speed":2,"age":0},"level":true}])");
        return v;
    }();
    return all;
}

// What an agent needs to choose and set an effect without looking at the window. cpu: per cent of one core, measured by the caller; < 0: not measured.
inline juce::var registry (const std::function<double (int)>& cpu = {}, double rate = 48000.0)
{
    juce::Array<juce::var> list;
    for (size_t i = 0; i < types().size(); ++i)
    {
        const auto& t = types()[i];
        auto dev = t.make();
        dev->prepare (rate);
        auto* o = new juce::DynamicObject();
        for (auto [k, v] : { std::pair { "id", t.id }, { "name", t.name }, { "what", t.what }, { "how", t.how }, { "goodFor", t.good }, { "limits", t.limits }, { "measure", t.measure } }) o->setProperty (k, v);
        o->setProperty ("worksOn", juce::Array<juce::var> { "selection", "track", "group", "send/return", "master", "audio file" });
        o->setProperty ("latencyMs", dev->latency() * 1000.0 / rate);
        if (cpu) o->setProperty ("cpuPercentOfOneCore", cpu ((int) i));
        juce::Array<juce::var> params;
        auto add = [&] (const Param& p, float def)
        {
            auto* q = new juce::DynamicObject();
            q->setProperty ("id", p.id); q->setProperty ("name", p.name); q->setProperty ("unit", p.unit); q->setProperty ("min", p.lo); q->setProperty ("max", p.hi); q->setProperty ("default", def);
            if (! p.choices.isEmpty()) { juce::Array<juce::var> c; for (auto& x : p.choices) c.add (x); q->setProperty ("choices", c); }
            params.add (juce::var (q));
        };
        for (const auto& p : t.params) add (p, p.def);
        add (mixParam(), t.mix); add (gainParam(), 0);
        o->setProperty ("params", params);
        list.add (juce::var (o));
    }
    return list;
}

// ---------------------------------------------------------------- the player

struct Moment // of the song, for the block about to be processed
{
    double bpm = 120.0, time = 0.0, loop = 0.0; // seconds; loop > 0: the time starts again at 0 there
    bool again = false;                         // a loop pass after the first: a time before 0 is the end of the one before
    bool running = false;                       // false: the LFOs go on by themselves
    const float* const (*keys)[2] = nullptr;    // every track before its effects, for sidechains; may be null
    int keyLate = 0;                            // samples this chain's sound is already behind those
};

struct Scope // the last samples before and after a slot, for the GUI's spectrum
{
    static constexpr int size = 4096;
    std::array<std::atomic<float>, size> in {}, out {};
    std::atomic<int> uid { 0 }, w { 0 };
    void put (const float* a, const float* b, int n, bool before)
    {
        auto& to = before ? in : out;
        const int at = w.load (std::memory_order_relaxed);
        for (int i = 0; i < n; ++i) to[(size_t) ((at + i) & (size - 1))].store (0.5f * (a[i] + b[i]), std::memory_order_relaxed);
        if (! before) w.store ((at + n) & (size - 1), std::memory_order_release);
    }
};

// Plays a chain. The GUI thread calls set / the knobs, the audio thread process; neither waits for the other. A changed order or a
// new slot is a new plan, published by pointer: the old one fades out in its last block and the new one fades in.
class Rack
{
public:
    void prepare (double r) // no audio running
    {
        rate = r;
        const auto keep = chain();
        plans.clear(); units.clear();
        next = nullptr; playing = nullptr;
        for (auto& o : original) o = {}; // made with the first effect
        before.prepare (rate); after.prepare (rate);
        fadeIn = false; free = 0; heardOriginal = 0;
        if (! keep.empty()) set (keep);
        else { late = 0; keyTracks = 0; }
    }

    // GUI thread. Slots with a uid already playing keep their sound (tails, filters); the others start from silence.
    void set (Chain c)
    {
        if ((int) c.size() > maxSlots) c.resize ((size_t) maxSlots);
        if (! c.empty() && original[0].size == 0) for (auto& o : original) o.prepare (maxLate + grid * 2); // the audio thread doesn't look at it before the plan below
        auto plan = std::make_unique<Plan>();
        std::map<int, std::shared_ptr<Unit>> used;
        int total = 0;
        unsigned mask = 0;
        for (size_t i = 0; i < c.size();)
        {
            size_t e = i + 1;
            while (e < c.size() && c[e].parallel) ++e; // i and the slots beside it
            int most = 0;
            for (size_t k = i; k < e; ++k)
            {
                auto& s = c[k];
                if (s.uid == 0 || used.count (s.uid) != 0) s.uid = nextUid();
                auto it = units.find (s.uid);
                auto u = it != units.end() && it->second->keyed == (s.key >= 0) ? it->second : std::make_shared<Unit> (s.type, rate, s.key >= 0);
                for (size_t q = 0; q < s.v.size(); ++q) u->v[q] = s.v[q];
                u->on = s.on;
                used[s.uid] = u;
                most = juce::jmax (most, u->latency);
                if (s.key >= 0) mask |= 1u << s.key;
                plan->nodes.push_back ({ s, u, total, 0, k == i });
            }
            for (size_t k = i; k < e; ++k) plan->nodes[k].pad = most - plan->nodes[k].unit->latency;
            total += most;
            i = e;
        }
        plan->latency = juce::jmin (total, maxLate);
        units = std::move (used);
        late = plan->latency; keyTracks = mask;
        next = plan.get();
        plans.push_back (std::move (plan));
        plans.erase (std::remove_if (plans.begin(), plans.end(), [this] (auto& p) { return p.get() != next.load() && p.get() != playing.load(); }), plans.end());
    }

    Chain chain() const // GUI thread: as it is now, knobs included
    {
        Chain c;
        if (const auto* p = next.load())
            for (const auto& n : p->nodes)
            {
                c.push_back (n.slot);
                for (size_t k = 0; k < values; ++k) c.back().v[k] = n.unit->v[k];
                c.back().on = n.unit->on;
            }
        return c;
    }

    bool empty() const { const auto* p = next.load(); return p == nullptr || p->nodes.empty(); }
    int size() const { const auto* p = next.load(); return p == nullptr ? 0 : (int) p->nodes.size(); }
    int latency() const { return late; }          // samples
    unsigned keys() const { return keyTracks; }   // bit n: track n is a sidechain here

    // GUI thread, slot by position. Heard at once, no new plan.
    void setValue (int slot, int k, float v) { if (auto* u = unit (slot)) u->v[(size_t) k] = v; }
    void setOn (int slot, bool on)           { if (auto* u = unit (slot)) u->on = on; }
    float value (int slot, int k) const      { const auto* u = unit (slot); return u != nullptr ? u->v[(size_t) k].load() : 0.0f; }
    float heard (int slot, int k) const      { const auto* u = unit (slot); return u != nullptr ? u->now[(size_t) k].load() : 0.0f; } // with automation and modulation
    float meter (int slot, int k = 0) const  { const auto* u = unit (slot); return u != nullptr ? u->device->read (k) : 0.0f; }

    double tail (double bpm) const // seconds the chain goes on after its input
    {
        double t = 0;
        for (const auto& s : chain()) if (s.on) t += types()[(size_t) s.type].tail (s.v.data(), bpm);
        return juce::jmin (t, 30.0);
    }

    // Audio thread, in place. An empty chain leaves the samples exactly as they are.
    void process (float* l, float* r, int n, const Moment& m)
    {
        auto* plan = playing.load();
        auto* want = next.load();
        if (plan == nullptr && want != nullptr) { plan = take(); fadeIn = false; }
        bool change = want != plan;
        if (change && plan != nullptr && sameSound (*plan, *want)) { plan = take(); change = want != plan; } // only a drawn line or a span moved: no gap
        if (plan == nullptr || (plan->nodes.empty() && ! change && ! fadeIn)) return;
        const juce::ScopedNoDenormals quick;
        const int edge = juce::jmin (n, 256);
        const float wantOriginal = compare.load() ? 1.0f : 0.0f;
        for (int pos = 0; pos < n; pos += grid)
        {
            const int k = juce::jmin (grid, n - pos);
            float* ch[2] { l + pos, r + pos };
            for (int i = 0; i < k; ++i) { original[0].push (ch[0][i]); original[1].push (ch[1][i]); }
            before.add (ch[0], ch[1], k);
            double t = m.time + pos / rate;
            if (m.loop > 0 && t >= m.loop) t -= m.loop; else if (t < 0 && m.again) t += m.loop;
            free += k / rate;
            run (*plan, ch, k, pos, m, t);
            after.add (ch[0], ch[1], k);
            const float match = matchGain();
            for (int i = 0; i < k; ++i)
            {
                heardOriginal += juce::jlimit (-0.004f, 0.004f, wantOriginal - heardOriginal); // about 5 ms
                if (heardOriginal > 0)
                {
                    const float g = heardOriginal * match;
                    for (int c = 0; c < 2; ++c) ch[c][i] = ch[c][i] * (1 - heardOriginal) + g * original[c].back (plan->latency + k - 1 - i);
                }
            }
        }
        if (fadeIn) for (int i = 0; i < edge; ++i) { const float g = (float) (i + 1) / (float) edge; l[i] *= g; r[i] *= g; }
        fadeIn = false;
        if (change)
        {
            for (int i = 0; i < edge; ++i) { const float g = 1.0f - (float) (i + 1) / (float) edge; l[n - edge + i] *= g; r[n - edge + i] *= g; }
            take();
            fadeIn = true;
        }
    }

    std::atomic<bool> compare { false }; // the original instead, at the same perceived loudness
    float matchGain() const { return before.power > 0 && after.power > 0 ? juce::jlimit (0.063f, 16.0f, (float) std::sqrt (after.power / before.power)) : 1.0f; }
    Scope scope;

private:
    static constexpr int maxLate = 32768;

    struct Unit // one effect, playing
    {
        Unit (int type, double r, bool withKey) : device (types()[(size_t) type].make()), rate (r), keyed (withKey)
        {
            device->prepare (rate);
            latency = device->latency();
            for (auto* d : { &dry[0], &dry[1] }) d->prepare (latency + grid + 4);
            for (auto& d : late) d.prepare ((int) (0.06 * rate) + grid + 4); // beside the slowest effect there is
            if (keyed) for (auto& d : key) d.prepare (maxLate);
            in.prepare (rate); out.prepare (rate);
        }
        std::unique_ptr<Device> device;
        double rate;
        bool keyed;
        int latency = 0;
        std::array<std::atomic<float>, values> v {}, now {};
        std::atomic<bool> on { true };
        // audio thread
        Ring dry[2], late[2], key[2];
        std::array<float, values> smooth {};
        Loudness in, out;
        Ramp dryGain, wetGain, whole;
        float active = 0, level = 1, env = 0;
        bool fresh = true;
    };
    struct Node { Slot slot; std::shared_ptr<Unit> unit; int behind = 0, pad = 0; bool serial = true; };
    struct Plan { std::vector<Node> nodes; int latency = 0; };

    Plan* take() // the audio thread says what it is about to use, then makes sure it is still the wanted one: the GUI frees neither
    {
        Plan* p;
        do { p = next.load(); playing = p; } while (next.load() != p);
        return p;
    }

    static bool sameSound (const Plan& a, const Plan& b)
    {
        if (a.nodes.size() != b.nodes.size()) return false;
        for (size_t i = 0; i < a.nodes.size(); ++i) if (a.nodes[i].unit != b.nodes[i].unit || a.nodes[i].serial != b.nodes[i].serial || a.nodes[i].pad != b.nodes[i].pad) return false;
        return true;
    }

    Unit* unit (int slot) const { auto* p = next.load(); return p != nullptr && slot >= 0 && slot < (int) p->nodes.size() ? p->nodes[(size_t) slot].unit.get() : nullptr; }

    static float at (const Lane& l, double t) // the drawn line at t; before the first point and after the last: theirs
    {
        const auto& p = l.points;
        const auto hi = std::upper_bound (p.begin(), p.end(), t, [] (double x, auto& q) { return x < q.first; });
        if (hi == p.begin()) return p.front().second;
        if (hi == p.end()) return p.back().second;
        const auto lo = hi - 1;
        return lo->second + (hi->second - lo->second) * (float) ((t - lo->first) / juce::jmax (1e-9, hi->first - lo->first));
    }

    float source (const Mod& m, Unit& u, double t) const // -1..1 (the envelope: 0..1)
    {
        if (m.source == 4) return u.env;
        const double x = t * m.rate, ph = x - std::floor (x);
        if (m.source == 0) return (float) std::sin (juce::MathConstants<double>::twoPi * ph);
        if (m.source == 1) return (float) (ph < 0.5 ? 4 * ph - 1 : 3 - 4 * ph);
        if (m.source == 2) return ph < 0.5 ? 1.0f : -1.0f;
        return juce::Random ((juce::int64) std::floor (x) * 7919 + 17).nextFloat() * 2 - 1; // the same at the same place in the song
    }

    void run (Plan& plan, float* const* ch, int n, int pos, const Moment& m, double time)
    {
        float heard[2][grid]; // what the slot before heard: the parallel ones start from there
        const int watch = scope.uid.load (std::memory_order_relaxed);
        for (auto& node : plan.nodes)
        {
            auto& u = *node.unit;
            const auto& s = node.slot;
            const auto& type = types()[(size_t) s.type];
            double t = time - node.behind / rate;
            if (t < 0 && m.again) t += m.loop;
            const double clock = m.running ? t : free; // the sound arriving here is that much older than the song's clock
            if (node.serial) for (int c = 0; c < 2; ++c) std::copy_n (ch[c], n, heard[c]);
            float wet[2][grid];
            for (int c = 0; c < 2; ++c) std::copy_n (heard[c], n, wet[c]);
            float* w[2] { wet[0], wet[1] };
            if (s.uid == watch) scope.put (wet[0], wet[1], n, true);

            float top = 0;
            for (int i = 0; i < n; ++i) top = juce::jmax (top, std::abs (wet[0][i]), std::abs (wet[1][i]));
            const float loud = juce::jlimit (0.0f, 1.0f, 1.0f + toDb (top) / 60.0f);
            u.env += (loud - u.env) * (1.0f - std::exp ((float) (-n / (rate * (loud > u.env ? 0.005 : 0.15)))));

            std::array<float, values> v;
            for (size_t k = 0; k < values; ++k) v[k] = u.v[k].load (std::memory_order_relaxed);
            for (const auto& l : s.lanes) v[(size_t) l.param] = at (l, t);
            for (const auto& q : s.mods)
            {
                const auto& p = paramOf (s.type, q.param);
                v[(size_t) q.param] = p.value (p.turn (v[(size_t) q.param]) + q.depth * source (q, u, clock));
            }
            const float a = 1.0f - std::exp ((float) (-n / (0.012 * rate)));
            for (size_t k = 0; k < values; ++k)
            {
                const bool list = k < type.params.size() && ! type.params[k].choices.isEmpty();
                if (list) v[k] = std::round (v[k]);
                u.smooth[k] = u.fresh || list || std::abs (v[k] - u.smooth[k]) < 1e-4f * (1.0f + std::abs (v[k])) ? v[k] : u.smooth[k] + a * (v[k] - u.smooth[k]);
                u.now[k].store (u.smooth[k], std::memory_order_relaxed);
            }

            bool here = u.on.load (std::memory_order_relaxed);
            if (here && ! s.spans.empty()) here = std::any_of (s.spans.begin(), s.spans.end(), [t] (auto& p) { return t >= p.first && t < p.second; });
            const float act0 = u.fresh ? (here ? 1.0f : 0.0f) : u.active;
            u.active = u.fresh ? (here ? 1.0f : 0.0f) : juce::jlimit (0.0f, 1.0f, u.active + (here ? 1.0f : -1.0f) * (float) (n / (0.01 * rate)));

            Now now { rate, m.bpm, { nullptr, nullptr } };
            float side[2][grid];
            if (s.key >= 0 && m.keys != nullptr && m.keys[s.key][0] != nullptr)
                for (int c = 0; c < 2; ++c)
                {
                    for (int i = 0; i < n; ++i) u.key[c].push (m.keys[s.key][c][pos + i]);
                    for (int i = 0; i < n; ++i) side[c][i] = u.key[c].back (juce::jmin (maxLate - grid, m.keyLate + node.behind) + n - 1 - i);
                    now.key[c] = side[c];
                }
            u.device->process (w, n, u.smooth.data(), now);

            float old[2][grid]; // the dry sound, as late as the effect
            for (int c = 0; c < 2; ++c)
            {
                for (int i = 0; i < n; ++i) u.dry[c].push (heard[c][i]);
                for (int i = 0; i < n; ++i) old[c][i] = u.dry[c].back (u.latency + n - 1 - i);
            }
            const float mix = u.smooth[mixAt] * 0.01f;
            u.dryGain.to (type.adds ? juce::jmin (1.0f, 2 - 2 * mix) : 1 - mix, n);
            u.wetGain.to (type.adds ? juce::jmin (1.0f, 2 * mix) : mix, n);
            for (int i = 0; i < n; ++i)
            {
                const float d = u.dryGain.next() * (node.serial ? 1.0f : 0.0f), g = u.wetGain.next();
                for (int c = 0; c < 2; ++c) wet[c][i] = d * old[c][i] + g * wet[c][i];
            }
            if (s.level)
            {
                u.in.add (old[0], old[1], n); u.out.add (wet[0], wet[1], n);
                const float want = u.in.power > 0 && u.out.power > 0 ? juce::jlimit (0.125f, 8.0f, (float) std::sqrt (u.in.power / u.out.power)) : 1.0f;
                u.level += (want - u.level) * (1.0f - std::exp ((float) (-n / (0.1 * rate))));
            }
            else u.level = 1.0f;
            u.whole.to (toGain (u.smooth[gainAt]) * u.level, n);
            for (int i = 0; i < n; ++i)
            {
                const float on = act0 + (u.active - act0) * (float) (i + 1) / (float) n, g = u.whole.next() * on;
                for (int c = 0; c < 2; ++c)
                {
                    float y = g * wet[c][i] + (node.serial ? (1 - on) * old[c][i] : 0.0f);
                    if (node.pad > 0) { u.late[c].push (y); y = u.late[c].back (node.pad); }
                    ch[c][i] = node.serial ? y : ch[c][i] + y;
                }
            }
            u.fresh = false;
            if (s.uid == watch) scope.put (ch[0], ch[1], n, false);
        }
    }

    double rate = 48000.0;
    std::vector<std::unique_ptr<Plan>> plans; // GUI thread: the published one and the one the audio thread may still be on
    std::map<int, std::shared_ptr<Unit>> units;
    std::atomic<Plan*> next { nullptr }, playing { nullptr };
    std::atomic<int> late { 0 };
    std::atomic<unsigned> keyTracks { 0 };
    Ring original[2];      // audio thread, from here
    Loudness before, after;
    float heardOriginal = 0;
    double free = 0;       // seconds: the LFOs' clock while the song is stopped
    bool fadeIn = false;
};
} // namespace Fx
