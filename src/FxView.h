#pragma once
#include "FxLab.h"
#include "Look.h"
#include "Song.h"

// The Effetti tab: the chain of a track, a group or the master on the left, the chosen effect on the right. Knobs, menus and
// graphs come from Fx::types(), and the graphs are measured by running the real effect, so a new effect needs nothing here.
struct FxView : juce::Component
{
    explicit FxView (Song& s) : song (s)
    {
        for (auto* c : std::initializer_list<juce::Component*> { &target, &add, &original, &everywhere, &presets, &improve, &solo, &output, &busGain, &graphButton, &laneButton, &list, &graph })
        { c->setWantsKeyboardFocus (false); addAndMakeVisible (c); }
        for (auto& k : knobs) { k = std::make_unique<Knob> (*this); addChildComponent (*k); }
        for (size_t b = 0; b < sends.size(); ++b)
        {
            level (sends[b], "Mandata " + busName ((int) b));
            sends[b].setWantsKeyboardFocus (false);
            addChildComponent (sends[b]);
            sends[b].setTooltip ("Quanto di questa traccia va anche nel gruppo " + busName ((int) b) + ", oltre alla sua uscita. Metti lì un riverbero o un eco per condividerlo"_u);
            sends[b].onDragStart = [this] { change(); };
            sends[b].onValueChange = [this, b] { if (track() >= 0) song.tracks[(size_t) track()]->sends[b] = (float) sends[b].getValue(); };
        }
        level (busGain, "Volume del gruppo");
        busGain.setRange (0, 2);
        busGain.onDragStart = [this] { change(); };
        busGain.onValueChange = [this] { if (bus() >= 0) song.buses[(size_t) bus()].gain = (float) busGain.getValue(); };
        for (auto* b : { &graphButton, &laneButton }) Ui::style (*b, "segment");
        graphButton.setToggleState (true, juce::dontSendNotification);
        graphButton.onClick = [this] { drawing = false; layoutKnobs(); };
        laneButton.onClick = [this] { drawing = true; if (const auto* s = slot(); s != nullptr && lane() == nullptr && ! s->lanes.empty()) aimed = s->lanes[0].param; layoutKnobs(); };
        laneButton.setTooltip ("Disegna come cambia una manopola lungo il brano: scegli la manopola toccandola, poi clicca qui sopra");
        original.setTooltip ("Fa sentire il suono senza questi effetti, allo stesso volume percepito: così si confronta il suono e non il volume"_u);
        original.onClick = [this] { compare (original.getToggleState()); };
        everywhere.setTooltip ("Il confronto spegne insieme gli effetti di tutte le tracce, dei gruppi e del master");
        everywhere.onClick = [this] { compare (original.getToggleState()); };
        solo.setTooltip ("Ascolta soltanto questa traccia");
        solo.onClick = [this] { if (track() >= 0) song.tracks[(size_t) track()]->solo = solo.getToggleState(); };
        for (auto* b : { &original, &solo }) b->setClickingTogglesState (true);
        target.onChange = [this] { choose (target.getSelectedId()); };
        target.setTitle ("Dove agiscono gli effetti");
        output.setTitle ("Uscita della traccia");
        output.onChange = [this] { if (track() < 0) return; change(); song.tracks[(size_t) track()]->output = output.getSelectedId() - 2; };
        add.onClick = [this] { addMenu(); };
        presets.onClick = [this] { presetMenu(); };
        improve.onClick = [this] { improveMenu(); };
        improve.setTooltip ("Misura il suono, prova molte catene a pari volume e ricorda che cosa ha funzionato");
        for (size_t i = 0; i < offers.size(); ++i)
        {
            auto& o = offers[i];
            for (auto* b : { &o.use, &o.good, &o.bad }) { b->setWantsKeyboardFocus (false); addChildComponent (b); }
            o.use.onClick = [this, i] { useOffer (i); };
            o.good.onClick = [this, i] { rate (i, 1); };
            o.bad.onClick = [this, i] { rate (i, -1); };
        }
        for (auto& x : spectrum) x.fill (-200.0f);
        addChildComponent (closeOffers);
        closeOffers.onClick = [this] { session.reset(); layoutKnobs(); };
    }
    ~FxView() override { stop->store (true); }

    // What the window provides
    std::function<void()> onChange;                                      // about to change something: remember it for Undo
    std::function<void (int)> onTrack;                                   // a track was chosen here
    std::function<std::pair<double, double> (int)> piece;                // the piece of the song selected in Tracce (track, -1: any), or 0,0
    std::function<double()> place;                                       // seconds: the playhead, or where Play starts
    std::function<bool()> running;
    std::function<void (const juce::String&)> say;

    static constexpr int master = 200, group = 100; // ids in `target`; a track is its number + 1
    static juce::String busName (int b) { return juce::String::charToString ((juce::juce_wchar) ('A' + b)); }
    static juce::File presetFolder() { return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("LocalMIDIStudio/Preset effetti"); }
    int track() const { return where < group ? where - 1 : -1; }
    int bus() const { return where >= group && where < master ? where - group : -1; }
    Fx::Rack& rack() { return track() >= 0 ? song.tracks[(size_t) track()]->fx : bus() >= 0 ? song.buses[(size_t) bus()].fx : song.masterFx; }

    void choose (int id)
    {
        if (id <= 0) return;
        rack().scope.uid = 0;
        where = id;
        picked = 0; session.reset();
        if (track() >= 0 && track() != song.selected.load() && onTrack) onTrack (track());
        rebuild();
    }
    void follow (int i) { if (track() >= 0 && track() != i) choose (i + 1); else rebuild(); } // the window chose another track

    std::function<juce::String (int)> title;
    juce::File memory = FxLab::memoryFolder(); // the tests use another

    void rebuild()
    {
        if (track() >= song.count) where = 1;
        target.clear (juce::dontSendNotification);
        for (int i = 0; i < song.count; ++i) target.addItem (juce::String (i + 1) + ". " + (title ? title (i) : juce::String()), i + 1);
        target.addSeparator();
        for (int b = 0; b < Song::busCount; ++b) target.addItem ("Gruppo " + busName (b), group + b);
        target.addItem ("Master (tutto il brano)", master);
        target.setSelectedId (where, juce::dontSendNotification);
        output.clear (juce::dontSendNotification);
        output.addItem ("Esce nel master", 1);
        for (int b = 0; b < Song::busCount; ++b) output.addItem ("Esce nel gruppo " + busName (b), b + 2);
        output.setSelectedId (track() >= 0 ? song.tracks[(size_t) track()]->output + 2 : 1, juce::dontSendNotification);
        for (size_t b = 0; b < sends.size(); ++b) { sends[b].setVisible (track() >= 0); if (track() >= 0) sends[b].setValue (song.tracks[(size_t) track()]->sends[b], juce::dontSendNotification); }
        output.setVisible (track() >= 0); solo.setVisible (track() >= 0); busGain.setVisible (bus() >= 0);
        if (bus() >= 0) busGain.setValue (song.buses[(size_t) bus()].gain, juce::dontSendNotification);
        chain = rack().chain();
        picked = juce::jlimit (0, juce::jmax (0, (int) chain.size() - 1), picked);
        aimed = juce::jmin (aimed, Fx::gainAt);
        rack().scope.uid = chain.empty() ? 0 : chain[(size_t) picked].uid;
        layoutKnobs();
    }

    void tick() // 30 times a second while the tab shows
    {
        const auto now = rack().chain();
        bool same = now.size() == chain.size() && track() < song.count;
        for (size_t i = 0; same && i < now.size(); ++i) same = now[i].uid == chain[i].uid;
        if (! same) { rebuild(); return; } // Undo, a loaded song, another view
        chain = now;
        original.setToggleState (rack().compare.load(), juce::dontSendNotification);
        if (track() >= 0) solo.setToggleState (song.tracks[(size_t) track()]->solo.load(), juce::dontSendNotification);
        if (const auto* s = slot())
        {
            for (auto& k : knobs) if (k->isVisible()) k->show();
            if (s->type == Fx::typeIndex ("autopitch")) { trail[trailAt++ % trail.size()] = { rack().meter (picked, 0), rack().meter (picked, 1) }; }
            measure();
        }
        if (busy)
        {
            improve.setButtonText ("Provo... " + juce::String (done->load()));
            repaint (getLocalBounds().removeFromTop (44));
        }
        list.refresh();
        graph.repaint();
        repaint (info);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (40);
        auto put = [&top] (juce::Component& c, int w) { c.setBounds (top.removeFromLeft (w)); top.removeFromLeft (8); };
        put (target, 230); put (add, 140); put (original, 190); put (everywhere, 150); put (presets, 92); put (improve, 124);
        r.removeFromTop (8);
        auto second = r.removeFromTop (32);
        if (track() >= 0)
        {
            output.setBounds (second.removeFromLeft (190)); second.removeFromLeft (8);
            solo.setBounds (second.removeFromLeft (70)); second.removeFromLeft (16);
            for (auto& s : sends) { second.removeFromLeft (72); s.setBounds (second.removeFromLeft (84)); second.removeFromLeft (10); }
        }
        else if (bus() >= 0) { second.removeFromLeft (130); busGain.setBounds (second.removeFromLeft (200)); second.removeFromLeft (16); }
        info = second;
        r.removeFromTop (8);
        list.setBounds (r.removeFromLeft (268));
        list.resized(); // the chain may have changed with the same bounds
        r.removeFromLeft (12);
        editor = r;
        auto e = r.reduced (14, 8);
        auto head = e.removeFromTop (30);
        closeOffers.setBounds (head.removeFromRight (90));
        laneButton.setBounds (closeOffers.getBounds().withX (head.getRight() + 90 - 120).withWidth (120));
        graphButton.setBounds (laneButton.getBounds().translated (-94, 0).withWidth (90));
        headArea = head.withRight (graphButton.getX() - 10);
        auto rows = e;
        const int knobH = juce::jlimit (98, 124, e.getHeight() / 3);
        auto row = e.removeFromBottom (knobH);
        graph.setBounds (e.withTrimmedTop (6).withTrimmedBottom (8));
        const int count = (int) std::count_if (knobs.begin(), knobs.end(), [] (auto& k) { return k->isVisible(); });
        if (count > 0) { const int w = juce::jmin (110, row.getWidth() / count); for (auto& k : knobs) if (k->isVisible()) k->setBounds (row.removeFromLeft (w)); }
        rows.removeFromTop (30);
        for (auto& o : offers)
        {
            auto line = rows.removeFromTop (juce::jmin (52, (editor.getHeight() - 76) / (int) offers.size()));
            o.area = line;
            for (auto* b : { &o.bad, &o.good, &o.use }) { b->setBounds (line.removeFromRight (92).withSizeKeepingCentre (86, 32)); }
        }
    }

    void paint (juce::Graphics& g) override
    {
        g.setColour (Ui::dim);
        g.setFont (Ui::font (13.5f));
        if (track() >= 0) for (size_t b = 0; b < sends.size(); ++b) g.drawText ("Mandata " + busName ((int) b), sends[b].getBounds().translated (-74, 0).withWidth (70), juce::Justification::centredLeft, false);
        if (bus() >= 0) g.drawText ("Volume del gruppo", busGain.getBounds().translated (-130, 0).withWidth (124), juce::Justification::centredLeft, false);
        if (! chain.empty())
        {
            const float diff = Fx::toDb (rack().matchGain());
            const int late = song.latency();
            g.drawFittedText ("Volume percepito " + number (diff, 1, true) + " dB con gli effetti" + (late > 0 ? "; il brano aspetta " + juce::String (juce::roundToInt (late * 1000.0 / song.rate)) + " ms per tenere tutto insieme" : juce::String()), info, juce::Justification::centredRight, 2, 0.8f);
        }
        g.setColour (Ui::panel);
        g.fillRoundedRectangle (editor.toFloat(), 8);
        if (session != nullptr) { paintOffers (g); return; }
        const auto* s = slot();
        if (s == nullptr)
        {
            g.setColour (Ui::dim);
            g.setFont (Ui::font (15.0f));
            g.drawFittedText (busy ? juce::String ("Sto provando le catene. Intanto puoi continuare ad ascoltare e a modificare.")
                                   : "Qui non c'è ancora nessun effetto.\n\nAggiungi effetto: uno alla volta. Preset: una catena già pronta. Migliora: misura il suono e prova per te.\n\n"
                                     "Vale per qualsiasi suono: voce, file, strumenti, batteria, sintetizzatori. Per un gruppo di tracce o per tutto il brano, scegli in alto a sinistra."_u, editor.reduced (30), juce::Justification::centred, 8);
            return;
        }
        const auto& t = Fx::types()[(size_t) s->type];
        auto h = headArea;
        g.setColour (Ui::text);
        g.setFont (Ui::font (16.0f, Ui::semibold));
        g.drawText (t.name, h.removeFromLeft (Ui::widthOf (t.name, g.getCurrentFont()) + 14), juce::Justification::centredLeft, false);
        g.setColour (Ui::dim);
        g.setFont (Ui::font (13.5f));
        g.drawFittedText (drawing ? "Clicca per mettere un punto, trascinalo, tasto destro per toglierlo. Manopola: "_u + Fx::paramOf (s->type, aimed).name : t.what, h, juce::Justification::centredLeft, 2, 0.8f);
    }

    static juce::String number (double v, int digits, bool sign = false) { return (sign && v > 0.049 ? "+" : "") + (digits == 0 ? juce::String (juce::roundToInt (v)) : juce::String (v, digits).replaceCharacter ('.', ',')); }
    static juce::String text (const Fx::Param& p, float v)
    {
        if (! p.choices.isEmpty()) return p.choices[juce::roundToInt (v)];
        const float range = p.hi - p.lo;
        if (p.unit == "Hz" && v >= 1000) return number (v / 1000, 1) + " kHz";
        return number (v, p.unit == "Hz" || p.unit == "%" ? 0 : range <= 15 ? (v < 1 ? 2 : 1) : v < 10 || p.unit == "dB" ? 1 : 0) + (p.unit.startsWith (":") ? "" : " ") + p.unit;
    }

private:
    friend struct FxViewTest;
    struct Knob : juce::Component
    {
        explicit Knob (FxView& o) : owner (o)
        {
            slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
            slider.setColour (juce::Slider::rotarySliderFillColourId, Ui::sky);
            slider.setColour (juce::Slider::thumbColourId, Ui::text);
            for (auto* c : std::initializer_list<juce::Component*> { &slider, &box }) { c->setWantsKeyboardFocus (false); addChildComponent (c); }
            slider.addMouseListener (this, false);
            box.addMouseListener (this, true);
            slider.onDragStart = [this] { held = true; owner.touched (index); owner.change(); };
            slider.onDragEnd = [this] { held = false; owner.last = -1; };
            slider.onValueChange = [this] { if (! held) { owner.touched (index); owner.change(); } owner.turn (index, param().value ((float) slider.getValue())); repaint(); }; // wheel and double click have no drag
            box.onChange = [this] { owner.touched (index); owner.change(); owner.turn (index, (float) box.getSelectedItemIndex()); };
        }
        const Fx::Param& param() const { return Fx::paramOf (type, index); }
        void set (int t, int k)
        {
            type = t; index = k;
            const auto& p = param();
            const bool isList = ! p.choices.isEmpty();
            slider.setVisible (! isList); box.setVisible (isList);
            if (isList) { box.clear (juce::dontSendNotification); box.addItemList (p.choices, 1); box.setTitle (p.name); }
            slider.setRange (0, 1);
            slider.setTitle (p.name);
            slider.setDoubleClickReturnValue (true, p.turn (k == Fx::mixAt ? Fx::types()[(size_t) t].mix : p.def));
            show();
        }
        void show()
        {
            const float v = drawn() || moved() ? owner.rack().heard (owner.picked, index) : owner.rack().value (owner.picked, index);
            if (box.isVisible()) box.setSelectedItemIndex (juce::roundToInt (v), juce::dontSendNotification);
            else if (! held) slider.setValue (param().turn (v), juce::dontSendNotification);
            if (v != shown) { shown = v; repaint(); }
        }
        bool drawn() const { const auto* s = owner.slot(); return s != nullptr && std::any_of (s->lanes.begin(), s->lanes.end(), [this] (auto& l) { return l.param == index; }); }
        bool moved() const { const auto* s = owner.slot(); return s != nullptr && std::any_of (s->mods.begin(), s->mods.end(), [this] (auto& m) { return m.param == index; }); }
        void resized() override
        {
            auto r = getLocalBounds().withTrimmedTop (18).withTrimmedBottom (20);
            slider.setBounds (r);
            box.setBounds (r.withSizeKeepingCentre (r.getWidth() - 6, 32));
        }
        void paint (juce::Graphics& g) override
        {
            const bool live = drawn() || moved();
            g.setColour (owner.drawing && owner.aimed == index ? Ui::amber : live ? Ui::sky : Ui::dim);
            g.setFont (Ui::font (13.0f, live ? Ui::semibold : Ui::regular));
            g.drawFittedText (param().name + (drawn() ? " \xe2\x9c\x8e"_u : moved() ? " ~" : ""), getLocalBounds().removeFromTop (18), juce::Justification::centred, 1, 0.7f);
            g.setColour (Ui::text);
            if (slider.isVisible()) g.drawFittedText (FxView::text (param(), held ? param().value ((float) slider.getValue()) : shown), getLocalBounds().removeFromBottom (20), juce::Justification::centred, 1, 0.7f);
        }
        void mouseDown (const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) owner.knobMenu (index); }
        FxView& owner;
        int type = 0, index = 0;
        bool held = false;
        float shown = 0;
        juce::Slider slider;
        juce::ComboBox box;
    };

    struct Row : juce::Button // one effect of the chain: click to open it, drag to move it
    {
        struct Small : juce::Button // its switch and its menu
        {
            explicit Small (Row& r) : Button ({}), row (r) { setWantsKeyboardFocus (false); }
            void paintButton (juce::Graphics& g, bool over, bool) override { row.paintSmall (g, *this, over); }
            Row& row;
        };
        Row (FxView& o, int i) : Button ({}), owner (o), index (i)
        {
            setWantsKeyboardFocus (false);
            for (auto* c : { &power, &more }) addAndMakeVisible (c);
            onClick = [this] { owner.pick (index); };
            power.onClick = [this] { owner.change(); owner.rack().setOn (index, ! slot().on); };
            more.onClick = [this] { owner.pick (index); owner.slotMenu (index); };
        }
        const Fx::Slot& slot() const { return owner.chain[(size_t) index]; }
        void name()
        {
            const auto& t = Fx::types()[(size_t) slot().type].name;
            setTitle (juce::String (index + 1) + ". " + t); power.setTitle (slot().on ? "Spegni " + t : "Accendi " + t); more.setTitle ("Altro su " + t);
            power.setTooltip (power.getTitle());
        }
        void resized() override { auto r = getLocalBounds(); power.setBounds (r.removeFromLeft (34)); more.setBounds (r.removeFromRight (30)); }
        void mouseDown (const juce::MouseEvent& e) override { if (e.mods.isPopupMenu()) more.onClick(); else Button::mouseDown (e); }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (e.getDistanceFromDragStart() < 7) return;
            owner.list.to = juce::jlimit (0, (int) owner.chain.size(), (getY() + e.y + getHeight() / 2) / owner.list.rowH());
            owner.list.repaint();
        }
        void mouseUp (const juce::MouseEvent& e) override
        {
            const int to = std::exchange (owner.list.to, -1);
            if (to < 0) { if (! e.mods.isPopupMenu()) Button::mouseUp (e); return; }
            setState (buttonNormal);
            owner.list.repaint();
            owner.move (index, to > index ? to - 1 : to);
        }
        void paintSmall (juce::Graphics& g, Small& b, bool over)
        {
            if (index >= (int) owner.chain.size()) return;
            const auto r = b.getLocalBounds().toFloat();
            if (&b == &power)
            {
                g.setColour (slot().on ? Ui::green : over ? Ui::dim : Ui::segment);
                if (slot().on) g.fillEllipse (r.withSizeKeepingCentre (14, 14)); else g.drawEllipse (r.withSizeKeepingCentre (14, 14), 2);
                return;
            }
            g.setColour (over ? Ui::text : Ui::dim);
            for (int k = -1; k <= 1; ++k) g.fillEllipse (r.withSizeKeepingCentre (3.5f, 3.5f).translated (0, (float) k * 6));
        }
        void paintButton (juce::Graphics& g, bool over, bool) override
        {
            if (index >= (int) owner.chain.size()) return;
            const auto& s = slot();
            auto r = getLocalBounds();
            g.setColour (index == owner.picked ? Ui::selected : over ? Ui::panel.brighter (0.06f) : Ui::panel);
            g.fillRoundedRectangle (r.toFloat(), 6);
            if (s.parallel && index > 0) { g.setColour (Ui::sky); g.fillRect (r.withWidth (4)); } // beside the one above
            r = r.withTrimmedLeft (34).withTrimmedRight (30);
            if (Fx::types()[(size_t) s.type].graph == Fx::Graph::dynamics && s.on) // how much it takes away now
            {
                const float cut = juce::jlimit (0.0f, 1.0f, owner.rack().meter (index) / 20.0f);
                g.setColour (Ui::amber);
                g.fillRect (juce::Rectangle<float> ((float) r.getRight() - 50 * cut, (float) r.getCentreY() - 2, 50 * cut, 4));
            }
            const auto under = note (s);
            g.setColour (s.on ? Ui::text : Ui::dim);
            g.setFont (Ui::font (14.0f, Ui::semibold));
            g.drawText (Fx::types()[(size_t) s.type].name, under.isEmpty() || getHeight() < 34 ? r : r.removeFromTop (r.getHeight() * 6 / 11), juce::Justification::centredLeft, true);
            if (under.isNotEmpty() && getHeight() >= 34) { g.setColour (Ui::dim); g.setFont (Ui::font (11.5f)); g.drawText (under, r, juce::Justification::centredLeft, true); }
        }
        static juce::String note (const Fx::Slot& s)
        {
            juce::StringArray a;
            if (s.parallel) a.add ("in parallelo");
            if (s.key >= 0) a.add ("obbedisce alla traccia " + juce::String (s.key + 1));
            if (s.level) a.add ("volume pari");
            if (! s.spans.empty()) a.add ("da " + number (s.spans[0].first, 1) + " a " + number (s.spans[0].second, 1) + " s");
            if (! s.lanes.empty()) a.add ("disegnato");
            if (! s.mods.empty()) a.add ("in movimento");
            return a.joinIntoString (", ");
        }
        FxView& owner;
        int index;
        Small power { *this }, more { *this };
    };

    struct List : juce::Component // the chain, top to bottom
    {
        explicit List (FxView& o) : owner (o) { for (int i = 0; i < Fx::maxSlots; ++i) { rows.push_back (std::make_unique<Row> (o, i)); addChildComponent (*rows.back()); } }
        int rowH() const { return juce::jlimit (26, 48, getHeight() / juce::jmax (6, (int) owner.chain.size())); }
        void resized() override
        {
            for (int i = 0; i < (int) rows.size(); ++i)
            {
                rows[(size_t) i]->setVisible (i < (int) owner.chain.size());
                rows[(size_t) i]->setBounds (juce::Rectangle<int> (0, i * rowH(), getWidth(), rowH()).reduced (4, 2));
            }
        }
        void refresh() { for (size_t i = 0; i < owner.chain.size(); ++i) rows[i]->name(); repaint(); }
        void paint (juce::Graphics& g) override { g.setColour (Ui::lane); g.fillRoundedRectangle (getLocalBounds().toFloat(), 8); }
        void paintOverChildren (juce::Graphics& g) override { if (to >= 0) { g.setColour (Ui::amber); g.fillRect (6, juce::jlimit (0, getHeight() - 3, to * rowH() - 1), getWidth() - 12, 3); } }
        FxView& owner;
        std::vector<std::unique_ptr<Row>> rows;
        int to = -1; // where the dragged row would land
    };

    struct GraphView : juce::Component
    {
        explicit GraphView (FxView& o) : owner (o) {}
        void paint (juce::Graphics& g) override { owner.paintGraph (g, getLocalBounds().toFloat()); }
        void mouseDown (const juce::MouseEvent& e) override { owner.laneDown (e, *this); }
        void mouseDrag (const juce::MouseEvent& e) override { owner.laneDrag (e, *this); }
        void mouseUp (const juce::MouseEvent&) override { owner.point = -1; }
        FxView& owner;
    };

    struct Offer { juce::TextButton use { "Usa" }, good { "Mi piace" }, bad { "Non mi piace" }; juce::Rectangle<int> area; bool used = false; int vote = 0; };

    static void level (juce::Slider& s, const juce::String& name)
    {
        s.setSliderStyle (juce::Slider::LinearHorizontal);
        s.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        s.setRange (0, 1);
        s.setTitle (name);
    }

    void change() { if (onChange) onChange(); }
    const Fx::Slot* slot() const { return picked < (int) chain.size() ? &chain[(size_t) picked] : nullptr; }
    void edit (const std::function<void (Fx::Chain&)>& f) { change(); auto c = rack().chain(); f (c); rack().set (c); rebuild(); }
    void pick (int i) { if (i == picked && session == nullptr) return; picked = i; aimed = 0; session.reset(); rebuild(); }
    void move (int a, int b) { if (a == b || b < 0 || b >= (int) chain.size()) return; picked = b; edit ([&] (auto& c) { auto s = c[(size_t) a]; c.erase (c.begin() + a); c.insert (c.begin() + b, s); }); }
    void touched (int k) { aimed = k; if (drawing) repaint(); }

    void turn (int k, float v) // a knob; one drawn over time writes its line where the song is
    {
        const auto* s = slot();
        if (s == nullptr) return;
        rack().setValue (picked, k, v);
        if (std::none_of (s->lanes.begin(), s->lanes.end(), [k] (auto& l) { return l.param == k; })) return;
        const double t = juce::jmax (0.0, place ? place() : 0.0);
        auto c = rack().chain();
        for (auto& l : c[(size_t) picked].lanes)
            if (l.param == k)
            {
                const double a = last >= 0 && t > last ? last + 1e-6 : t - 0.02;
                l.points.erase (std::remove_if (l.points.begin(), l.points.end(), [&] (auto& p) { return p.first >= a && p.first <= t + 0.02; }), l.points.end());
                l.points.insert (std::upper_bound (l.points.begin(), l.points.end(), t, [] (double x, auto& p) { return x < p.first; }), { t, v });
            }
        last = t;
        rack().set (c);
        chain = rack().chain();
    }

    void compare (bool on)
    {
        rack().compare = on;
        if (everywhere.getToggleState() || ! on)
        {
            for (auto& t : song.tracks) t->fx.compare = on;
            for (auto& b : song.buses) b.fx.compare = on;
            song.masterFx.compare = on;
        }
    }

    void layoutKnobs()
    {
        const auto* s = slot();
        const bool offersOn = session != nullptr, any = s != nullptr && ! offersOn;
        for (size_t k = 0; k < knobs.size(); ++k)
        {
            const bool here = any && ((int) k >= Fx::mixAt || k < Fx::types()[(size_t) s->type].params.size());
            knobs[k]->setVisible (here);
            if (here) knobs[k]->set (s->type, (int) k);
        }
        graph.setVisible (any); graphButton.setVisible (any); laneButton.setVisible (any); closeOffers.setVisible (offersOn);
        graphButton.setToggleState (! drawing, juce::dontSendNotification); laneButton.setToggleState (drawing, juce::dontSendNotification);
        for (size_t i = 0; i < offers.size(); ++i) for (auto* b : { &offers[i].use, &offers[i].good, &offers[i].bad }) b->setVisible (offersOn && i < session->trials.size());
        measured.clear();
        for (auto& x : spectrum) x.fill (-200.0f); // the peaks held belong to another sound
        resized();
        list.refresh();
        repaint();
    }

    // ---- the graphs
    void measure() // again only when a knob moved
    {
        auto s = *slot();
        s.lanes.clear(); s.mods.clear(); s.spans.clear(); s.key = -1; s.on = true; s.level = s.parallel = false;
        const auto kind = Fx::types()[(size_t) s.type].graph;
        for (int k = 0; k < Fx::values; ++k) s.v[(size_t) k] = rack().value (picked, k);
        std::vector<float> now (s.v.begin(), s.v.end());
        now.push_back ((float) s.type); now.push_back ((float) song.bpm.load());
        if (now == measured) return;
        measured = now;
        curve.clear();
        constexpr double rate = 48000;
        if (kind == Fx::Graph::response)
        {
            juce::AudioBuffer<float> hit (2, 4096);
            hit.clear();
            for (int c = 0; c < 2; ++c) hit.setSample (c, 256, 0.02f); // quiet: the tone, not the distortion
            const auto y = FxLab::apply (hit, rate, { s }, song.bpm, nullptr, true);
            std::vector<float> x (8192, 0.0f);
            for (int i = 0; i < juce::jmin (4096, y.getNumSamples()); ++i) x[(size_t) i] = y.getSample (0, i) / 0.02f;
            juce::dsp::FFT (12).performFrequencyOnlyForwardTransform (x.data());
            for (int i = 0; i < 160; ++i) { const double hz = 20 * std::pow (1000.0, i / 159.0); const double bin = juce::jlimit (1.0, 2046.0, hz * 4096 / rate); const auto k = (size_t) bin; curve.push_back (juce::jmap ((float) (bin - (double) k), Fx::toDb (x[k]), Fx::toDb (x[k + 1]))); }
        }
        else if (kind == Fx::Graph::time)
        {
            juce::AudioBuffer<float> hit (2, (int) (seconds * rate));
            hit.clear();
            juce::Random r (1);
            for (int i = 0; i < 960; ++i) for (int c = 0; c < 2; ++c) hit.setSample (c, i, r.nextFloat() - 0.5f);
            const auto y = FxLab::apply (hit, rate, { s }, song.bpm, nullptr, true);
            const int step = y.getNumSamples() / 400;
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 400; ++i) curve.push_back (Fx::toDb (y.getRMSLevel (c, i * step, step)));
        }
    }

    void paintGraph (juce::Graphics& g, juce::Rectangle<float> r)
    {
        g.setColour (Ui::lane);
        g.fillRoundedRectangle (r, 6);
        const auto* s = slot();
        if (s == nullptr) return;
        r = r.reduced (8, 6);
        if (drawing) { paintLane (g, r, *s); return; }
        g.setFont (Ui::font (11.0f));
        const auto kind = Fx::types()[(size_t) s->type].graph;
        auto line = [&] (float x0, float y0, float x1, float y1, juce::Colour c) { g.setColour (c); g.drawLine (x0, y0, x1, y1, 1.0f); };
        if (kind == Fx::Graph::response)
        {
            auto xOf = [&] (double hz) { return r.getX() + r.getWidth() * (float) (std::log (hz / 20) / std::log (1000.0)); };
            auto yOf = [&] (float db) { return r.getCentreY() - db / 20.0f * r.getHeight() / 2; };
            for (double hz : { 50, 100, 200, 500, 1000, 2000, 5000, 10000 }) { line (xOf (hz), r.getY(), xOf (hz), r.getBottom(), Ui::beatLine); g.setColour (Ui::dim); g.drawText (hz >= 1000 ? juce::String (hz / 1000) + "k" : juce::String (hz), juce::Rectangle<float> (xOf (hz) + 3, r.getBottom() - 14, 40, 14), juce::Justification::centredLeft, false); }
            for (int db : { -12, 0, 12 }) { line (r.getX(), yOf ((float) db), r.getRight(), yOf ((float) db), db == 0 ? Ui::barLine : Ui::beatLine); g.setColour (Ui::dim); g.drawText ((db > 0 ? "+" : "") + juce::String (db) + " dB", juce::Rectangle<float> (r.getRight() - 46, yOf ((float) db) - 14, 44, 14), juce::Justification::centredRight, false); }
            for (int out = 0; out < 2; ++out) // what is passing now: before (grey) and after (green)
            {
                auto& from = out ? rack().scope.out : rack().scope.in;
                std::vector<float> x (2 * Fx::Scope::size, 0.0f);
                const int w = rack().scope.w;
                for (int i = 0; i < Fx::Scope::size; ++i) x[(size_t) i] = from[(size_t) ((w + i) & (Fx::Scope::size - 1))].load (std::memory_order_relaxed) * (0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * (float) i / Fx::Scope::size));
                fft.performFrequencyOnlyForwardTransform (x.data());
                juce::Path p;
                for (int i = 0; i < 120; ++i)
                {
                    const double a = 20 * std::pow (1000.0, i / 120.0), b = 20 * std::pow (1000.0, (i + 1) / 120.0);
                    float top = 0;
                    for (int k = juce::jmax (1, (int) (a * Fx::Scope::size / song.rate)); k <= juce::jmin (Fx::Scope::size / 2, (int) (b * Fx::Scope::size / song.rate)); ++k) top = juce::jmax (top, x[(size_t) k]);
                    auto& held = spectrum[(size_t) out][(size_t) i];
                    held = juce::jmax (Fx::toDb (top / (Fx::Scope::size / 4)) + 3.0f * (float) std::log2 (a / 1000.0), held - 1.2f); // tilted 3 dB per octave: music looks level
                    const float y = juce::jlimit (r.getY(), r.getBottom(), r.getY() - held / 90.0f * r.getHeight());
                    if (i == 0) p.startNewSubPath (xOf (a), y); else p.lineTo (xOf (a), y);
                }
                g.setColour (out ? Ui::green.withAlpha (0.8f) : Ui::dim.withAlpha (0.5f));
                g.strokePath (p, juce::PathStrokeType (1.3f));
            }
            juce::Path p;
            for (size_t i = 0; i < curve.size(); ++i) { const float x = r.getX() + r.getWidth() * (float) i / 159.0f, y = juce::jlimit (r.getY(), r.getBottom(), yOf (curve[i])); if (i == 0) p.startNewSubPath (x, y); else p.lineTo (x, y); }
            g.setColour (Ui::sky);
            g.strokePath (p, juce::PathStrokeType (2.4f));
            legend (g, r, { { "che cosa fa", Ui::sky }, { "prima", Ui::dim }, { "dopo", Ui::green } });
        }
        if (kind == Fx::Graph::dynamics)
        {
            const float thr = rack().heard (picked, Fx::Compressor::threshold), rat = rack().heard (picked, Fx::Compressor::ratio), up = rack().heard (picked, Fx::Compressor::makeup), cut = rack().meter (picked);
            auto box = r.withWidth (juce::jmin (r.getWidth() * 0.5f, r.getHeight() * 1.8f));
            auto at = [&] (float in, float out) { return juce::Point<float> (juce::jmap (in, -60.0f, 0.0f, box.getX(), box.getRight()), juce::jlimit (box.getY(), box.getBottom(), juce::jmap (out, -60.0f, 0.0f, box.getBottom(), box.getY()))); };
            for (int d = -50; d < 0; d += 10) { line (at ((float) d, 0).x, box.getY(), at ((float) d, 0).x, box.getBottom(), Ui::beatLine); line (box.getX(), at (0, (float) d).y, box.getRight(), at (0, (float) d).y, Ui::beatLine); }
            g.setColour (Ui::barLine); g.drawLine ({ at (-60, -60), at (0, 0) }, 1.0f);
            juce::Path p;
            for (int i = 0; i <= 120; ++i) { const float in = -60 + i * 0.5f; const auto q = at (in, in - Fx::Compressor::reduction (in, thr, rat) + up); if (i == 0) p.startNewSubPath (q); else p.lineTo (q); }
            g.setColour (Ui::sky); g.strokePath (p, juce::PathStrokeType (2.4f));
            float top = 0;
            for (auto& x : rack().scope.in) top = juce::jmax (top, std::abs (x.load (std::memory_order_relaxed)));
            const float in = Fx::toDb (top);
            if (in > -60) { const auto q = at (in, in - Fx::Compressor::reduction (in, thr, rat) + up); g.setColour (Ui::green); g.fillEllipse (q.x - 5, q.y - 5, 10, 10); }
            auto side = r.withLeft (box.getRight() + 24);
            g.setColour (Ui::dim); g.setFont (Ui::font (13.0f));
            g.drawFittedText ("Linea diritta: il suono com'è. Linea azzurra: quanto forte esce per quanto forte entra. Punto verde: adesso."_u, side.removeFromTop (54).toNearestInt(), juce::Justification::topLeft, 3);
            g.setColour (Ui::text); g.setFont (Ui::font (20.0f, Ui::semibold));
            g.drawText ((cut >= 0.05f ? "-" : "") + number (cut, 1) + " dB", side.removeFromTop (32), juce::Justification::centredLeft, false);
            auto bar = side.removeFromTop (12);
            g.setColour (Ui::control); g.fillRoundedRectangle (bar, 4);
            g.setColour (Ui::amber); g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * juce::jlimit (0.0f, 1.0f, cut / 24)), 4);
        }
        if (kind == Fx::Graph::time)
        {
            const double beat = song.beatSeconds();
            for (int k = 0; k * beat < seconds; ++k) line (r.getX() + r.getWidth() * (float) (k * beat / seconds), r.getY(), r.getX() + r.getWidth() * (float) (k * beat / seconds), r.getBottom(), k % 4 == 0 ? Ui::barLine : Ui::beatLine);
            const float mid = r.getCentreY();
            for (size_t c = 0; c < 2 && curve.size() == 800; ++c) // left above, right below
            {
                juce::Path p;
                p.startNewSubPath (r.getX(), mid);
                for (size_t i = 0; i < 400; ++i) p.lineTo (r.getX() + r.getWidth() * (float) i / 399.0f, mid + (c == 0 ? -1.0f : 1.0f) * r.getHeight() / 2 * juce::jlimit (0.0f, 1.0f, (curve[c * 400 + i] + 70) / 62));
                p.lineTo (r.getRight(), mid); p.closeSubPath();
                g.setColour (c == 0 ? Ui::sky : Ui::pink); g.fillPath (p);
            }
            legend (g, r, { { "colpo secco e la sua coda, sinistra", Ui::sky }, { "destra", Ui::pink }, { "righe: i tempi del brano", Ui::dim } });
        }
        if (kind == Fx::Graph::pitch)
        {
            std::vector<float> sung;
            for (auto [note, shift] : trail) if (note > 0) sung.push_back (note);
            std::sort (sung.begin(), sung.end());
            if (sung.empty()) { g.setColour (Ui::dim); g.setFont (Ui::font (14.0f)); g.drawFittedText ("Premi Ascolta: qui si vedono la nota cantata e quella corretta.", r.toNearestInt(), juce::Justification::centred, 2); return; }
            const float mid = sung[sung.size() / 2], half = 6; // an octave around where it sings: a stray reading doesn't squash the rest
            const bool roomy = r.getHeight() / 12 > 12;
            auto yOf = [&] (float n) { return juce::jmap (n, mid - half, mid + half, r.getBottom(), r.getY()); };
            const int root = juce::roundToInt (rack().value (picked, Fx::AutoPitch::key)), mask = Fx::AutoPitch::scaleMask (juce::roundToInt (rack().value (picked, Fx::AutoPitch::scale)));
            for (int n = (int) std::ceil (mid - half); n <= (int) (mid + half); ++n)
            {
                const bool in = Fx::AutoPitch::in (n, root, mask);
                line (r.getX(), yOf ((float) n), r.getRight(), yOf ((float) n), in ? Ui::barLine : Ui::beatLine);
                if (in && (roomy || n % 12 == root)) { g.setColour (Ui::dim); g.drawText (Ui::noteName (n), juce::Rectangle<float> (r.getX() + 2, yOf ((float) n) - 13, 40, 13), juce::Justification::centredLeft, false); }
            }
            for (size_t i = 0; i < trail.size(); ++i)
            {
                const auto [note, shift] = trail[(trailAt + i) % trail.size()];
                if (std::abs (note - mid) > half || std::abs (note + shift - mid) > half || note <= 0) continue;
                const float x = r.getX() + 44 + (r.getWidth() - 48) * (float) i / (float) trail.size();
                g.setColour (Ui::dim); g.fillEllipse (x, yOf (note) - 2, 4, 4);
                g.setColour (Ui::green); g.fillEllipse (x, yOf (note + shift) - 2.5f, 5, 5);
            }
            legend (g, r, { { "nota cantata", Ui::dim }, { "nota corretta", Ui::green } });
        }
    }

    static void legend (juce::Graphics& g, juce::Rectangle<float> r, std::initializer_list<std::pair<const char*, juce::Colour>> items)
    {
        g.setFont (Ui::font (12.0f));
        float x = r.getX() + 48;
        for (auto [t, c] : items) { g.setColour (c); const float w = (float) Ui::widthOf (t, g.getCurrentFont()) + 6; g.drawText (t, juce::Rectangle<float> (x, r.getY(), w, 15), juce::Justification::centredLeft, false); x += w + 12; }
    }

    // ---- a knob drawn over time
    double length() const { return juce::jmax (song.barSeconds() * 4, song.length()); }
    const Fx::Lane* lane() const { if (const auto* s = slot()) for (auto& l : s->lanes) if (l.param == aimed) return &l; return nullptr; }
    void paintLane (juce::Graphics& g, juce::Rectangle<float> r, const Fx::Slot& s)
    {
        const auto& p = Fx::paramOf (s.type, aimed);
        const double len = length();
        auto xOf = [&] (double t) { return r.getX() + r.getWidth() * (float) (t / len); };
        auto yOf = [&] (float v) { return r.getBottom() - p.turn (v) * r.getHeight(); };
        const int skip = juce::jmax (1, (int) std::ceil (len / song.barSeconds() / 32));
        g.setFont (Ui::font (11.0f));
        for (int b = 0; b * song.barSeconds() < len; b += skip) { const float x = xOf (b * song.barSeconds()); g.setColour (Ui::beatLine); g.drawLine (x, r.getY(), x, r.getBottom()); g.setColour (Ui::dim); g.drawText (juce::String (b + 1), juce::Rectangle<float> (x + 3, r.getY(), 30, 12), juce::Justification::centredLeft, false); }
        for (auto [a, b] : s.spans) { g.setColour (Ui::sky.withAlpha (0.12f)); g.fillRect (juce::Rectangle<float>::leftTopRightBottom (xOf (a), r.getY(), xOf (b), r.getBottom())); }
        const auto* l = lane();
        juce::Path q;
        if (l == nullptr) { const float y = yOf (rack().value (picked, aimed)); q.startNewSubPath (r.getX(), y); q.lineTo (r.getRight(), y); }
        else
        {
            q.startNewSubPath (r.getX(), yOf (l->points.front().second));
            for (auto [t, v] : l->points) q.lineTo (xOf (t), yOf (v)); // shortcut: straight between points; a knob with a curved scale bends slightly in between
            q.lineTo (r.getRight(), yOf (l->points.back().second));
        }
        g.setColour (l == nullptr ? Ui::dim : Ui::amber); g.strokePath (q, juce::PathStrokeType (2));
        if (l != nullptr) for (auto [t, v] : l->points) g.fillEllipse (xOf (t) - 4.5f, yOf (v) - 4.5f, 9, 9);
        if (place) { g.setColour (Ui::text); const float x = xOf (juce::jlimit (0.0, len, place())); g.drawLine (x, r.getY(), x, r.getBottom()); }
        if (point >= 0 && l != nullptr && point < (int) l->points.size()) { g.setColour (Ui::text); g.setFont (Ui::font (13.0f, Ui::semibold)); g.drawText (text (p, l->points[(size_t) point].second), r.removeFromTop (18), juce::Justification::centredRight, false); }
    }
    void laneDown (const juce::MouseEvent& e, juce::Component& c)
    {
        const auto* s = slot();
        if (! drawing || s == nullptr) return;
        const auto r = c.getLocalBounds().toFloat().reduced (8, 6);
        const auto& p = Fx::paramOf (s->type, aimed);
        point = -1;
        if (const auto* l = lane())
            for (size_t i = 0; i < l->points.size(); ++i)
                if (e.position.getDistanceFrom ({ r.getX() + r.getWidth() * (float) (l->points[i].first / length()), r.getBottom() - p.turn (l->points[i].second) * r.getHeight() }) < 9) point = (int) i;
        if (e.mods.isPopupMenu())
        {
            if (point >= 0) { const int gone = point; point = -1; edit ([&] (auto& ch) { auto& ls = ch[(size_t) picked].lanes; for (size_t k = 0; k < ls.size(); ++k) if (ls[k].param == aimed) { ls[k].points.erase (ls[k].points.begin() + gone); if (ls[k].points.empty()) ls.erase (ls.begin() + (long) k); break; } }); }
            return;
        }
        change();
        if (point < 0)
        {
            const double t = juce::jlimit (0.0, length(), (e.x - r.getX()) / r.getWidth() * length());
            const float v = p.value ((r.getBottom() - (float) e.y) / r.getHeight());
            auto ch = rack().chain();
            auto& ls = ch[(size_t) picked].lanes;
            auto it = std::find_if (ls.begin(), ls.end(), [this] (auto& l) { return l.param == aimed; });
            if (it == ls.end()) it = ls.insert (ls.end(), Fx::Lane { aimed, {} });
            const auto at = std::upper_bound (it->points.begin(), it->points.end(), t, [] (double x, auto& q) { return x < q.first; });
            point = (int) (at - it->points.begin());
            it->points.insert (at, { t, v });
            rack().set (ch);
            chain = rack().chain();
        }
    }
    void laneDrag (const juce::MouseEvent& e, juce::Component& c)
    {
        if (! drawing || point < 0 || slot() == nullptr) return;
        const auto r = c.getLocalBounds().toFloat().reduced (8, 6);
        auto ch = rack().chain();
        for (auto& l : ch[(size_t) picked].lanes)
            if (l.param == aimed && point < (int) l.points.size())
            {
                const double lo = point > 0 ? l.points[(size_t) point - 1].first : 0.0, hi = point + 1 < (int) l.points.size() ? l.points[(size_t) point + 1].first : length();
                l.points[(size_t) point] = { juce::jlimit (lo, juce::jmax (lo, hi), (e.x - r.getX()) / r.getWidth() * length()), Fx::paramOf (ch[(size_t) picked].type, aimed).value ((r.getBottom() - (float) e.y) / r.getHeight()) };
            }
        rack().set (ch);
        chain = rack().chain();
    }

    // ---- menus
    void addMenu()
    {
        if (chain.size() >= (size_t) Fx::maxSlots) { tell ("Una catena ha al massimo "_u + juce::String (Fx::maxSlots) + " effetti."); return; }
        juce::PopupMenu m;
        for (size_t i = 0; i < Fx::types().size(); ++i) m.addItem ((int) i + 1, Fx::types()[i].name + "  -  " + Fx::types()[i].good);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&add), [safe = SafePointer<FxView> (this)] (int k)
        {
            if (k <= 0 || safe == nullptr) return;
            safe->session.reset();
            safe->picked = (int) safe->chain.size();
            safe->edit ([k] (auto& c) { c.push_back (Fx::newSlot (k - 1)); });
        });
    }

    void slotMenu (int i)
    {
        const auto s = chain[(size_t) i];
        const auto part = piece ? piece (track()) : std::pair { 0.0, 0.0 };
        juce::PopupMenu m, keys;
        keys.addItem (100, "Se stesso", true, s.key < 0);
        for (int k = 0; k < song.count; ++k) if (k != track()) keys.addItem (101 + k, juce::String (k + 1) + ". " + (title ? title (k) : juce::String()), true, s.key == k);
        if (s.type == Fx::typeIndex ("compressor")) m.addSubMenu ("Obbedisce a (sidechain)", keys);
        if (s.type == Fx::typeIndex ("autopitch")) m.addItem (1, "Trova la tonalità"_u);
        m.addItem (2, "In parallelo con quello sopra", i > 0, s.parallel);
        m.addItem (3, "Tieni il volume come prima dell'effetto", true, s.level);
        m.addItem (4, part.second > part.first ? "Solo sul pezzo scelto (da " + number (part.first, 1) + " a " + number (part.second, 1) + " s)" : juce::String ("Solo su un pezzo: prima selezionalo in Tracce"), part.second > part.first);
        m.addItem (5, "Su tutto il brano", ! s.spans.empty());
        m.addSeparator();
        m.addItem (6, "Ascolta solo questo effetto (spegne gli altri)", chain.size() > 1);
        m.addItem (7, "Accendi tutti");
        m.addItem (8, "Valori di partenza");
        m.addSeparator();
        m.addItem (9, "Sposta su", i > 0);
        m.addItem (10, "Sposta giù"_u, i + 1 < (int) chain.size());
        m.addItem (11, "Duplica", chain.size() < (size_t) Fx::maxSlots);
        m.addItem (12, "Togli");
        m.showMenuAsync (juce::PopupMenu::Options(), [safe = SafePointer<FxView> (this), i, uid = s.uid, part] (int k)
        {
            if (k <= 0 || safe == nullptr || i >= (int) safe->chain.size() || safe->chain[(size_t) i].uid != uid) return;
            if (k == 1) { safe->findKey (i); return; }
            if (k == 9 || k == 10) { safe->move (i, i + (k == 9 ? -1 : 1)); return; }
            safe->edit ([&] (Fx::Chain& c)
            {
                auto& x = c[(size_t) i];
                if (k >= 100) x.key = k == 100 ? -1 : k - 101;
                if (k == 2) x.parallel = ! x.parallel;
                if (k == 3) x.level = ! x.level;
                if (k == 4) x.spans.push_back (part);
                if (k == 5) x.spans.clear();
                if (k == 6 || k == 7) for (auto& o : c) o.on = k == 7 || o.uid == uid;
                if (k == 8) { const auto fresh = Fx::newSlot (x.type); x.v = fresh.v; x.mods.clear(); x.lanes.clear(); }
                if (k == 11) { auto copy = x; copy.uid = 0; c.insert (c.begin() + i + 1, copy); }
                if (k == 12) c.erase (c.begin() + i);
            });
        });
    }

    void knobMenu (int k)
    {
        const auto* s = slot();
        if (s == nullptr) return;
        aimed = k;
        const auto& p = Fx::paramOf (s->type, k);
        const Fx::Mod* now = nullptr;
        for (auto& m : s->mods) if (m.param == k) now = &m;
        static const float rates[] { 0.1f, 0.25f, 0.5f, 1, 2, 4, 8 }, depths[] { 0.05f, 0.1f, 0.2f, 0.35f, 0.5f, 1, -0.2f, -0.5f };
        juce::PopupMenu m, waves, speed, depth;
        m.addSectionHeader (p.name);
        m.addItem (1, "Disegna nel tempo");
        m.addItem (2, "Cancella il disegno", lane() != nullptr);
        const juce::StringArray names { "Onda morbida", "Triangolo", "Acceso e spento", "A caso", "Segue il volume del suono" };
        for (int w = 0; w < names.size(); ++w) waves.addItem (10 + w, names[w], true, now != nullptr && now->source == w);
        m.addSubMenu ("Falla muovere da sola", waves);
        if (now != nullptr)
        {
            for (int w = 0; w < 7; ++w) speed.addItem (20 + w, number (rates[w], 2) + " volte al secondo", true, std::abs (now->rate - rates[w]) < 0.001f);
            for (int w = 0; w < 8; ++w) depth.addItem (30 + w, number (depths[w] * 100, 0, true) + "% della manopola", true, std::abs (now->depth - depths[w]) < 0.001f);
            m.addSubMenu ("Quanto in fretta", speed, now->source != 4);
            m.addSubMenu ("Quanto", depth);
            m.addItem (3, "Fermala");
        }
        m.addItem (4, "Valore di partenza");
        m.showMenuAsync (juce::PopupMenu::Options(), [safe = SafePointer<FxView> (this), k, uid = s->uid] (int r)
        {
            if (r <= 0 || safe == nullptr || safe->slot() == nullptr || safe->slot()->uid != uid) return;
            if (r == 1) { safe->drawing = true; safe->layoutKnobs(); return; }
            const int at = safe->picked;
            safe->edit ([&] (Fx::Chain& c)
            {
                auto& x = c[(size_t) at];
                auto mod = std::find_if (x.mods.begin(), x.mods.end(), [k] (auto& q) { return q.param == k; });
                if (r == 2) x.lanes.erase (std::remove_if (x.lanes.begin(), x.lanes.end(), [k] (auto& l) { return l.param == k; }), x.lanes.end());
                if (r == 3 && mod != x.mods.end()) x.mods.erase (mod);
                if (r == 4) x.v[(size_t) k] = Fx::newSlot (x.type).v[(size_t) k];
                if (r >= 10 && r < 20) { if (mod == x.mods.end()) mod = x.mods.insert (x.mods.end(), Fx::Mod { k }); mod->source = r - 10; }
                if (r >= 20 && r < 30 && mod != x.mods.end()) mod->rate = rates[r - 20];
                if (r >= 30 && mod != x.mods.end()) mod->depth = depths[r - 30];
            });
        });
    }

    // The sound as it arrives at these effects, rendered apart. shortcut: on the window's thread, some seconds for a long song; move to a thread if it bothers.
    juce::AudioBuffer<float> source()
    {
        juce::MouseCursor::showWaitCursor();
        auto x = song.bounce (song.rate, track(), bus(), true);
        juce::MouseCursor::hideWaitCursor();
        return x;
    }

    void findKey (int i)
    {
        const auto x = source();
        const int key = x.getNumSamples() > 0 ? FxLab::findKey (x, song.rate) : -1;
        if (key < 0) { tell ("Non trovo una tonalità sicura: sceglila a mano."_u); return; }
        edit ([&] (auto& c) { c[(size_t) i].v[Fx::AutoPitch::key] = (float) (key % 12); c[(size_t) i].v[Fx::AutoPitch::scale] = key < 12 ? 1.0f : 2.0f; });
        tell ("Tonalità trovata: "_u + Ui::noteName (key % 12, false) + (key < 12 ? " maggiore." : " minore.") + " Controlla a orecchio: tonalità vicine si somigliano."_u);
    }

    void usePreset (const juce::String& json)
    {
        Fx::Chain c; juce::String name;
        if (const auto e = Fx::readPreset (json, c, name); e.isNotEmpty()) { tell ("Preset non valido: " + e); return; }
        session.reset(); picked = 0;
        edit ([&] (auto& now) { now = c; });
        tell ("Preset: " + name + ". Annulla riporta la catena di prima.");
    }

    void presetMenu()
    {
        juce::PopupMenu m;
        m.addSectionHeader ("Pronti");
        const auto& ready = Fx::factory();
        for (size_t i = 0; i < ready.size(); ++i) m.addItem (100 + (int) i, ready[i].first);
        auto mine = presetFolder().findChildFiles (juce::File::findFiles, false, "*.json");
        mine.sort();
        if (! mine.isEmpty()) m.addSectionHeader ("I tuoi");
        for (int i = 0; i < mine.size(); ++i) m.addItem (1000 + i, mine[i].getFileNameWithoutExtension());
        m.addSeparator();
        m.addItem (1, "Salva questa catena come preset...", ! chain.empty());
        m.addItem (2, "Esporta in un file...", ! chain.empty());
        m.addItem (3, "Importa da un file...");
        m.addSeparator();
        m.addItem (4, "Applica questa catena a file audio...", ! chain.empty() && ! busy);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&presets), [safe = SafePointer<FxView> (this), mine] (int k)
        {
            if (k <= 0 || safe == nullptr) return;
            if (k >= 1000) safe->usePreset (mine[k - 1000].loadFileAsString());
            else if (k >= 100) safe->usePreset (Fx::factory()[(size_t) (k - 100)].second);
            else if (k == 4) safe->batch();
            else safe->file (k);
        });
    }

    void file (int k) // 1 save among mine, 2 export, 3 import
    {
        presetFolder().createDirectory();
        const bool save = k != 3;
        const auto from = k == 1 ? presetFolder().getChildFile ("Nuovo preset.json") : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile (save ? "Preset effetti.json" : "");
        chooser = std::make_unique<juce::FileChooser> (save ? "Salva il preset" : "Importa un preset", from, "*.json");
        chooser->launchAsync (save ? juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting : juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [this, save] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (f == juce::File()) return;
            if (! save) { usePreset (f.loadFileAsString()); return; }
            const auto to = f.withFileExtension ("json");
            tell (to.replaceWithText (Fx::presetJson (rack().chain(), to.getFileNameWithoutExtension())) ? "Preset salvato: " + to.getFullPathName() : "ERRORE: non riesco a scrivere " + to.getFullPathName());
        });
    }

    void batch() // the chain on many files, each written next to itself with a new name
    {
        chooser = std::make_unique<juce::FileChooser> ("Scegli i file da elaborare", juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.mp3;*.flac;*.ogg;*.aif;*.aiff");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems, [this] (const juce::FileChooser& fc)
        {
            const auto files = fc.getResults();
            if (files.isEmpty() || busy) return;
            begin();
            std::thread ([safe = SafePointer<FxView> (this), files, c = rack().chain(), bpm = song.bpm.load(), end = stop, count = done]
            {
                int good = 0;
                for (auto& f : files)
                {
                    if (*end) return;
                    const auto x = readAudioFile (f, 48000.0, 1800.0);
                    if (x.getNumSamples() > 0 && writeWav (FxLab::apply (x, 48000.0, c, bpm), 48000.0, f.getSiblingFile (f.getFileNameWithoutExtension() + "-effetti.wav").getNonexistentSibling())) ++good;
                    ++*count;
                }
                juce::MessageManager::callAsync ([safe, good, all = files.size()] { if (safe != nullptr) { safe->finish(); safe->tell (juce::String (good) + " file su " + juce::String (all) + " elaborati, accanto agli originali (nome-effetti.wav)."); } });
            }).detach();
        });
    }

    // ---- Migliora
    void improveMenu()
    {
        if (busy) { stop->store (true); tell ("Mi fermo e tengo quello che ho provato finora."); return; }
        juce::PopupMenu m, aims;
        m.addItem (1, "Cerca i problemi e prova a correggerli");
        const auto dir = FxLab::memoryFolder().getChildFile ("profili");
        auto files = dir.findChildFiles (juce::File::findFiles, false, "*.json");
        files.sort();
        for (int i = 0; i < files.size(); ++i) aims.addItem (100 + i, files[i].getFileNameWithoutExtension());
        m.addSubMenu ("Avvicina il suono a", aims, ! files.isEmpty());
        m.addItem (2, "Crea un riferimento da un file audio...");
        m.addSeparator();
        m.addItem (3, "Apri la memoria degli esperimenti");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&improve), [safe = SafePointer<FxView> (this), files, dir] (int k)
        {
            if (k <= 0 || safe == nullptr) return;
            if (k == 1) safe->explore ({});
            else if (k == 2) safe->newAim();
            else if (k == 3) { FxLab::memoryFolder().createDirectory(); FxLab::memoryFolder().startAsProcess(); }
            else safe->explore (files[k - 100]);
        });
    }

    void newAim()
    {
        chooser = std::make_unique<juce::FileChooser> ("Un suono da prendere a riferimento", juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*.wav;*.mp3;*.flac;*.ogg;*.aif;*.aiff");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            const auto f = fc.getResult();
            if (f == juce::File()) return;
            const auto x = readAudioFile (f, 48000.0, 600.0);
            if (x.getNumSamples() == 0) { tell ("Non riesco a leggere " + f.getFileName() + "."); return; }
            const auto to = FxLab::memoryFolder().getChildFile ("profili/" + f.getFileNameWithoutExtension() + ".json");
            tell (to.create().wasOk() && to.replaceWithText (juce::JSON::toString (FxLab::analyse (x, 48000.0).toVar())) ? "Riferimento pronto: " + f.getFileNameWithoutExtension() + ". Ora scegli Migliora, Avvicina il suono a." : "ERRORE: non riesco a scrivere " + to.getFullPathName());
        });
    }

    void explore (const juce::File& profile)
    {
        auto x = source();
        if (x.getNumSamples() < (int) song.rate || x.getMagnitude (0, x.getNumSamples()) < 1e-4f) { tell ("Qui non c'è ancora un suono da misurare: serve almeno un secondo."_u); return; }
        FxLab::Features aim;
        const bool aimed = profile.existsAsFile();
        if (aimed) aim = FxLab::Features::fromVar (juce::JSON::parse (profile.loadFileAsString()));
        begin();
        std::thread ([safe = SafePointer<FxView> (this), x = std::move (x), rate = song.rate, bpm = song.bpm.load(), name = target.getText(), aimed, aim, folder = memory, end = stop, count = done, at = where]
        {
            auto s = std::make_shared<FxLab::Session> (FxLab::explore (x, rate, name, aimed ? &aim : nullptr, 24, bpm, folder, end.get(), count.get()));
            juce::MessageManager::callAsync ([safe, s, at]
            {
                if (safe == nullptr) return;
                safe->finish();
                if (safe->where != at) { safe->tell ("Prove finite e salvate nella memoria."); return; }
                if (s->trials.empty()) { safe->tell ("Nessuna prova riuscita."); return; }
                safe->session = s;
                for (auto& o : safe->offers) { o.used = false; o.vote = 0; for (auto* b : { &o.use, &o.good, &o.bad }) b->setToggleState (false, juce::dontSendNotification); }
                safe->layoutKnobs();
            });
        }).detach();
    }

    void begin() { busy = true; stop = std::make_shared<std::atomic<bool>> (false); done = std::make_shared<std::atomic<int>> (0); repaint(); }
    void finish() { busy = false; improve.setButtonText ("Migliora"); repaint(); }

    void useOffer (size_t i)
    {
        for (auto& o : offers) { o.used = false; o.use.setToggleState (false, juce::dontSendNotification); }
        offers[i].used = true; offers[i].use.setToggleState (true, juce::dontSendNotification);
        const auto keep = session;
        picked = 0;
        edit ([&] (auto& c) { c = keep->trials[i].chain; for (auto& s : c) s.uid = 0; });
        tell ("Ascoltala, poi confrontala con Originale. Annulla riporta la catena di prima.");
    }
    void rate (size_t i, int v)
    {
        offers[i].vote = v;
        offers[i].good.setToggleState (v > 0, juce::dontSendNotification); offers[i].bad.setToggleState (v < 0, juce::dontSendNotification);
        tell (FxLab::vote (session->trials[i].id, v, {}, memory) ? "Segnato: ne terrò conto nelle prossime prove."_u : "ERRORE: non riesco a scrivere la memoria."_u);
    }
    void paintOffers (juce::Graphics& g)
    {
        g.setColour (Ui::text);
        g.setFont (Ui::font (16.0f, Ui::semibold));
        juce::String found;
        for (auto& p : session->problems) found << p.text << " ";
        g.drawText (juce::String ((int) session->trials.size()) + " catene provate a pari volume", headArea.withRight (editor.getRight() - 120).removeFromLeft (280), juce::Justification::centredLeft, true);
        g.setColour (Ui::dim);
        g.setFont (Ui::font (13.0f));
        g.drawFittedText (found.isEmpty() ? juce::String ("Nessun problema misurato.") : "Misurato: " + found.trim(), headArea.withRight (editor.getRight() - 120).withTrimmedLeft (290), juce::Justification::centredLeft, 2, 0.8f);
        for (size_t i = 0; i < juce::jmin (offers.size(), session->trials.size()); ++i)
        {
            const auto& t = session->trials[i];
            auto r = offers[i].area.withTrimmedRight (284);
            juce::StringArray names;
            for (auto& s : t.chain) names.add (Fx::types()[(size_t) s.type].name);
            g.setColour (Ui::text);
            g.setFont (Ui::font (14.0f, Ui::semibold));
            g.drawText (juce::String ((int) i + 1) + ". " + names.joinIntoString (" > "), r.removeFromTop (r.getHeight() / 2), juce::Justification::bottomLeft, true);
            g.setColour (Ui::dim);
            g.setFont (Ui::font (12.5f));
            g.drawText ("Distanza dall'obiettivo: da " + number (session->start, 1) + " a " + number (t.distance, 1) + ". Ipotesi: " + t.why, r, juce::Justification::topLeft, true);
        }
    }

    void tell (const juce::String& s) { if (say) say (s); }

    static constexpr double seconds = 4.0; // shown by the echo and room graph
    Song& song;
    int where = 1, picked = 0, aimed = 0, point = -1;
    double last = -1;                      // where the last knob move was written
    bool drawing = false, busy = false;
    Fx::Chain chain;
    std::vector<float> measured, curve;
    std::array<std::array<float, 120>, 2> spectrum {};
    std::array<std::pair<float, float>, 180> trail {}; // six seconds of pitch: note, correction
    size_t trailAt = 0;
    juce::dsp::FFT fft { 12 };
    juce::Rectangle<int> info, editor, headArea;
    juce::ComboBox target, output;
    juce::TextButton add { "Aggiungi effetto" }, original { "Originale (confronto)" }, presets { "Preset" }, improve { "Migliora" }, solo { "Solo" }, graphButton { "Grafico" }, laneButton { "Nel tempo" }, closeOffers { "Chiudi" };
    juce::ToggleButton everywhere { "su tutto il brano" };
    std::array<juce::Slider, Song::busCount> sends;
    juce::Slider busGain;
    std::array<std::unique_ptr<Knob>, Fx::values> knobs;
    List list { *this };
    GraphView graph { *this };
    std::array<Offer, 5> offers;
    std::shared_ptr<FxLab::Session> session; // what the last search found, while it is on screen
    std::shared_ptr<std::atomic<bool>> stop = std::make_shared<std::atomic<bool>> (false);
    std::shared_ptr<std::atomic<int>> done = std::make_shared<std::atomic<int>> (0);
    std::unique_ptr<juce::FileChooser> chooser;
};
