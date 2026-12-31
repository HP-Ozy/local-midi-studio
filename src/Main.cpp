#include <juce_audio_utils/juce_audio_utils.h>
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
#include "Grid.h"
#include "Notes.h"
#include "Patterns.h"
#include "Look.h"
#include "FxView.h"

class MainComponent : public juce::AudioAppComponent,
                      private juce::MidiInputCallback,
                      private juce::MidiKeyboardState::Listener,
                      private juce::Timer
{
public:
    MainComponent()
        : keyboard (keyboardState),
          selector (deviceManager, 0, 1, 2, 2, true, false, true, false) // 0..1 input: the microphone for voice takes
    {
        auto saved = juce::XmlDocument::parse (settingsFile());
        setAudioChannels (1, 2, saved.get());
        enableAllMidiInputs();
        deviceManager.addMidiInputDeviceCallback ({}, this);
        keyboardState.addListener (this);

        song.count = 2; // track 1 = keys, track 2 = drums (the pads always play it)
        const juce::StringArray waves { "Sinusoide", "Dente di sega", "Quadra", "Triangolare", "Rumore", "Impulso" }; // index = SynthParams::wave
        addCombo (wave, "Forma d'onda", waves, &SynthParams::wave);
        addCombo (filterType, "Filtro", { "Passa-basso", "Passa-alto", "Passa-banda" }, &SynthParams::filterType);
        addCombo (lfoTarget, "LFO su", { "Intonazione", "Filtro", "Volume", "Larghezza" }, &SynthParams::lfoTarget); // mod wheel adds to LFO depth
        addKnob ("Semitoni",    "tune",      -24.0, 24.0,  &SynthParams::tune);
        addKnob ("Fine",        "fine",      -100,  100,   &SynthParams::fine);
        addKnob ("Larghezza",   "pulseWidth", 0.05,  0.95,  &SynthParams::pulseWidth); // pulse wave only
        addCombo (osc2WaveBox, "Onda 2", waves, &SynthParams::osc2Wave);
        addKnob ("Semitoni 2",  "osc2Tune",  -24.0, 24.0,  &SynthParams::osc2Tune);
        addKnob ("Fine 2",      "osc2Fine",  -100,  100,   &SynthParams::osc2Fine);
        addKnob ("Miscela",     "osc2Mix",    0.0,  1.0,   &SynthParams::osc2Mix);
        shapeView.params = [this]() -> SynthParams& { return sel().params; };
        addAndMakeVisible (shapeView);
        addKnob ("Attacco",     "attack",    0.001, 5.0,   &SynthParams::attack,    0.3);
        addKnob ("Decadimento", "decay",     0.001, 5.0,   &SynthParams::decay,     0.5);
        addKnob ("Tenuta",      "sustain",   0.0,   1.0,   &SynthParams::sustain);
        addKnob ("Rilascio",    "release",   0.001, 8.0,   &SynthParams::release,   0.5);
        addKnob ("Cutoff",      "cutoff",    20.0,  20000, &SynthParams::cutoff,    1000);
        addKnob ("Risonanza",   "resonance", 0.5,   10.0,  &SynthParams::resonance, 2.0);
        addKnob ("Velocità"_u, "lfoRate",  0.1,   20.0,  &SynthParams::lfoRate,   3.0);
        addKnob ("Profondità"_u, "lfoDepth", 0.0, 1.0,   &SynthParams::lfoDepth);
        addKnob ("Volume",      "gain",      0.0,   1.0,   &SynthParams::gain);
        addKnob ("Pan",         "pan",      -1.0,   1.0,   &SynthParams::pan);
        addKnob ("Distorsione", "drive",     0.0,   36.0,  &SynthParams::drive); // dB into the safety clip = saturation
        addKnob ("Chorus",       "chorusMix",     0.0,  1.0, &SynthParams::chorusMix);
        addKnob ("Tempo eco",    "delayTime",     0.02, 1.5, &SynthParams::delayTime, 0.3);
        addKnob ("Ritorno eco",  "delayFeedback", 0.0,  0.9, &SynthParams::delayFeedback);
        addKnob ("Eco",          "delayMix",      0.0,  1.0, &SynthParams::delayMix);
        addKnob ("Stanza",       "reverbSize",    0.0,  1.0, &SynthParams::reverbSize);
        addKnob ("Riverbero",    "reverbMix",     0.0,  1.0, &SynthParams::reverbMix);
        for (auto& gr : soundGroups())
            for (auto& key : gr.keys)
                for (auto id : { juce::Slider::rotarySliderFillColourId, juce::Slider::thumbColourId }) knobs_[key].slider->setColour (id, gr.colour);
        midiMap = MidiMap::fromJson (midiMapFile().loadFileAsString());
        updateKnobLabels();
        { // the seven main controls
            auto percent = [] (double v) { return juce::String (juce::roundToInt (v * 100)) + "%"; };
            auto side = [] (double v) { const int p = juce::roundToInt (std::abs (v) * 100); return p == 0 ? juce::String ("Centro") : juce::String (p) + (v < 0 ? "% sin." : "% des."); };
            auto hertz = [] (double v) { return v < 1000 ? juce::String (juce::roundToInt (v)) + " Hz" : juce::String (v / 1000, 1).replaceCharacter ('.', ',') + " kHz"; };
            auto time = [] (double v) { return v < 1 ? juce::String (juce::roundToInt (v * 1000)) + " ms" : juce::String (v, 1).replaceCharacter ('.', ',') + " s"; };
            auto add = [this] (const char* key, const juce::String& name, const juce::String& hint, std::function<juce::String (double)> f)
            {
                auto* s = mainSliders.add (new Ui::SoundSlider (name, hint, *knobs_.at (key).slider, std::move (f)));
                s->slider.addMouseListener (this, false); // right-click -> MIDI Learn, like its knob
                addAndMakeVisible (s);
            };
            add ("gain",      "Volume",    "Quanto è forte"_u,    percent);
            add ("pan",       "Pan",       "Sinistra o destra",     side);
            add ("cutoff",    "Cutoff",    "Da cupo a brillante",   hertz);
            add ("attack",    "Attacco",   "Quanto in fretta parte", time);
            add ("release",   "Rilascio",  "Quanto dura la coda",   time);
            add ("reverbMix", "Riverbero", "Effetto stanza",        percent);
            add ("delayMix",  "Eco",       "Ripetizioni del suono", percent);
        }

        // Top bar
        Ui::style (fileButton, "");
        Ui::style (undoButton, "icon", "undo");
        Ui::style (redoButton, "icon", "redo");
        Ui::style (backButton, "icon", "back");
        Ui::style (forwardButton, "icon", "forward");
        Ui::style (stopButton, "icon", "stop");
        Ui::style (playButton, "pill", "play");
        Ui::style (recButton, "record", "dot");
        for (auto* b : { &keysSource, &voiceSource }) { Ui::style (*b, "segment"); b->onClick = [this, b] { setVoiceSource (b == &voiceSource); }; }
        for (auto [b, title] : { std::pair<juce::Button*, const char*> { &undoButton, "Annulla" }, { &redoButton, "Ripeti" }, { &stopButton, "Ferma (di nuovo: torna all'inizio)" },
                                 { &backButton, "Indietro di una battuta (freccia sinistra; Home: inizio del brano)" }, { &forwardButton, "Avanti di una battuta (freccia destra)" } })
        { b->setTitle (title); b->setTooltip (title); }
        playButton.setTooltip ("Ascolta il brano (barra spaziatrice)");
        recButton.setTooltip ("Registra nella traccia selezionata, dopo una battuta di attesa");
        keysSource.setTooltip ("Registra le note: tastiera MIDI, tasti del computer o piano sullo schermo");
        voiceSource.setTooltip ("Registra il microfono");
        recButton.onClick = [this] { if (recording) stopAll(); else startRecording (recordVoice); };
        playButton.onClick = [this] { if (playing || recording) pausePlayback(); else startPlayback(); };
        stopButton.onClick = [this] { if (playing || recording || preview.playing()) stopAll(); else seek (0.0); }; // already stopped: back to bar 1
        backButton.onClick = [this] { skipBar (-1); };
        forwardButton.onClick = [this] { skipBar (1); };
        for (auto* b : { &backButton, &forwardButton }) b->setRepeatSpeed (400, 150); // held down: keeps going
        undoButton.onClick = [this] { undo (false); };
        redoButton.onClick = [this] { undo (true); };
        fileButton.onClick = [this] { showFileMenu(); };
        fileButton.setTooltip ("Nuovo brano, apri, salva, esporta, file MIDI");
        masterVolume.setRange (0.0, 1.0);
        masterVolume.setValue (song.master.load(), juce::dontSendNotification);
        masterVolume.onValueChange = [this] { song.master = (float) masterVolume.getValue(); repaint (masterText); };
        masterVolume.setTitle ("Volume generale");
        masterVolume.setTooltip ("Volume di tutte le tracce, anche nel brano esportato");
        Ui::style (micButton, "white");
        micButton.onClick = [this] { openSettings(); };

        // Tabs, tempo, bars
        for (auto [b, v] : { std::pair<juce::Button*, int> { &tracksTab, 0 }, { &playlistTab, 3 }, { &editNotesButton, 1 }, { &voiceTab, 5 }, { &fxTab, 6 }, { &splitTab, 4 } })
        { Ui::style (*b, "tab"); b->onClick = [this, v = v] { showView (v); }; }
        tracksTab.setTooltip ("Le tracce nel tempo: scegli, silenzia, trascina file audio");
        playlistTab.setTooltip ("Pattern disposti lungo il brano: clicca per metterne uno, trascina per spostarlo, tasto destro per duplicare o eliminare");
        editNotesButton.setTooltip ("Le note della traccia selezionata");
        voiceTab.setTooltip ("Registra la voce, correggi l'intonazione e cambia le note cantate");
        fxTab.setTooltip ("Gli effetti di ogni traccia, dei gruppi e di tutto il brano: intonazione, equalizzatori, compressore, nastro, eccitatore, riverbero, eco");
        splitTab.setTooltip ("Divide una canzone finita nei suoi elementi: basso, chitarra, piano, voce, ogni tamburo e piatto");
        bpmSlider.setValue (juce::roundToInt (song.bpm.load()), juce::dontSendNotification);
        bpmSlider.onValueChange = [this] { setTempo (bpmSlider.getValue()); };
        loopBars.setValue (songBars, juce::dontSendNotification);
        loopBars.setTooltip ("Quante battute mostrare, scrivere e ripetere in loop");
        loopBars.onValueChange = [this] { barsChanged(); };
        clickToggle.setToggleState (song.metronome.load(), juce::dontSendNotification);
        clickToggle.onClick = [this] { song.metronome = clickToggle.getToggleState(); };
        loopToggle.setTooltip ("Ripete le battute scelte, in ascolto e in registrazione (ogni giro si aggiunge al precedente)");
        loopToggle.onClick = [this]
        {
            if (recording) { loopToggle.setToggleState (! loopToggle.getToggleState(), juce::dontSendNotification); log ("Prima ferma la registrazione."); return; }
            resumeIfPlaying();
            songView.repaint();
        };

        // Tracks
        songView.title = [this] (int i) { return trackTitle (i); };
        songView.subtitle = [this] (int i) { return trackSubtitle (i); };
        songView.bars = [this] { return songBars; };
        songView.looping = [this] { return loopSeconds(); };
        songView.onSelect = [this] (int i) { selectTrack (i); };
        songView.onSeek = [this] (double t) { seek (t); };
        songView.onDropAudio = [this] (const juce::File& f, int track, double at) { return dropAudio (f, track, at); };
        songView.onRegionEdit = [this] (int track, int region, int what, double at) { return editRegion (track, region, what, at); };
        songView.onWrite = [this] (int i) { selectTrack (i); showView (1); };
        songView.onExample = [this] { openExample(); };
        history.mixer = [this] { return std::any (song.mixer()); };
        fxView.onChange = [this] { history.changed (std::any (song.mixer())); };
        fxView.onTrack = [this] (int i) { selectTrack (i); };
        fxView.title = [this] (int i) { return trackTitle (i); };
        fxView.place = [this] { return playing ? song.position.load() : cue; };
        fxView.say = [this] (const juce::String& s) { log (s); };
        fxView.piece = [this] (int i) // the audio region selected in Tracce
        {
            if (const int t = songView.selTrack, k = songView.selRegion; t >= 0 && t < song.count && (i < 0 || i == t) && k >= 0 && k < song.tracks[(size_t) t]->audio.count)
            { const auto& r = song.tracks[(size_t) t]->audio.regions[(size_t) k]; return std::pair { (double) r.start.load() / song.rate, (double) r.end() / song.rate }; }
            return std::pair { 0.0, 0.0 };
        };
        songView.onAddTrack = [this]
        {
            if (recording) { log ("Prima ferma la registrazione."); return; }
            if (song.count >= Song::maxTracks) { log ("Tutte le " + juce::String (Song::maxTracks) + " tracce sono in uso."); return; }
            ++song.count; // engines exist already: nothing is allocated for the audio thread
            selectTrack (song.count - 1);
            songView.reveal (song.count - 1);
        };
        songView.onTrackMenu = [this] (int i)
        {
            juce::PopupMenu m;
            m.addItem (1, "Elimina la traccia " + juce::String (i + 1), i > drumTrack); // tracks 1 (keys) and 2 (drums the pads play) stay
            m.addItem (2, "Svuota la traccia " + juce::String (i + 1) + " (note e audio)");
            m.showMenuAsync (juce::PopupMenu::Options(), [this, i] (int item) { if (item == 1) deleteTrack (i); else if (item == 2) clearTrack (i); });
        };

        // Notes, playlist, voice: the row above the view
        Ui::style (patternMenuButton, "");
        patternMenuButton.setTooltip ("Nuovo, copia, rinomina, elimina il pattern, o cambia la sua durata");
        patternMenuButton.onClick = [this] { patternMenu(); };
        patternBox.setTooltip ("Il pattern attuale: Note e Registra lo modificano, la playlist lo dispone nel brano");
        patternBox.onChange = [this] { if (const int k = patternBox.getSelectedId() - 1; k >= 0 && k != pats.current) selectPattern (k); };
        Ui::style (repeatBarButton, "");
        repeatBarButton.setTooltip ("Copia questa battuta in tutte le successive, al posto di quello che c'era (Annulla torna indietro)");
        repeatBarButton.onClick = [this]
        {
            Grid::repeatBar (grid.notes, grid.bar, barsShown(), song.barSeconds());
            commitNotes (grid.notes);
        };
        Ui::style (rollButton, "");
        rollButton.setTooltip ("Piano roll: sposta e allunga le note, cambia quanto sono forti, scegli la griglia");
        rollButton.onClick = [this] { rollOn = ! rollOn; showView (1); };
        Ui::style (quantizeButton, "");
        quantizeButton.setButtonText ("Metti a tempo");
        quantizeButton.setTooltip ("Sposta le note della traccia sul punto più vicino della griglia"_u);
        quantizeButton.onClick = [this] { quantizeTrack(); };
        for (auto [name, perBar] : { std::pair<const char*, int> { "1/4", 4 }, { "1/8", 8 }, { "1/16", 16 }, { "1/32", 32 }, { "1/8 terzina", 12 }, { "1/16 terzina", 24 } })
            gridBox.addItem (name, perBar); // id = steps per bar
        gridBox.setSelectedId (16, juce::dontSendNotification);
        gridBox.setTooltip ("Griglia del piano roll: dove si agganciano le note");
        gridBox.onChange = [this] { loadRoll (false); };
        barPicker.onPick = [this] (int b) { grid.bar = b; grid.repaint(); };
        grid.nameOf = [this] (int n) { return grid.drums ? drumLabel (n) : Ui::noteName (n); };
        grid.onScroll = [this] { repaint (hintArea); };
        grid.onCommit = [this] { commitNotes (grid.notes); };
        roll.onCommit = [this] { commitNotes (roll.notes); };
        playlistView.onEdit = [this] { patternsChanged(); };
        playlistView.onSeek = [this] (double bar) { seek (bar * song.barSeconds()); };
        playlistView.onOpen = [this] (int pattern) { selectPattern (pattern); showView (1); };
        playlistView.onMenu = [this] (int block, int item) { playlistEdit (block, item); };
        Ui::style (voiceButton, "red");
        Ui::style (autotuneButton, "");
        voiceButton.onClick = [this] { if (recording) stopAll(); else { setVoiceSource (true); startRecording (true); } };
        autotuneButton.setTooltip ("Autotune per la voce della traccia, già registrata o ancora da registrare. L'originale resta: Spento lo riporta"_u);
        autotuneButton.onClick = [this] { showAutotuneMenu (autotuneButton); };
        voicePage.record.onClick = voiceButton.onClick;
        voicePage.options.onClick = [this] { showAutotuneMenu (voicePage.options); };
        voicePage.autotune.onClick = [this]
        {
            auto s = song.tracks[(size_t) song.selected.load()]->audio.tune;
            s.mode = voicePage.autotune.getToggleState() ? 2 : 0;
            setAutotune (song.selected, s);
        };
        voiceView.onSeek = [this] (double t) { seek (t); };
        voiceView.onChange = [this] (int track, const Autotune::Settings& s) { setAutotune (track, s); };
        splitView.onChoose = [this] { chooseSplit(); };
        splitView.onSong = [this] (const juce::File& f) { startSplit (f); };
        splitView.onCancel = [this] { if (splitJob != nullptr) splitJob->cancel(); };
        splitView.onEarlier = [this] { showEarlierSplits(); };
        splitView.onOpen = [this] { openSplit(); };
        splitView.onPlay = [this] (const Separate::Element& e, double from) { playElement (e, from); };
        splitView.onAdd = [this] (const Separate::Element& e) { addElement (e); };

        // The selected track's sound, the piano, the pads
        keysBox.onChange = [this]
        {
            const int id = keysBox.getSelectedId();
            if (id == 1) { sel().setInstrument (nullptr); instrumentFiles[(size_t) song.selected.load()] = juce::File(); showInstrumentName(); }
            else if (id >= 100 && id - 100 < installedFiles.size()) loadInstrumentFile (installedFiles[id - 100]);
        };
        presetBox.setTextWhenNothingSelected ("Scegli un preset");
        presetBox.onChange = [this] { loadSelectedPreset(); };
        for (auto* b : { &savePresetButton, &allPadsButton, &learnPadsButton }) Ui::style (*b, "link");
        for (auto* b : { &libraryButton, &loadInstrumentButton, &allControlsButton, &higherButton, &lowerButton }) Ui::style (*b, "");
        savePresetButton.onClick = [this] { savePreset(); };
        loadInstrumentButton.onClick = [this] { chooseInstrument(); };
        libraryButton.onClick = [this] { showLibraryMenu(); };
        allControlsButton.setClickingTogglesState (true);
        allControlsButton.setTooltip ("Mostra ogni controllo: oscillatori, inviluppo, filtro, LFO, effetti");
        allControlsButton.onClick = [this] { updatePanels(); };
        higherButton.onClick = [this] { shiftPiano (12); };
        lowerButton.onClick = [this] { shiftPiano (-12); };
        keyboard.setMidiChannel (pianoChannel);
        pads.nameOf = [this] (int n) { return drumLabel (n); };
        pads.play = [this] (int pad, bool down) { if (down) keyboardState.noteOn (padChannel, pad, 0.8f); else keyboardState.noteOff (padChannel, pad, 0.0f); };
        pads.onAssign = [this] (int pad) { choosePadSound (pad); };
        pads.onLearnt = [this] { savePads(); updatePanels(); log ("Pad imparati e salvati: ora suonano la batteria."); };
        allPadsButton.onClick = [this] { pads.all = ! pads.all; savePads(); updatePanels(); loadRoll(); };
        learnPadsButton.setTooltip ("Collega i pad veri del tuo controller a questi sullo schermo");
        learnPadsButton.onClick = [this]
        {
            if (pads.learning >= 0) { pads.learning = -1; loadPads(); log ("Collegamento dei pad annullato."); }
            else { pads.learning = 0; log ("Colpisci sul controller il pad acceso in blu sullo schermo: 16 in ordine (il primo in basso a sinistra)."); }
            updatePanels();
        };
        loadPads();
        refreshPresetList();

        // Bottom bar and log
        for (auto* b : { &detailsButton, &logButton, &settingsButton }) Ui::style (*b, "plain");
        detailsButton.onClick = [this] { details = ! details; detailsButton.setButtonText (details ? "Nascondi dettagli" : "Dettagli tecnici"); };
        logButton.setTooltip ("Tutti i messaggi dell'app");
        logButton.onClick = [this] { monitor.setVisible (! monitor.isVisible()); if (monitor.isVisible()) monitor.toFront (false); }; // covers the view
        settingsButton.onClick = [this] { openSettings(); };
        monitor.setMultiLine (true);
        monitor.setReadOnly (true);
        monitor.setFont (juce::Font (juce::Font::getDefaultMonospacedFontName(), 14.0f, juce::Font::plain));

        for (auto* c : std::initializer_list<juce::Component*> { &fileButton, &undoButton, &redoButton, &backButton, &playButton, &stopButton, &forwardButton, &recButton, &keysSource, &voiceSource,
                                                                 &masterVolume, &tracksTab, &playlistTab, &editNotesButton, &voiceTab, &fxTab, &splitTab, &bpmSlider, &loopBars, &clickToggle, &loopToggle,
                                                                 &keysBox, &presetBox, &savePresetButton, &allPadsButton, &learnPadsButton, &libraryButton, &loadInstrumentButton, &allControlsButton,
                                                                 &higherButton, &lowerButton, &keyboard, &pads, &detailsButton, &logButton, &settingsButton })
        {
            if (c != &keyboard) c->setWantsKeyboardFocus (false); // the computer keys keep playing the on-screen piano
            addAndMakeVisible (c);
        }
        for (auto* c : std::initializer_list<juce::Component*> { &micButton, &songView, &playlistView, &grid, &roll, &voicePage, &voiceView, &splitView, &fxView, // one view at a time
                                                                 &patternBox, &patternMenuButton, &repeatBarButton, &rollButton, &quantizeButton, &gridBox, &barPicker, &voiceButton, &autotuneButton, &monitor })
        {
            c->setWantsKeyboardFocus (false);
            addChildComponent (c);
        }
        setWantsKeyboardFocus (true);              // Space and Delete work with the piano hidden (drums): the timer gives focus here
        setMouseClickGrabsKeyboardFocus (false);   // ...but a click on the background doesn't take it from the piano
        setVoiceSource (false);
        showView (0);
        updatePanels();
        if (deviceManager.getCurrentAudioDevice() == nullptr) juce::MessageManager::callAsync ([safe = SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->openSettings(); });
        refreshInstrumentBoxes();
        // "Local MIDI Studio.exe" <song.lmsong> opens that song; without it, the last kit. Never both: two async kit loads would race.
        const auto arg = juce::JUCEApplication::getCommandLineParameterArray()[0]; // Windows' own parsing: quotes and spaces handled
        const auto startSong = arg.isEmpty() ? juce::File() : juce::File::getCurrentWorkingDirectory().getChildFile (arg);
        if (startSong.hasFileExtension ("lmsong") && startSong.existsAsFile()) openSong (startSong);
        else loadDefaultKit();

        log ("Ingressi MIDI trovati e attivi: " + juce::String (juce::MidiInput::getAvailableDevices().size()) + ".", false);
        auto screen = juce::Rectangle<int> (1440, 940);
        if (const auto* d = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()) screen = d->userArea.reduced (10, 20);
        setSize (juce::jlimit (minWidth, 1440, screen.getWidth()), juce::jlimit (minHeight, 940, screen.getHeight()));
        startTimerHz (30); // smooth playhead
    }

    ~MainComponent() override
    {
        deviceManager.removeMidiInputDeviceCallback ({}, this);
        keyboardState.removeListener (this);
        *downloadCancel = true; // a running download stops and cleans up its partial file
        if (splitJob != nullptr) splitJob->cancel();
        stopAll();
        if (auto xml = deviceManager.createStateXml())
        {
            settingsFile().getParentDirectory().createDirectory();
            xml->writeTo (settingsFile());
        }
        shutdownAudio();
    }

    void prepareToPlay (int blockSize, double sampleRate) override
    {
        song.prepare (sampleRate, blockSize);
        preview.prepare (sampleRate);
        currentRate = sampleRate;
        for (auto* b : { &midi, &keysMidi, &padMidi }) b->ensureSize (MidiQueue::capacity * 16); // a full queue fits: no allocation in the callback
        micBuf.assign ((size_t) juce::jmax (blockSize, 1), 0.0f);
        const auto* d = deviceManager.getCurrentAudioDevice();
        hasMic = d != nullptr && d->getActiveInputChannels().countNumberOfSetBits() > 0;
    }

    void getNextAudioBlock (const juce::AudioSourceChannelInfo& info) override
    {
        const auto t0 = juce::Time::getHighResolutionTicks();
        const double now = MidiQueue::now();
        midi.clear(); keysMidi.clear(); padMidi.clear();
        queue.popInto (midi, info.numSamples, currentRate, now);
        router.split (midi, keysMidi, padMidi); // pads -> drum track, the rest -> the selected track
        const float* mic = nullptr; // the input arrives in channel 0 of the same buffer: keep it before the song overwrites it
        if (hasMic && info.numSamples <= (int) micBuf.size() && info.buffer->getNumChannels() > 0)
        {
            std::copy_n (info.buffer->getReadPointer (0, info.startSample), info.numSamples, micBuf.data());
            mic = micBuf.data();
        }
        song.render (*info.buffer, info.startSample, info.numSamples, keysMidi, now, drumTrack, &padMidi, mic);
        preview.render (*info.buffer, info.startSample, info.numSamples, song.master.load());

        // Callback time vs the time this buffer lasts: over 100 % is a guaranteed dropout (WASAPI shared reports none).
        const double ms = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - t0) * 1000.0;
        if (ms > worstBlockMs.load()) worstBlockMs = ms;
        if (ms > info.numSamples * 1000.0 / currentRate) ++overBudget;
    }

    void releaseResources() override {}

    // Knob groups of the full sound panel: title, accent colour, optional selector, knobs by parameter key.
    struct SoundGroup { juce::String title; juce::Colour colour; juce::ComboBox* combo; juce::StringArray keys; juce::Component* view = nullptr; };
    std::vector<SoundGroup> soundGroups()
    {
        return { { "Oscillatore",   Ui::amber,                 &wave,        { "tune", "fine", "pulseWidth" } },
                 { "Oscillatore 2", Ui::amber,                 &osc2WaveBox, { "osc2Tune", "osc2Fine", "osc2Mix" } },
                 { "Inviluppo",     Ui::green,                 nullptr,      { "attack", "decay", "sustain", "release" } },
                 { "Forma",         Ui::text,                  nullptr,      {}, &shapeView },
                 { "Filtro",        Ui::sky,                   &filterType,  { "cutoff", "resonance" } },
                 { "LFO",           juce::Colour (0xffb07ee8), &lfoTarget,   { "lfoRate", "lfoDepth" } },
                 { "Effetti",       Ui::pink,                  nullptr,      { "chorusMix", "delayTime", "delayFeedback", "delayMix", "reverbSize", "reverbMix" } },
                 { "Uscita",        Ui::text,                  nullptr,      { "drive", "gain", "pan" } } };
    }

    // Text drawn by paint, placed by resized.
    struct Text { juce::Rectangle<int> area; juce::String text; juce::Font font; juce::Colour colour; int align = juce::Justification::centredLeft; };

    void paint (juce::Graphics& g) override
    {
        g.fillAll (Ui::ground);
        g.setColour (Ui::panel);
        g.fillRect (getLocalBounds().removeFromTop (barH));
        g.fillRect (soundArea);
        g.setColour (Ui::ground);
        g.fillRoundedRectangle (recordArea.toFloat(), (float) recordArea.getHeight() / 2);
        if (needsMic) { g.setColour (juce::Colour (0xff5a2027)); g.fillRect (0, barH, getWidth(), noticeH); }
        for (auto& p : panels) { g.setColour (juce::Colour (0xff2c2f36)); g.fillRoundedRectangle (p.toFloat(), 8.0f); }
        g.setColour (trackColour (song.selected));
        g.fillRoundedRectangle (accentArea.toFloat(), 4.0f);
        for (auto& t : texts)
        {
            g.setColour (t.colour);
            g.setFont (t.font);
            g.drawText (t.text, t.area, t.align, true);
        }
        g.setColour (Ui::text);
        g.setFont (Ui::font (15.0f));
        g.drawText (juce::String (juce::roundToInt (masterVolume.getValue() * 100)) + "%", masterText, juce::Justification::centredRight, false);
        g.setFont (Ui::font (22.0f, Ui::semibold));
        g.drawText (placeText, placeArea.withTrimmedBottom (18), juce::Justification::centredLeft, false);
        g.setFont (Ui::font (13.0f));
        g.setColour (Ui::dim);
        g.drawText (placeHint, placeArea.withTrimmedTop (30), juce::Justification::centredLeft, false);
        if (view == 1 || view == 3 || (view == 5 && voiceView.isVisible()))
        {
            auto r = hintArea;
            g.setColour (Ui::text);
            g.setFont (Ui::font (16.0f, Ui::semibold));
            const auto title = view == 3 ? juce::String ("Playlist") : trackTitle (song.selected);
            g.drawText (title, r.removeFromLeft (juce::jmin (r.getWidth(), Ui::widthOf (title, g.getCurrentFont()) + 16)), juce::Justification::centredLeft, true);
            g.setColour (Ui::dim);
            g.setFont (Ui::font (15.0f));
            g.drawFittedText (viewHint(), r, juce::Justification::centredLeft, 2, 0.8f);
        }
        auto f = footArea; // bottom bar: audio state, then the last message
        g.setColour (audioState.colour);
        Ui::drawIcon (g, "check", f.removeFromLeft (24).toFloat().withSizeKeepingCentre (15, 13).translated (-3, 0), 2.0f);
        g.setFont (Ui::font (14.5f, Ui::semibold));
        g.setColour (audioState.colour == Ui::green ? Ui::text : audioState.colour);
        g.drawText (audioState.text, f.removeFromLeft (Ui::widthOf (audioState.text, g.getCurrentFont()) + 20), juce::Justification::centredLeft, false);
        g.setFont (Ui::font (14.5f));
        g.setColour (Ui::dim);
        for (auto& s : footItems) g.drawText (s, f.removeFromLeft (juce::jmin (f.getWidth(), Ui::widthOf (s, g.getCurrentFont()) + 20)), juce::Justification::centredLeft, true);
        g.setColour (Ui::text);
        g.drawText (message, f, juce::Justification::centredRight, true);
    }

    static constexpr int barH = 72, footH = 52, noticeH = 60, side = 20, minWidth = 1280, minHeight = 720;

    void resized() override
    {
        panels.clear();
        texts.clear();
        const auto label = Ui::font (15.0f), strong = Ui::font (15.0f, Ui::semibold);
        auto full = getLocalBounds();
        auto row44 = [] (juce::Rectangle<int> r) { return r.withSizeKeepingCentre (r.getWidth(), 44); };

        { // top bar: file, undo | transport, place, record (centred in what is left) | master
            auto bar = row44 (full.removeFromTop (barH)).reduced (side, 0);
            fileButton.setBounds (bar.removeFromLeft (56));
            bar.removeFromLeft (8);
            undoButton.setBounds (bar.removeFromLeft (44));
            bar.removeFromLeft (8);
            redoButton.setBounds (bar.removeFromLeft (44));
            masterText = bar.removeFromRight (48);
            masterVolume.setBounds (bar.removeFromRight (136));
            const auto name = "Volume generale";
            texts.push_back ({ bar.removeFromRight (Ui::widthOf (name, label) + 8), name, label, Ui::text });
            const int recW = recording ? 160 : 116, group = 268 + 112 + 12 + 14 + recW + 92 + 74;
            auto mid = bar.withSizeKeepingCentre (juce::jmin (group, bar.getWidth()), 44);
            backButton.setBounds (mid.removeFromLeft (44));
            mid.removeFromLeft (4);
            playButton.setBounds (mid.removeFromLeft (124).expanded (0, 2));
            mid.removeFromLeft (4);
            stopButton.setBounds (mid.removeFromLeft (44));
            mid.removeFromLeft (4);
            forwardButton.setBounds (mid.removeFromLeft (44));
            mid.removeFromLeft (20);
            placeArea = mid.removeFromLeft (92).expanded (0, 4);
            mid.removeFromLeft (14);
            recordArea = mid.withWidth (recW + 90 + 74 + 16).expanded (0, 5);
            auto rec = recordArea.reduced (5, 7).withTrimmedRight (0);
            recButton.setBounds (rec.removeFromLeft (recW));
            rec.removeFromLeft (4);
            keysSource.setBounds (rec.removeFromLeft (86));
            voiceSource.setBounds (rec);
        }
        if (needsMic)
        {
            const juce::String why = "Per registrare la voce serve un microfono. Ora non ne \xc3\xa8 collegato nessuno."_u;
            const int w = Ui::widthOf (why, label);
            auto r = row44 (full.removeFromTop (noticeH)).withSizeKeepingCentre (w + 16 + 170, 44);
            texts.push_back ({ r.removeFromLeft (w + 16), why, label, Ui::text });
            micButton.setBounds (r);
        }
        { // tabs | tempo, bars, metronome, loop
            full.removeFromTop (10);
            auto bar = full.removeFromTop (44).reduced (side, 0);
            for (auto* b : { &tracksTab, &playlistTab, &editNotesButton, &voiceTab, &fxTab, &splitTab })
            { b->setBounds (bar.removeFromLeft (Ui::widthOf (b->getButtonText(), strong) + 32)); bar.removeFromLeft (4); }
            for (auto* t : { &loopToggle, &clickToggle }) { t->setBounds (bar.removeFromRight (Ui::widthOf (t->getButtonText(), label) + 32)); bar.removeFromRight (16); }
            for (auto [s, name, w] : { std::tuple { &loopBars, juce::String ("Battute"), 138 }, std::tuple { &bpmSlider, "Velocit\xc3\xa0 (BPM)"_u, 138 } })
            {
                s->setBounds (bar.removeFromRight (w));
                texts.push_back ({ bar.removeFromRight (Ui::widthOf (name, label) + 8), name, label, Ui::dim });
                bar.removeFromRight (16);
            }
        }
        { // bottom bar
            auto foot = full.removeFromBottom (footH).reduced (side, 0);
            for (auto* b : { &settingsButton, &logButton, &detailsButton })
            {
                const int w = Ui::widthOf (b == &detailsButton ? juce::String ("Nascondi dettagli") : b->getButtonText(), strong) + 24;
                b->setBounds (foot.removeFromRight (w).withSizeKeepingCentre (w, 40));
            }
            footArea = foot.withTrimmedRight (12);
        }
        layoutSound (full);

        auto area = full.reduced (side, 0);
        songView.setBounds (area.withTrimmedTop (4));
        area.removeFromTop (8);
        for (auto* c : std::initializer_list<juce::Component*> { &splitView, &fxView, &voicePage, &monitor }) c->setBounds (area.withTrimmedBottom (12));
        auto bar = area.removeFromTop (44); // the row above notes, playlist and voice: title and hint left, tools right
        area.removeFromTop (8);
        area.removeFromBottom (12);
        for (auto* c : std::initializer_list<juce::Component*> { &grid, &roll, &playlistView, &voiceView }) c->setBounds (area);
        auto tool = [&bar] (juce::Component& c, int w) { if (! c.isVisible()) return; c.setBounds (bar.removeFromRight (w)); bar.removeFromRight (8); };
        tool (barPicker, barPicker.wanted());
        tool (gridBox, 130);
        tool (quantizeButton, 130);
        tool (rollButton, 108);
        tool (repeatBarButton, 130);
        tool (patternMenuButton, 96);
        tool (patternBox, 130);
        tool (autotuneButton, 170);
        tool (voiceButton, 166);
        hintArea = bar;
    }

    // Bottom panel: the selected track's sound, then the piano or (drum track) the pads. Taken off the bottom of `full`.
    void layoutSound (juce::Rectangle<int>& full)
    {
        const bool drumsSel = song.selected == drumTrack, all = allControlsButton.getToggleState();
        const int playH = all ? 72 : juce::jlimit (76, 128, 128 - (940 - getHeight()) / 2), knobsH = all ? 278 : 98;
        soundArea = full.removeFromBottom (14 + 44 + 10 + knobsH + 14 + playH + 16);
        auto r = soundArea.reduced (side, 0).withTrimmedTop (14).withTrimmedBottom (16);
        const auto label = Ui::font (15.0f), strong = Ui::font (15.0f, Ui::semibold), head = Ui::font (17.5f, Ui::semibold);

        auto row = r.removeFromTop (44);
        accentArea = row.removeFromLeft (14).withSizeKeepingCentre (14, 14);
        row.removeFromLeft (12);
        for (auto* b : { &allControlsButton, &loadInstrumentButton, &libraryButton }) { b->setBounds (row.removeFromRight (Ui::widthOf (b->getButtonText(), strong) + 32)); row.removeFromRight (8); }
        const auto title = "Suono di " + trackTitle (song.selected);
        const int links = (allPadsButton.isVisible() ? 96 : 0) + (learnPadsButton.isVisible() ? 118 : 0);
        const bool names = row.getWidth() - links > 760; // room for "Strumento" and "Preset"
        texts.push_back ({ row.removeFromLeft (juce::jmin (names ? 260 : 190, Ui::widthOf (title, head) + 6)), title, head, Ui::text });
        row.removeFromLeft (names ? 18 : 10);
        const int save = Ui::widthOf (savePresetButton.getButtonText(), strong) + 20, boxW = juce::jlimit (90, 170, (row.getWidth() - links - save - (names ? 160 : 10)) / 2);
        for (auto [box, name] : { std::pair { &keysBox, "Strumento" }, std::pair { &presetBox, "Preset" } })
        {
            if (names) texts.push_back ({ row.removeFromLeft (Ui::widthOf (name, label) + 10), name, label, Ui::dim });
            box->setBounds (row.removeFromLeft (boxW));
            row.removeFromLeft (names ? 12 : 8);
        }
        savePresetButton.setBounds (row.removeFromLeft (save));
        if (allPadsButton.isVisible()) allPadsButton.setBounds (row.removeFromLeft (96));
        if (learnPadsButton.isVisible()) learnPadsButton.setBounds (row.removeFromLeft (118));

        r.removeFromTop (10);
        auto knobArea = r.removeFromTop (knobsH);
        r.removeFromTop (14);
        if (! all) // four titled groups: 2 + 1 + 2 + 2 sliders
        {
            const float unit = (float) (knobArea.getWidth() - 3 * 40 - 3 * 20) / 1220.0f;
            const auto heading = Ui::font (14.0f, Ui::semibold);
            auto titles = knobArea.removeFromTop (22);
            int x = knobArea.getX();
            const std::pair<const char*, int> groups[] { { "Livello", 2 }, { "Timbro", 1 }, { "Forma della nota", 2 }, { "Effetti", 2 } };
            int k = 0;
            for (auto [name, n] : groups)
            {
                texts.push_back ({ titles.withX (x).withWidth (200), name, heading, trackColour (song.selected) });
                for (int i = 0; i < n; ++i)
                {
                    const int w = (int) (unit * (n == 1 ? 200.0f : 170.0f));
                    mainSliders[k++]->setBounds (x, knobArea.getY(), w, knobArea.getHeight());
                    x += w + (i + 1 < n ? 20 : 40);
                }
            }
        }
        else
        {
            const auto groups = soundGroups();
            auto slotsOf = [] (const SoundGroup& gr) { return gr.keys.size() + (gr.combo != nullptr ? 2 : 0) + (gr.view != nullptr ? 3 : 0); }; // a selector takes two slots, a view three
            for (auto [from, to] : { std::pair { 0, 4 }, std::pair { 4, 8 } }) // two rows of sound panels
            {
                auto line = knobArea.removeFromTop (136);
                int slots = 0;
                for (int g = from; g < to; ++g) slots += slotsOf (groups[(size_t) g]);
                const int w = (line.getWidth() - 6 * (to - from - 1)) / juce::jmax (1, slots);
                for (int g = from; g < to; ++g)
                {
                    const auto& gr = groups[(size_t) g];
                    const int n = slotsOf (gr);
                    panels.push_back (g == to - 1 ? line : line.removeFromLeft (n * w));
                    line.removeFromLeft (6);
                    auto box = panels.back().reduced (8, 5);
                    texts.push_back ({ box.removeFromTop (16), gr.title, Ui::font (12.5f, Ui::semibold), gr.colour });
                    if (gr.view != nullptr) gr.view->setBounds (box);
                    box.removeFromTop (24); // knob labels
                    const int sw = box.getWidth() / n;
                    if (gr.combo != nullptr) gr.combo->setBounds (box.removeFromLeft (2 * sw).withSizeKeepingCentre (2 * sw - 12, 30));
                    for (auto& key : gr.keys) knobs_.at (key).slider->setBounds (box.removeFromLeft (sw));
                }
                knobArea.removeFromTop (6);
            }
        }
        pads.setBounds (r.expanded (4, 0));
        if (! drumsSel)
        {
            auto left = r.removeFromLeft (96);
            r.removeFromLeft (12);
            const int h = juce::jmin (44, (playH - 4) / 2);
            higherButton.setBounds (left.removeFromTop (h));
            lowerButton.setBounds (left.removeFromBottom (h));
            if (left.getHeight() > 18) texts.push_back ({ left, Ui::noteName (keyboard.first()) + " \xe2\x80\x93 "_u + Ui::noteName (keyboard.first() + 35), Ui::font (13.0f), Ui::dim, juce::Justification::centred });
        }
        keyboard.setBounds (r);
    }

    // One view at a time: 0 the tracks, 1 the notes of the selected track, 3 the playlist, 4 a song split into its elements,
    // 5 the selected track's voice, 6 the effects. In a song with patterns, Note edits the current pattern (PAT: it loops) and every other view plays the song.
    void showView (int v)
    {
        if (v == 5 && view != 5) setVoiceSource (true);
        view = v;
        monitor.setVisible (false);
        if (v != 4) preview.stop(); // its Stop button is there
        setPatMode (v == 1);
        for (auto [b, n] : { std::pair<juce::Button*, int> { &tracksTab, 0 }, { &playlistTab, 3 }, { &editNotesButton, 1 }, { &voiceTab, 5 }, { &fxTab, 6 }, { &splitTab, 4 } })
            b->setToggleState (v == n, juce::dontSendNotification);
        songView.setVisible (v == 0);
        playlistView.setVisible (v == 3);
        splitView.setVisible (v == 4);
        fxView.setVisible (v == 6);
        if (v == 6) fxView.follow (song.selected);
        grid.setVisible (v == 1 && ! rollOn);
        roll.setVisible (v == 1 && rollOn);
        barPicker.setVisible (v == 1 && ! rollOn);
        repeatBarButton.setVisible (v == 1 && ! rollOn);
        rollButton.setVisible (v == 1);
        rollButton.setButtonText (rollOn ? "Griglia" : "Piano roll");
        quantizeButton.setVisible (v == 1 && rollOn);
        gridBox.setVisible (v == 1 && rollOn);
        refreshPatternBox();
        showVoice (v == 5);
        resized();
        if (v == 1) loadRoll();
        repaint();
    }

    void showVoice (bool resetView) // the voice's notes if the selected track has a recording, else the page that records one
    {
        const bool any = ! song.tracks[(size_t) song.selected.load()]->audio.empty();
        voiceView.setVisible (view == 5 && any);
        voicePage.setVisible (view == 5 && ! any);
        voiceButton.setVisible (view == 5 && any);
        autotuneButton.setVisible (view == 5 && any);
        resized();
        if (view == 5) voiceView.load (resetView);
        repaint();
    }

    juce::String viewHint()
    {
        if (view == 5) return "Trascina una nota per cambiarla. Rotella: su e gi\xc3\xb9, Maiusc: nel tempo, Ctrl: zoom."_u;
        if (view == 3) return "Clicca per mettere il pattern scelto, trascina per spostarlo, tasto destro per duplicare o eliminare.";
        if (rollOn) return "Clicca: aggiungi. Trascina: sposta o allunga. Tasto destro: elimina. In basso: quanto \xc3\xa8 forte."_u;
        return grid.hidden() ? "Ci sono note fuori vista: usa la rotella per salire o scendere." : "Tocca una casella per aggiungere o togliere una nota.";
    }

    void updatePanels() // what the bottom panel shows for the selected track: every knob only on request
    {
        const bool drumsSel = song.selected == drumTrack, all = allControlsButton.getToggleState();
        for (auto* s : mainSliders) { s->setVisible (! all); s->setAccent (trackColour (song.selected)); }
        for (auto& gr : soundGroups())
        {
            for (auto& key : gr.keys) knobs_.at (key).slider->setVisible (all);
            if (gr.combo != nullptr) gr.combo->setVisible (all);
            if (gr.view != nullptr) gr.view->setVisible (all);
        }
        for (auto* c : std::initializer_list<juce::Component*> { &keyboard, &higherButton, &lowerButton }) c->setVisible (! drumsSel);
        keyboard.accent = trackColour (song.selected);
        pads.colour = trackColour (drumTrack);
        pads.setVisible (drumsSel);
        allPadsButton.setVisible (drumsSel);
        allPadsButton.setButtonText (pads.all ? "Solo 4 pad" : "Tutti i pad");
        learnPadsButton.setVisible (drumsSel && pads.all);
        learnPadsButton.setButtonText (pads.learning >= 0 ? "Annulla" : "Collega i pad");
        resized();
        repaint();
    }

    void shiftPiano (int semitones)
    {
        keyboardState.allNotesOff (pianoChannel); // a key held down is no longer there to be released
        keyboard.setFirst (juce::jlimit (0, 84, keyboard.first() + semitones));
        higherButton.setEnabled (keyboard.first() < 84);
        lowerButton.setEnabled (keyboard.first() > 0);
        resized();
        repaint (soundArea);
    }

    void setVoiceSource (bool voice) // what Registra records
    {
        recordVoice = voice;
        keysSource.setToggleState (! voice, juce::dontSendNotification);
        voiceSource.setToggleState (voice, juce::dontSendNotification);
        refreshNotice();
    }

    void refreshNotice() // the red strip: voice chosen, no microphone
    {
        const bool need = recordVoice && ! hasMic;
        recButton.setEnabled (! need || recording);
        voiceButton.setEnabled (hasMic || recording);
        voicePage.record.setEnabled (hasMic || recording);
        if (need == needsMic) return;
        needsMic = need;
        micButton.setVisible (need);
        resized();
        repaint();
    }

    void showFileMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, "Nuovo brano (suoni di partenza, nessuna nota)");
        m.addItem (2, "Apri brano...");
        m.addItem (3, "Salva brano...");
        m.addSeparator();
        m.addItem (4, "Apri file MIDI...");
        m.addItem (5, "Esporta il brano in WAV");
        m.addSeparator();
        m.addItem (6, "Usa i suoni e le tracce attuali per ogni nuovo brano");
        m.addItem (7, "Apri la cartella LocalMIDIStudio");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&fileButton), [this] (int item)
        {
            switch (item)
            {
                case 1: chooseNewSong(); break;
                case 2: chooseOpenSong(); break;
                case 3: chooseSaveSong(); break;
                case 4: chooseMidiFile(); break;
                case 5: exportWav(); break;
                case 6: saveDefault(); break;
                case 7: takesFolder().createDirectory(); takesFolder().startAsProcess(); break;
                default: break;
            }
        });
    }

    static juce::String modeName (int mode) { return juce::StringArray { "Spento", "Naturale", "Deciso", "Robot" }[mode]; } // Autotune::modeNames in Italian
    static juce::String keyName (int key) { return key <= 0 ? juce::String ("Qualsiasi nota") : Ui::noteName ((key - 1) % 12, false) + (key > 12 ? " minore" : " maggiore"); }

    void showAutotuneMenu (juce::Component& from)
    {
        const int track = song.selected.load();
        const auto& now = song.tracks[(size_t) track]->audio.tune;
        juce::PopupMenu m, major, minor, key;
        m.addSectionHeader ("Autotune, " + trackTitle (track));
        const char* hints[] { "", " (delicato, tiene il vibrato)", " (chiaramente intonato)", " (il famoso effetto)" };
        for (int i = 0; i < Autotune::modeNames.size(); ++i) m.addItem (1 + i, modeName (i) + hints[i], true, now.mode == i);
        key.addItem (100, keyName (0) + " (se non conosci la tonalit\xc3\xa0)"_u, true, now.key == 0);
        for (int k = 1; k < Autotune::keys; ++k) (k <= 12 ? major : minor).addItem (100 + k, keyName (k), true, now.key == k);
        key.addSubMenu ("Maggiore", major);
        key.addSubMenu ("Minore", minor);
        m.addSeparator();
        m.addSubMenu ("Tonalit\xc3\xa0 del brano: "_u + keyName (now.key), key, now.mode > 0);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&from), [safe = SafePointer<MainComponent> (this), track] (int item)
        {
            if (safe == nullptr || item == 0) return;
            auto s = safe->song.tracks[(size_t) track]->audio.tune; // the notes chosen by hand stay
            (item >= 100 ? s.key : s.mode) = item >= 100 ? item - 100 : item - 1;
            safe->setAutotune (track, s);
        });
    }

    void openSettings() // audio device, sample rate, buffer, MIDI inputs, test tone
    {
        selector.setSize (560, 420);
        juce::DialogWindow::LaunchOptions o;
        o.content.setNonOwned (&selector);
        o.dialogTitle = "Impostazioni audio e MIDI";
        o.dialogBackgroundColour = Ui::panel;
        o.componentToCentreAround = this;
        o.useNativeTitleBar = true;
        o.resizable = false;
        o.launchAsync();
    }

private:
    void handleIncomingMidiMessage (juce::MidiInput* source, const juce::MidiMessage& m) override
    {
        const double t = m.getTimeStamp() > 0 ? m.getTimeStamp() : MidiQueue::now();
        queue.push (m, t);
        record (m, t);
        {
            const juce::ScopedValueSetter<bool> hw (fromHardware, true);
            keyboardState.processNextMidiEvent (m); // only lights up the on-screen keys
        }
        if (m.isController())
            juce::MessageManager::callAsync ([safe = SafePointer<MainComponent> (this), ch = m.getChannel(), cc = m.getControllerNumber(), v = m.getControllerValue()]
                                             { if (safe) safe->handleController (ch, cc, v); });
        if (m.isNoteOn())
            juce::MessageManager::callAsync ([safe = SafePointer<MainComponent> (this), ch = m.getChannel(), note = m.getNoteNumber(), vel = m.getFloatVelocity()]
                                             { if (safe) safe->pads.noteIn (ch, note, vel); });
        if (m.isActiveSense() || m.isMidiClock()) return;
        juce::MessageManager::callAsync ([safe = SafePointer<MainComponent> (this),
                                          text = source->getName() + "  " + m.getDescription()]
                                         { if (safe) safe->log (text, false); });
    }

    // On-screen piano (message thread). Hardware notes also pass through here to light the keys: skip them, they're already queued.
    void handleNoteOn (juce::MidiKeyboardState*, int ch, int note, float vel) override
    {
        if (fromHardware) return;
        const auto m = juce::MidiMessage::noteOn (ch, note, vel);
        queue.push (m, MidiQueue::now());
        record (m, MidiQueue::now());
    }

    void handleNoteOff (juce::MidiKeyboardState*, int ch, int note, float vel) override
    {
        if (fromHardware) return;
        const auto m = juce::MidiMessage::noteOff (ch, note, vel);
        queue.push (m, MidiQueue::now());
        record (m, MidiQueue::now());
    }

    void timerCallback() override
    {
        // focus back to the piano whenever nothing has it (after a dialog or a click elsewhere): computer keys and Space keep working
        if (juce::Component::getCurrentlyFocusedComponent() == nullptr && getPeer() != nullptr && getPeer()->isFocused())
        {
            if (keyboard.isShowing()) keyboard.grabKeyboardFocus();
            else grabKeyboardFocus(); // pads shown: Space and Delete come here
        }
        const double pos = song.position.load();
        if (playing && ! recording && song.loopLen.load() == 0 && pos > song.length() + 2.0) stopTransport(); // played to the end (+ release tails)
        const bool moving = playing || recording;
        songView.setPlayhead (moving ? pos : -1.0);
        songView.cue = cue;
        songView.recordingNow = recording;
        if (voiceView.isVisible()) { voiceView.setPlayhead (moving ? pos : -1.0); voiceView.cue = cue; voiceView.repaint(); }
        if (splitView.isVisible()) splitView.setPlaying (preview.playing() ? previewFile : juce::File(), preview.part());
        if (fxView.isVisible()) fxView.tick();
        if (roll.isVisible()) { roll.playhead = moving ? pos : cue; roll.repaint(); } // stopped: where Play starts
        if (playlistView.isVisible()) { playlistView.cueBar = cue / song.barSeconds(); playlistView.playheadBar = songView.playhead >= 0.0 ? songView.playhead / song.barSeconds() : -1.0; playlistView.repaint(); }
        if (const int s = moving && pos >= 0.0 ? (int) (pos / song.barSeconds() * Grid::steps) : -1; s != grid.playCell) { grid.playCell = s; grid.repaint(); }
        songView.repaint();

        if (moving != shownMoving || recording != shownRecording)
        {
            shownMoving = moving;
            shownRecording = recording;
            Ui::style (playButton, "pill", moving ? "pause" : "play");
            playButton.setButtonText (moving ? "Pausa" : "Ascolta");
            recButton.setButtonText (recording ? "Sto registrando" : "Registra");
            recButton.setToggleState (recording, juce::dontSendNotification);
            for (auto* b : { &voiceButton, &voicePage.record }) b->setButtonText (recording ? "Ferma" : "Registra la voce");
            for (auto* b : { &keysSource, &voiceSource }) b->setEnabled (! recording);
            resized();
            repaint();
        }
        refreshNotice(); // the microphone may have been plugged in or chosen
        undoButton.setEnabled (! history.undos.empty());
        redoButton.setEnabled (! history.redos.empty());
        for (auto* s : mainSliders) s->follow();
        {
            const int mode = song.tracks[(size_t) song.selected.load()]->audio.tune.mode;
            autotuneButton.setButtonText ("Autotune: " + modeName (mode).toLowerCase());
            autotuneButton.setToggleState (mode > 0, juce::dontSendNotification);
            voicePage.autotune.setToggleState (mode > 0, juce::dontSendNotification);
            voicePage.setMic (hasMic ? deviceManager.getAudioDeviceSetup().inputDeviceName : juce::String ("nessuno"));
        }
        { // the place in the song: bar . beat, or the count-in
            const double at = juce::jmax (0.0, moving ? pos : cue) + 1e-6;
            const bool countIn = recording && pos < 0.0;
            const int bar = (int) (at / song.barSeconds());
            const auto place = countIn ? juce::String ((int) std::ceil (-pos / song.beatSeconds())) : juce::String (bar + 1) + " . " + juce::String ((int) ((at - bar * song.barSeconds()) / song.beatSeconds()) + 1);
            const juce::String hint = countIn ? "Preparati..." : "Battuta . tempo";
            if (place != placeText || hint != placeHint) { placeText = place; placeHint = hint; repaint (placeArea); }
        }
        pads.tick();
        if (shapeView.isVisible()) shapeView.check();
        refreshFoot();
    }

    void refreshFoot() // the bottom bar: audio state, device, latency, microphone; the numbers on request; the last message for a while
    {
        // Diagnostics, held so they're readable: worst callback for 2 s, limiter flag for 1 s, level with a falling peak.
        const double w = worstBlockMs.exchange (0.0);
        if (w > shownWorstMs || ++worstHold > 60) { shownWorstMs = w; worstHold = 0; }
        const auto hits = song.limiterHits.load();
        limitHold = hits != lastHits ? 30 : juce::jmax (0, limitHold - 1);
        lastHits = hits;
        const int over = overBudget.load();
        lateHold = over != lastOver ? 90 : juce::jmax (0, lateHold - 1);
        lastOver = over;
        shownPeak = juce::jmax (song.peakLevel.exchange (0.0f), shownPeak * 0.9f);
        const auto comma = [] (double v, int places) { return juce::String (v, places).replaceCharacter ('.', ','); };

        juce::StringArray items;
        Text state { {}, "Nessun audio: apri le impostazioni", Ui::font (14.0f), Ui::redOn };
        if (auto* d = deviceManager.getCurrentAudioDevice())
        {
            const double sr = d->getCurrentSampleRate(), budgetMs = d->getCurrentBufferSizeSamples() * 1000.0 / sr;
            state.text = lateHold > 0 ? "Audio in ritardo" : limitHold > 0 ? "Volume troppo alto" : "Audio attivo";
            state.colour = lateHold > 0 || limitHold > 0 ? Ui::amber : Ui::green;
            items.add (d->getName());
            items.add ("Ritardo " + juce::String (juce::roundToInt ((d->getCurrentBufferSizeSamples() + d->getOutputLatencyInSamples()) * 1000.0 / sr)) + " ms");
            items.add ("Microfono: " + (hasMic ? deviceManager.getAudioDeviceSetup().inputDeviceName : juce::String ("nessuno")));
            if (details)
                items.add (juce::String (juce::roundToInt (sr)) + " Hz, CPU " + comma (deviceManager.getCpuUsage() * 100.0, 1) + "%, blocco peggiore " + comma (shownWorstMs, 2) + " di " + comma (budgetMs, 1)
                           + " ms, fuori tempo " + juce::String (over) + ", livello " + (shownPeak > 1e-4f ? comma (juce::Decibels::gainToDecibels (shownPeak), 1) + " dB" : juce::String ("zero"))
                           + ", voci " + juce::String (song.activeVoices()) + (d->getXRunCount() > 0 ? ", interruzioni " + juce::String (d->getXRunCount()) : juce::String())
                           + (queue.dropped > 0 ? ", note MIDI perse " + juce::String (queue.dropped.load()) : juce::String()));
        }
        if (messageHold > 0 && --messageHold == 0) message.clear();
        const auto shown = message + state.text + items.joinIntoString ("|");
        if (shown == shownFoot) return;
        shownFoot = shown;
        audioState = state;
        footItems = items;
        repaint (footArea);
    }

    // ---- Recording into the selected track (MIDI and GUI threads; never the audio thread) ----
    void record (const juce::MidiMessage& m, double timeSec)
    {
        if (! recording || song.loopLen.load() > 0 || song.voiceTrack.load() >= 0 || ! (m.isNoteOnOrOff() || m.isController() || m.isPitchWheel() || m.isChannelPressure())) return;
        // Only what the recorded track hears: pads belong to the drum track (stored as their kit sound), keys to the others.
        const int sound = m.isNoteOnOrOff() ? router.soundFor (m.getChannel(), m.getNoteNumber()) : -1;
        const bool drumsRec = song.recordTrack == drumTrack;
        if (sound >= 0 && ! drumsRec) return;
        auto copy = sound < 0 ? m : m.isNoteOn() ? juce::MidiMessage::noteOn (m.getChannel(), sound, m.getVelocity())
                                                 : juce::MidiMessage::noteOff (m.getChannel(), sound);
        const double t = timeSec - song.songZeroWall; // where it was heard in the song (see Song::songZeroWall)
        if (t < 0.0) return;                           // played during the count-in
        copy.setTimeStamp (t);
        const juce::ScopedLock sl (takeLock);
        take.addEvent (copy);
    }

    void startRecording (bool voice = false) // voice: the microphone instead of MIDI
    {
        if (voice && patMode) showView (0); // a voice goes on the song's timeline, not in a pattern
        stopAll();
        {
            const juce::ScopedLock sl (takeLock);
            take.clear();
        }
        song.songZeroWall = 1e18; // nothing counts until the audio thread starts the transport
        if (voice)
        {
            if (! hasMic) { openSettings(); log ("Nessun microfono: sceglilo alla voce \"Ingresso\" di questa finestra, chiudila e riprova."); return; }
            if (loopToggle.getToggleState()) { log ("La voce non si registra in loop: togli prima la spunta a Ripeti in loop."); return; }
            song.voiceTake.setSize (1, (int) (maxVoiceSeconds * currentRate), false, true); // here, never on the audio thread
            song.voiceEnd = 0;
            song.voiceTrack = song.selected.load(); // the track's notes keep playing; its old voice doesn't
            song.recordTrack = -1;
            song.loopLen = 0;
            song.startPos = -(juce::int64) std::llround (song.barSeconds() * currentRate);
            song.run = true;
            recording = true;
            log ("Registro il microfono nella traccia " + juce::String (song.selected + 1) + " dopo una battuta di attesa (al massimo "
                 + juce::String ((int) maxVoiceSeconds / 60) + " min). Premi Ferma quando hai finito.");
            return;
        }
        song.recordTrack = song.selected.load();
        song.startPos = -(juce::int64) std::llround (song.barSeconds() * currentRate); // one bar of count-in
        const int bars = barsShown(); // a pattern always records in a loop over its length
        song.loopLen = std::llround (loopSeconds() * currentRate); // MIDI thread: loop takes are kept by the audio thread
        song.run = true;
        recording = true;
        log ("Registro nella traccia " + juce::String (song.selected + 1) + " dopo una battuta di attesa" + (song.loopLen > 0 ? ", in loop su " + juce::String (bars) + " battute" : juce::String())
             + ". Premi di nuovo Registra quando hai finito.");
    }

    void stopRecording()
    {
        if (! recording) return;
        recording = false;
        const double end = juce::jmax (0.0, song.position.load());
        stopTransport();
        if (const int v = song.voiceTrack.exchange (-1); v >= 0) { stopVoiceTake (v); return; }
        const int rec = song.recordTrack.exchange (-1);
        if (const auto L = song.loopLen.exchange (0); L > 0) { stopLoopTake (rec, L); return; }
        const juce::ScopedLock sl (takeLock);
        take.updateMatchedPairs();
        for (int i = take.getNumEvents(); --i >= 0;) // close notes still held when Stop was pressed
            if (take.getEventPointer (i)->message.isNoteOn() && take.getIndexOfMatchingKeyUp (i) < 0)
            {
                const auto& on = take.getEventPointer (i)->message;
                take.addEvent (juce::MidiMessage::noteOff (on.getChannel(), on.getNoteNumber()).withTimeStamp (end));
            }
        bool anyNote = false;
        for (auto* e : take) anyNote |= e->message.isNoteOn();
        if (! anyNote || rec < 0) { take.clear(); log ("Non ho registrato niente: la traccia resta com'era."); songView.repaint(); return; }
        for (int ch = 1; ch <= 16; ++ch) // release a held sustain pedal too
            take.addEvent (juce::MidiMessage::controllerEvent (ch, 64, 0).withTimeStamp (end));
        take.updateMatchedPairs();
        setClip (rec, take); // Undo brings back what the track had before this take
        writeSong (songsFolder().getChildFile ("autosave.lmsong")); // a take is never lost, even if the app is closed unsaved
        fitBars (false);
        take.clear();
        log ("Traccia " + juce::String (rec + 1) + " registrata (" + juce::String (end, 1) + " s). Premi Ascolta per sentire il brano.");
    }

    // Voice take: what the mic recorded, moved earlier by the round-trip latency, becomes the track's voice.
    void stopVoiceTake (int v)
    {
        // shortcut: latency = what the driver reports (buffer in + out + device latencies), not measured with a loopback cable
        juce::int64 shift = 0;
        if (auto* d = deviceManager.getCurrentAudioDevice())
            shift = 2 * d->getCurrentBufferSizeSamples() + d->getInputLatencyInSamples() + d->getOutputLatencyInSamples() + song.latency();
        const auto len = song.voiceEnd.load() - shift;
        if (len < (juce::int64) (0.2 * currentRate)) { song.voiceTake.setSize (1, 0); log ("Non ho registrato niente: la traccia tiene la sua voce."); return; }
        juce::AudioBuffer<float> voice (1, (int) len);
        voice.copyFrom (0, 0, song.voiceTake, 0, (int) shift, (int) len);
        song.voiceTake.setSize (1, 0); // free the minutes reserved for the take
        const auto backup = audioFolder (songsFolder()).getChildFile ("voice-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S") + ".wav");
        backup.getParentDirectory().createDirectory();
        const bool kept = writeWav (voice, currentRate, backup); // every take kept as a file: replacing a voice never loses one
        song.tracks[(size_t) v]->audio.add (voice, 0); // transport stopped: the audio thread doesn't read it; older takes stay (delete them by right-click)
        writeSong (songsFolder().getChildFile ("autosave.lmsong"));
        songView.repaint();
        fitBars (false);
        if (view == 5) showVoice (true);
        log ("Traccia " + juce::String (v + 1) + ": voce registrata (" + juce::String (len / currentRate, 1) + " s, ritardo di "
             + juce::String (shift * 1000.0 / currentRate, 1) + " ms corretto)" + (kept ? ", salvata anche in " + backup.getFileName() : juce::String (", ATTENZIONE: copia WAV non scritta")) + ".");
    }

    // Loop take: the passes (stored by the audio thread, stopped now) folded into one, added to what the track had.
    void stopLoopTake (int rec, juce::int64 L)
    {
        juce::MidiMessageSequence played;
        for (int k = 0; k < song.loopCount; ++k)
        {
            const auto& e = song.loopTake[(size_t) k];
            played.addEvent (juce::MidiMessage (e.data, e.size, (double) e.pos / song.rate));
        }
        auto notes = Notes::read (played);
        if (notes.empty() || rec < 0) { log ("Non ho registrato niente: la traccia resta com'era."); songView.repaint(); return; }
        Notes::fold (notes, (double) L / song.rate);
        auto all = Notes::read (song.tracks[(size_t) rec]->clip);
        all.insert (all.end(), notes.begin(), notes.end());
        setClip (rec, Notes::write (all, song.tracks[(size_t) rec]->clip)); // shortcut: pedal/CC/bend played in a loop take are not kept
        writeSong (songsFolder().getChildFile ("autosave.lmsong"));
        log ("Traccia " + juce::String (rec + 1) + ": " + juce::String ((int) notes.size()) + " note aggiunte dal loop" + (song.loopCount >= Song::loopTakeMax ? " (registrazione piena: le ultime note sono andate perse)" : "") + ".");
    }

    void startPlayback()
    {
        stopAll();
        if (! patMode && song.length() <= 0.0) { log ("Ancora niente da ascoltare: scrivi qualche nota o premi Registra."); return; }
        cue = song.startPoint (cue, playLength()); // the song may have got shorter since
        resumeAt (juce::jmax (0.0, cue - 0.005)); // 5 ms early: a note rounded to just before the bar line still plays
    }

    // Seconds the transport cycles over; 0 = plays through. A pattern always loops, a song over the chosen bars on request.
    double loopSeconds() { return patMode ? pats.now()->bars * song.barSeconds() : loopToggle.getToggleState() ? songBars * song.barSeconds() : 0.0; }
    double playLength() { const double l = loopSeconds(); return l > 0.0 ? l : song.length(); }

    void resumeAt (double seconds) // plays from here (the transport must be stopped)
    {
        const double l = loopSeconds();
        song.recordTrack = -1;
        song.loopLen = std::llround (l * currentRate);
        song.startPos = std::llround ((l > 0.0 ? std::fmod (seconds, l) : seconds) * currentRate);
        song.run = true;
        playing = true;
    }

    void resumeIfPlaying() // the loop changed: go on from the same place with the new one
    {
        if (! playing || recording) return;
        const double pos = song.position.load();
        stopTransport();
        resumeAt (juce::jmax (0.0, pos));
    }

    void pausePlayback() // unlike Stop, Ascolta goes on from here
    {
        const double pos = juce::jmax (0.0, song.position.load());
        stopAll();
        cue = song.startPoint (pos, playLength());
    }

    int barsShown() { return patMode ? pats.now()->bars : songBars; }

    void barsChanged() // the Battute control: the pattern's length, or how many bars of the song to show, write and loop
    {
        if (recording) { log ("Prima ferma la registrazione."); refreshBars(); return; }
        if (patMode) { pats.now()->bars = loopBars.getValue(); patternsChanged(); } // notes past a shorter end are kept in the pattern, just not played
        else { songBars = loopBars.getValue(); resumeIfPlaying(); }
        refreshBars();
        songView.repaint();
    }

    void refreshBars()
    {
        loopBars.setValue (barsShown(), juce::dontSendNotification);
        grid.bar = juce::jlimit (0, barsShown() - 1, grid.bar);
        barPicker.set (barsShown(), grid.bar);
        if (barPicker.isVisible()) resized();
        grid.repaint();
    }

    void fitBars (bool shrink) // as many bars as the song has (4 at least)
    {
        const int needed = juce::jlimit (4, Patterns::maxBars, (int) std::ceil (song.length() / song.barSeconds() - 0.01));
        songBars = shrink ? needed : juce::jmax (songBars, needed);
        refreshBars();
    }

    // The notes keep their place in the bars; recorded audio keeps its own time.
    void setTempo (int bpm)
    {
        if (recording) { log ("Prima ferma la registrazione."); bpmSlider.setValue (juce::roundToInt (song.bpm.load()), juce::dontSendNotification); return; }
        const bool wasPlaying = playing;
        const double pos = song.position.load(), before = song.beatSeconds();
        stopTransport(); // the audio thread doesn't read clips once stopped
        song.bpm = bpm;
        const double factor = song.beatSeconds() / before;
        if (pats.empty()) for (auto& t : song.tracks) t->clip = Grid::retimed (t->clip, factor);
        for (auto* steps : { &history.undos, &history.redos }) for (auto& s : *steps) { s.clip = Grid::retimed (s.clip, factor); if (auto* m = std::any_cast<Song::Mixer> (&s.mixer)) m->retime (factor); }
        if (song.usesFx()) { auto m = song.mixer(); m.retime (factor); song.setMixer (m); }
        cue *= factor;
        patternsChanged(); // patterns are kept in beats
        if (wasPlaying) resumeAt (juce::jmax (0.0, pos * factor));
        loadRoll (false);
        if (view == 5) voiceView.load (false);
    }

    void openExample() // four bars to start from: an arpeggio and a basic beat
    {
        if (song.length() > 0.0 || recording) return;
        const double step = song.barSeconds() / 8;
        std::vector<Notes::Note> keys, beat;
        int i = 0;
        for (int n : { 0, 4, 7, 4, 0, 7, 4, 7,  9, 4, 0, 4, 9, 0, 4, 0,  5, 9, 12, 9, 5, 12, 9, 12,  7, 11, 2, 11, 7, 2, 11, 2 })
        { keys.push_back ({ i * step, (i + 1) * step, 60 + n, 100, 1 }); ++i; }
        auto hit = [&] (int eighth, int pad) { beat.push_back ({ eighth * step, eighth * step + step / 2, pads.sounds[(size_t) pad], 100, 10 }); };
        for (int e = 0; e < 32; ++e)
        {
            hit (e, 2);                       // hi-hat
            if (e % 4 == 0) hit (e, 0);       // kick on 1 and 3
            if (e % 4 == 2) hit (e, 1);       // snare on 2 and 4
            if (e % 16 == 15) hit (e, 7);     // clap
        }
        setClip (0, Notes::write (keys, {}));
        setClip (drumTrack, Notes::write (beat, {}));
        history.clear();
        selectTrack (0);
        log ("Brano di esempio aperto: premi Ascolta.");
    }

    void seek (double seconds) // moves the place Play starts from; while playing, goes on from there at once
    {
        if (recording) { log ("Prima ferma la registrazione."); return; }
        cue = song.startPoint (seconds, playLength());
        songView.setPlayhead (cue); // scrolls there if zoomed in elsewhere
        if (playing) startPlayback();
    }

    void skipBar (int dir) { seek (song.stepBar (playing ? song.position.load() : cue, dir)); }

    // Stop the transport and wait until the audio thread has seen it, so clips can be changed safely.
    // If no audio device is running it never answers: the wait is bounded and nothing reads the clips then anyway.
    void stopTransport()
    {
        song.run = false;
        for (int i = 0; i < 150 && song.audioRunning.load(); ++i) juce::Thread::sleep (2);
        playing = false;
    }

    void stopAll() { preview.stop(); stopRecording(); stopTransport(); }

    bool keyPressed (const juce::KeyPress& k) override // keys the piano doesn't use come here
    {
        if (k == juce::KeyPress::spaceKey) { if (playing || recording || preview.playing()) stopAll(); else startPlayback(); return true; } // Play / Stop
        if (k == juce::KeyPress::leftKey)  { skipBar (-1); return true; }
        if (k == juce::KeyPress::rightKey) { skipBar (1); return true; }
        if (k == juce::KeyPress::homeKey)  { seek (0.0); return true; }
        if (roll.isVisible() && ! recording && roll.key (k)) return true; // selected notes: Del, Ctrl+A / C / V / D
        const bool del = k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey, dup = k == juce::KeyPress ('d', juce::ModifierKeys::ctrlModifier, 0);
        if ((del || dup) && ! recording && songView.isVisible() && songView.selRegion >= 0) // the selected audio region
        {
            songView.edit (songView.selTrack, songView.selRegion, del ? SongView::deleteIt : SongView::duplicateIt, 0.0);
            return true;
        }
        if ((del || dup) && ! recording && playlistView.isVisible() && playlistView.sel >= 0) // the selected playlist block
        {
            playlistEdit (playlistView.sel, del ? PlaylistView::deleteIt : PlaylistView::duplicateIt);
            return true;
        }
        return false;
    }

    // ---- Song files (.lmsong in Documents\LocalMIDIStudio\Songs) ----
    static juce::File songsFolder() { return takesFolder().getChildFile ("Songs"); }

    static juce::File audioFolder (const juce::File& songDir) { return songDir.getChildFile ("Audio"); } // voices live here, not among the songs

    bool writeSong (const juce::File& f) // the song, and each track's voice as Audio\<name>-trackN.wav
    {
        audioFolder (f.getParentDirectory()).createDirectory();
        const auto stem = f.getFileNameWithoutExtension();
        bool ok = true;
        for (int i = 0; i < song.count; ++i)
            if (const auto& a = song.tracks[(size_t) i]->audio; ! a.empty()) // the whole file: trimming stays undoable after reopening
                ok &= writeWav (a.buf, song.rate, audioFolder (f.getParentDirectory()).getChildFile (SongFile::audioName (stem, i)));
        return f.replaceWithText (SongFile::toJson (song, instrumentFiles, true, stem, &pats)) && ok;
    }

    // An audio file (WAV, MP3, FLAC, Ogg, AIFF; mono or the first 2 channels), converted to the current sample rate.
    // Empty if missing, unreadable or longer than maxVoiceSeconds (logged).
    juce::AudioBuffer<float> loadAudio (const juce::File& f, int track)
    {
        auto out = readAudioFile (f, song.rate, maxVoiceSeconds);
        if (out.getNumSamples() == 0)
            log ("Traccia " + juce::String (track + 1) + ": " + f.getFileName() + " manca, non si legge o dura più di "_u + juce::String ((int) maxVoiceSeconds / 60) + " min: lasciato fuori.");
        return out;
    }

    // A file dropped on the song: becomes `track`'s audio from `seconds` (track == count: a new track). Replaces what
    // the track had (its file stays on disk).
    // Runs `change` with the transport stopped (the audio thread then reads no track buffer or region list), then
    // resumes playing from the same place if it was playing.
    template <typename F> auto whileStopped (F change)
    {
        const bool wasPlaying = playing;
        const double pos = song.position.load();
        stopTransport();
        auto result = change();
        if (wasPlaying && pos >= 0.0) resumeAt (pos);
        songView.repaint();
        if (view == 5) showVoice (false); // its notes come from the audio just changed
        return result;
    }

    void setAutotune (int track, const Autotune::Settings& s)
    {
        if (recording) { log ("Prima ferma la registrazione."); return; }
        if (track >= song.count) return; // deleted while the menu was open
        auto& a = song.tracks[(size_t) track]->audio;
        juce::MouseCursor::showWaitCursor();
        auto tuned = a.tunedWith (s); // before stopping: the song goes on meanwhile
        juce::MouseCursor::hideWaitCursor();
        whileStopped ([&] { a.tune = s; a.tuned = std::move (tuned); return 0; });
        log ("Traccia " + juce::String (track + 1) + ": autotune " + modeName (s.mode).toLowerCase() + (s.mode > 0 ? ", " + keyName (s.key) : juce::String())
             + (s.mode > 0 && ! s.fixed.empty() ? ", " + juce::String ((int) s.fixed.size()) + " note scelte a mano" : juce::String())
             + (a.empty() && s.mode > 0 ? ". Ora registra la voce: viene applicato quando ti fermi." : "."));
    }

    static constexpr double maxTrackAudioSeconds = 30 * 60.0; // shortcut: all files on one track together, in memory; raise if needed

    // A file dropped on the song: added to `track` from `seconds` (track == count: a new track). Returns its region or -1.
    int dropAudio (const juce::File& f, int track, double seconds)
    {
        if (recording) { log ("Prima ferma la registrazione."); return -1; }
        if (track >= song.count)
        {
            if (song.count >= Song::maxTracks) { log ("Tutte le " + juce::String (Song::maxTracks) + " tracce sono in uso: trascinalo su una traccia."); return -1; }
            track = song.count;
        }
        auto& a = song.tracks[(size_t) track]->audio;
        if (a.count >= AudioClip::maxRegions) { log ("Traccia " + juce::String (track + 1) + " ha già "_u + juce::String (AudioClip::maxRegions) + " pezzi audio: usa un'altra traccia."); return -1; }
        auto buf = loadAudio (f, track);
        if (buf.getNumSamples() == 0) return -1;
        if (a.buf.getNumSamples() + buf.getNumSamples() > maxTrackAudioSeconds * song.rate) { log ("Traccia " + juce::String (track + 1) + " è piena (30 minuti di audio): usa un'altra traccia."_u); return -1; }
        const int k = whileStopped ([&]
        {
            if (track == song.count) ++song.count; // engines exist already: nothing is allocated for the audio thread
            return a.add (buf, std::llround (juce::jmax (0.0, seconds) * song.rate));
        });
        fitBars (false);
        selectTrack (track);
        log ("Traccia " + juce::String (track + 1) + ": " + f.getFileName() + " a " + juce::String (seconds, 2) + " s (" + juce::String (buf.getNumSamples() / song.rate, 1)
             + " s di durata). Trascinalo per spostarlo, trascina i bordi per accorciarlo, tasto destro per dividerlo o duplicarlo, Ctrl+rotella per lo zoom.");
        return k;
    }

    void deleteTrack (int i)
    {
        if (recording || i <= drumTrack || i >= song.count) return;
        whileStopped ([&]
        {
            const juce::ScopedLock sl (deviceManager.getAudioCallbackLock()); // the live keys still render while stopped: no block mid-shuffle
            song.removeTrack (i);
            Patterns::removeTrack (pats, i);
            std::rotate (instrumentFiles.begin() + i, instrumentFiles.begin() + i + 1, instrumentFiles.end());
            instrumentFiles.back() = juce::File();
            return 0;
        });
        patternsChanged();
        history.clear(); // its steps name tracks by number, which just changed
        songView.selTrack = songView.selRegion = -1;
        selectTrack (juce::jmin (i, song.count - 1));
        log ("Traccia " + juce::String (i + 1) + " eliminata (non si può annullare)."_u);
    }

    void clearTrack (int i)
    {
        if (recording) return;
        if (! pats.empty() && ! patMode) // the notes live in the patterns: clear them in the current one, after asking (no Undo here)
        {
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Svuota la traccia",
                                                "Svuotare le note della traccia " + juce::String (i + 1) + " nel pattern \"" + pats.now()->name + "\" e il suo audio?", "Svuota", "Annulla", this,
                                                juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this), i] (int ok)
            {
                if (ok != 1 || safe == nullptr || safe->pats.now() == nullptr) return;
                safe->pats.now()->parts[(size_t) i].clear();
                safe->whileStopped ([&] { safe->song.tracks[(size_t) i]->audio.clear(); return 0; });
                safe->patternsChanged();
                safe->log ("Traccia " + juce::String (i + 1) + " svuotata in " + safe->pats.now()->name + " (i file audio restano sul disco).");
            }));
            return;
        }
        setClip (i, {}); // undoable
        whileStopped ([&] { song.tracks[(size_t) i]->audio.clear(); return 0; });
        song.tracks[(size_t) i]->name.clear(); // what it was called after is gone
        songView.selTrack = songView.selRegion = -1;
        log ("Traccia " + juce::String (i + 1) + " svuotata (Annulla riporta le note; i file audio restano sul disco).");
    }

    // Split / duplicate / delete / untrim a region (SongView::Edit). Returns the region to select afterwards (-1: none).
    int editRegion (int track, int region, int what, double seconds)
    {
        auto& a = song.tracks[(size_t) track]->audio;
        auto& r = a.regions[(size_t) region];
        const auto at = std::llround (seconds * song.rate);
        const juce::String name = "Traccia " + juce::String (track + 1) + ": ";
        if (what == SongView::untrim) // not structural: only the region's own atomics change
        {
            r.start = juce::jmax<juce::int64> (0, r.start.load() - (r.in.load() - r.lo));
            r.in = r.lo; r.out = r.hi;
            a.refreshFades();
            songView.repaint();
            return region;
        }
        if (what != SongView::deleteIt && a.count >= AudioClip::maxRegions) { log (name + "ha già "_u + juce::String (AudioClip::maxRegions) + " pezzi audio, il massimo per una traccia."); return region; }
        const int k = whileStopped ([&]
        {
            if (what == SongView::splitHere) return a.split (region, at);
            if (what == SongView::duplicateIt) return a.duplicate (region, r.end()); // right after it: ready to loop
            a.remove (region);
            return -1;
        });
        if (what == SongView::splitHere && k < 0) log (name + "dividi il pezzo al suo interno, non sul bordo.");
        if (what == SongView::deleteIt) log (name + "pezzo audio eliminato (il file resta sul disco).");
        return what == SongView::splitHere && k < 0 ? region : k;
    }

    void chooseSaveSong()
    {
        stopAll();
        songsFolder().createDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Salva il brano", songFile != juce::File() ? songFile : songsFolder().getChildFile ("brano.lmsong"), "*.lmsong");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() == juce::File()) return;
            const auto f = fc.getResult().withFileExtension ("lmsong");
            if (writeSong (f)) { songFile = f; log ("Brano salvato: " + f.getFullPathName()); }
            else log ("ERRORE: non riesco a salvare " + f.getFullPathName());
        });
    }

    void chooseOpenSong()
    {
        songsFolder().createDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Apri un brano", songsFolder(), "*.lmsong");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() != juce::File()) openSong (fc.getResult());
        });
    }

    // ---- Default setup: Documents\LocalMIDIStudio\Songs\default.lmsong, a song saved without notes ----
    static juce::File defaultSongFile() { return songsFolder().getChildFile ("default.lmsong"); }

    void saveDefault()
    {
        stopAll();
        defaultSongFile().getParentDirectory().createDirectory();
        log (defaultSongFile().replaceWithText (SongFile::toJson (song, instrumentFiles, false))
                 ? "Fatto: ogni nuovo brano parte da questi suoni, effetti e tracce."
                 : "ERRORE: non riesco a salvare " + defaultSongFile().getFullPathName());
    }

    void chooseNewSong()
    {
        if (song.length() <= 0.0) { newSong(); return; }
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Nuovo brano",
                                            "Quello che non hai salvato con Salva brano va perso. Continuare?", "Nuovo brano", "Annulla", this,
                                            juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this)] (int ok)
                                            { if (ok == 1 && safe != nullptr) safe->newSong(); }));
    }

    void newSong()
    {
        SongFile::Loaded l;
        const bool mine = defaultSongFile().existsAsFile() && SongFile::parse (defaultSongFile().loadFileAsString(), l).isEmpty();
        if (! mine)
        {
            if (defaultSongFile().existsAsFile()) log ("default.lmsong non è valido: uso i suoni di partenza dell'app."_u);
            l = SongFile::Loaded();
            SongFile::parse (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{},{}]})", l);
        }
        applySong (l);
        for (auto& t : song.tracks) t->clip.clear(); // a hand-edited default may contain notes
        if (! mine) loadDefaultKit();
        songFile = juce::File(); // Save song asks for a new name
        songView.repaint();
        log (mine ? "Nuovo brano con i tuoi suoni di partenza." : "Nuovo brano con i suoni di partenza dell'app.");
    }

    void openSong (const juce::File& f)
    {
        SongFile::Loaded l;
        if (const auto err = SongFile::parse (f.loadFileAsString(), l); err.isNotEmpty()) { log ("Brano non aperto (" + err + "): quello attuale resta com'era."); return; }
        applySong (l, f.getParentDirectory());
        songFile = f;
        log ("Brano aperto: " + f.getFullPathName() + " (" + juce::String ((int) l.tracks.size()) + " tracce)");
    }

    void applySong (const SongFile::Loaded& l, const juce::File& folder = {}) // folder: where the song's voice WAVs are
    {
        stopAll(); // the audio thread doesn't read clips once stopped
        history.clear(); // an Undo would bring back a clip of the previous song
        cue = 0.0;
        pats = l.patterns;
        patMode = false;
        song.count = juce::jmax (2, (int) l.tracks.size()); // track 2 stays the drums the pads play
        song.bpm = l.bpm;
        song.metronome = l.metronome;
        for (int i = 0; i < Song::maxTracks; ++i)
        {
            auto& t = *song.tracks[(size_t) i];
            auto* src = i < (int) l.tracks.size() ? l.tracks[(size_t) i].get() : nullptr;
            if (src != nullptr) t.engine.params.copyFrom (src->params); else t.engine.params.copyFrom (SynthParams());
            t.clip = src != nullptr ? src->clip : juce::MidiMessageSequence();
            t.name = src != nullptr ? src->name : juce::String();
            t.mute = src != nullptr && src->mute;
            t.solo = src != nullptr && src->solo;
            auto wav = audioFolder (folder).getChildFile (src != nullptr ? src->audio : juce::String());
            if (! wav.existsAsFile()) wav = folder.getChildFile (wav.getFileName()); // older songs: next to the song
            t.audio.clear();
            if (src != nullptr) t.audio.tune = src->tune;
            if (src != nullptr && src->audio.isNotEmpty() && folder != juce::File())
                if (const auto pool = loadAudio (wav, i); pool.getNumSamples() > 0)
                    SongFile::placeAudio (t.audio, *src, pool, song.rate);
            // the saved path, else the same instrument (folder + file name) wherever the library is now, else the synth
            juce::File inst (src != nullptr && juce::File::isAbsolutePath (src->instrument) ? src->instrument : juce::String());
            if (src != nullptr && src->instrument.isNotEmpty() && ! inst.existsAsFile())
                for (auto& g : installedFiles)
                    if (g.getFileName() == inst.getFileName() && g.getParentDirectory().getFileName() == inst.getParentDirectory().getFileName()) inst = g;
            if (inst.existsAsFile()) loadInstrumentFile (inst, i);
            else
            {
                if (src != nullptr && src->instrument.isNotEmpty()) log ("Traccia " + juce::String (i + 1) + ": strumento non trovato (" + src->instrument + "), uso il synth.");
                t.engine.setInstrument (nullptr);
                instrumentFiles[(size_t) i] = juce::File();
            }
        }
        SongFile::applyFx (l, song);
        bpmSlider.setValue (juce::roundToInt (l.bpm), juce::dontSendNotification);
        clickToggle.setToggleState (l.metronome, juce::dontSendNotification);
        masterVolume.setValue (l.master); // sends it to the song
        fitBars (true);
        songView.scrollY = 0.0f;
        songView.viewSecs = songView.viewStart = 0.0;
        selectTrack (juce::jmin (l.selected, song.count - 1));
        patternsChanged(); // the clips from the playlist (a hand-edited file may disagree)
        showView (view);   // and PAT if the notes are open
    }

    void exportWav()
    {
        if (patMode) showView (0); // the whole song, not the pattern being edited
        stopAll();
        if (song.length() <= 0.0) { log ("Niente da esportare: prima scrivi o registra qualcosa."); return; }
        // shortcut: renders on the GUI thread (a few seconds for long songs with big sample sets); move to a thread if needed
        const auto audio = song.mixdown (48000.0);
        takesFolder().createDirectory();
        const auto wavFile = takesFolder().getChildFile ("song-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S") + ".wav");
        log (writeWav (audio, 48000.0, wavFile) ? "Brano esportato in " + wavFile.getFullPathName() + " (48 kHz, 24 bit, senza metronomo)"
                                                 : "ERRORE: non riesco a scrivere " + wavFile.getFullPathName());
    }

    // ---- Open a .mid made elsewhere (e.g. tools/genres.py): channel 10 -> Drums, each other file track -> its own track ----
    void chooseMidiFile()
    {
        chooser = std::make_unique<juce::FileChooser> ("Apri un file MIDI", takesFolder(), "*.mid;*.midi");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file == juce::File()) return;
            if (song.length() <= 0.0) { openMidiFile (file); return; }
            // recorded tracks live only in memory: ask before replacing them
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Apri un file MIDI",
                                                "Sostituisce le note di tutte le tracce. Continuare?", "Apri", "Annulla", this,
                                                juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this), file] (int ok)
                                                { if (ok == 1 && safe != nullptr) safe->openMidiFile (file); }));
        });
    }

    void openMidiFile (const juce::File& file)
    {
        MidiParts mp;
        juce::FileInputStream in (file);
        if (! in.openedOk() || ! readMidiParts (in, mp)) { log ("ERRORE: non è un file MIDI: "_u + file.getFullPathName()); return; }
        stopAll();
        history.clear();
        cue = 0.0;
        pats = {};
        patMode = false;
        refreshPatternBox();
        for (auto& t : song.tracks) { t->name.clear(); t->clip.clear(); t->audio.clear(); } // transport stopped: the audio thread doesn't read them now
        song.tracks[(size_t) drumTrack]->clip = mp.drums;
        int last = drumTrack, i = 0, dropped = 0;
        for (auto& p : mp.parts)
        {
            if (i == drumTrack) ++i;
            if (i >= Song::maxTracks) { ++dropped; continue; }
            song.tracks[(size_t) i]->clip = p.seq;
            log ("Traccia " + juce::String (i + 1) + " <- " + (p.name.isEmpty() ? juce::String ("traccia del file") : p.name));
            last = juce::jmax (last, i++);
        }
        song.count = last + 1;
        song.bpm = juce::jlimit (40.0, 240.0, std::round (mp.bpm)); // the clips are in seconds already
        bpmSlider.setValue (juce::roundToInt (song.bpm.load()), juce::dontSendNotification);
        fitBars (true);
        selectTrack (0);
        songView.repaint();
        log ("Aperto " + file.getFileName() + (mp.drums.getNumEvents() > 0 ? " (canale 10 nella Batteria)" : "")
             + (dropped > 0 ? ", " + juce::String (dropped) + " tracce del file lasciate fuori: il massimo è "_u + juce::String (Song::maxTracks) : juce::String())
             + ". Scegli un suono per ogni traccia, poi premi Ascolta.");
    }

    static juce::File takesFolder()
    {
        return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("LocalMIDIStudio");
    }

    // The controller's pads: the kit sound each plays, lit when hit, click to play, right-click to choose the sound.
    // Four big ones (kick, snare, hi-hat, clap) or all 16 in two rows.
    // "Collega i pad" ties each of the 16 to a real pad (its channel + note: hit them in the order shown; the first is bottom-left).
    // Learnt pads always play the drum track, whatever track is selected. Saved in pads.json.
    struct DrumPads : juce::Component
    {
        DrumPads()
        {
            const int gm[] { 36, 38, 42, 46, 37, 40, 44, 39, 41, 43, 45, 47, 49, 51, 57, 53 }; // kick, snare, hi-hats, toms, cymbals
            for (int i = 0; i < 16; ++i) { channels[(size_t) i] = 10; notes[(size_t) i] = 36 + i; sounds[(size_t) i] = gm[i]; } // until learnt
        }

        std::vector<int> shown() const // pad indices, in the order drawn
        {
            if (! all && learning < 0) return { 0, 1, 2, 7 };
            return { 8, 9, 10, 11, 12, 13, 14, 15, 0, 1, 2, 3, 4, 5, 6, 7 }; // pad 1 bottom-left
        }
        juce::Rectangle<float> cell (int k) const // k: place in shown()
        {
            const int cols = shown().size() > 4 ? 8 : 4, rows = (int) shown().size() / cols;
            const float w = (float) getWidth() / (float) cols, h = (float) getHeight() / (float) rows;
            return juce::Rectangle<float> ((float) (k % cols) * w, (float) (k / cols) * h, w, h).reduced (4.0f, rows > 1 ? 2.0f : 0.0f);
        }

        void paint (juce::Graphics& g) override
        {
            const auto order = shown();
            for (int k = 0; k < (int) order.size(); ++k)
            {
                const auto i = (size_t) order[(size_t) k];
                const auto r = cell (k);
                const bool small = order.size() > 4;
                g.setColour (Ui::tint (colour).interpolatedWith (colour, glow[i]));
                g.fillRoundedRectangle (r, 8.0f);
                if (learning == (int) i) { g.setColour (Ui::sky); g.drawRoundedRectangle (r.reduced (1.5f), 7.0f, 3.0f); }
                g.setColour (glow[i] > 0.5f ? Ui::ground : Ui::text);
                g.setFont (Ui::font (small ? 14.0f : 17.0f, Ui::semibold));
                g.drawFittedText (nameOf ? nameOf (sounds[i]) : juce::String(), r.reduced (small ? 10.0f : 16.0f, small ? 4.0f : 13.0f).toNearestInt(),
                                  small ? juce::Justification::centredLeft : juce::Justification::bottomLeft, small ? 2 : 1, 0.8f);
            }
        }

        int padAt (juce::Point<float> p) const { const auto order = shown(); for (int k = 0; k < (int) order.size(); ++k) if (cell (k).contains (p)) return order[(size_t) k]; return -1; }
        void mouseDown (const juce::MouseEvent& e) override
        {
            const int i = padAt (e.position);
            if (i < 0) return;
            if (e.mods.isPopupMenu()) { if (onAssign) onAssign (i); return; }
            held = i;
            glow[(size_t) i] = 1.0f;
            repaint();
            if (play) play (i, true);
        }
        void mouseUp (const juce::MouseEvent&) override { if (held >= 0 && play) play (held, false); held = -1; }

        void noteIn (int channel, int note, float velocity) // a pad or key was hit on the controller (message thread)
        {
            if (learning >= 0)
            {
                channels[(size_t) learning] = channel;
                notes[(size_t) learning] = note;
                if (++learning == 16) { learning = -1; if (onLearnt) onLearnt(); }
                repaint();
                return;
            }
            for (int i = 0; i < 16; ++i)
                if (notes[(size_t) i] == note && channels[(size_t) i] == channel) glow[(size_t) i] = 0.4f + 0.6f * velocity;
        }

        void tick() // ~30 Hz: fade the lights
        {
            bool changed = false;
            for (auto& g : glow) if (g > 0.0f) { g = juce::jmax (0.0f, g - 0.08f); changed = true; }
            if (changed) repaint();
        }

        std::array<int, 16> channels {}, notes {}, sounds {}; // trigger (channel, note) -> kit sound
        std::array<float, 16> glow {};
        juce::Colour colour = Ui::pink;
        bool all = false; // 16 pads shown, else 4
        int learning = -1, held = -1;
        std::function<juce::String (int)> nameOf;
        std::function<void (int, bool)> play; // pad, down
        std::function<void (int)> onAssign;
        std::function<void()> onLearnt;
    };

    // What the selected track's synth sound looks like: two cycles of osc 1 mixed with osc 2, and the envelope.
    struct ShapeView : juce::Component
    {
        void check() // repaint only when a sound parameter changed
        {
            std::vector<double> v;
            params().forEach ([&] (const char*, auto& x, auto, auto) { v.push_back ((double) x.load()); });
            if (v != shown) { shown = std::move (v); repaint(); }
        }

        void paint (juce::Graphics& g) override
        {
            auto& p = params();
            auto r = getLocalBounds().toFloat();
            auto wr = r.removeFromLeft (r.getWidth() * 0.55f).reduced (2, 6), er = r.reduced (6, 6);
            g.setColour (Ui::ground);
            g.fillRoundedRectangle (wr, 4.0f);
            g.fillRoundedRectangle (er, 4.0f);

            const double dt = 110.0 / 48000.0, ratio = std::pow (2.0, (p.osc2Tune + p.osc2Fine / 100.0) / 12.0);
            const float m = p.osc2Mix, width = p.pulseWidth;
            juce::Random rng (1);
            auto sample = [&] (int w, double t, double d) { return w == 4 ? rng.nextFloat() * 2.0f - 1.0f : Voice::shape (w, t - std::floor (t), d, width); };
            juce::Path wave;
            for (int x = 0; x <= (int) wr.getWidth(); ++x)
            {
                const double t = 2.0 * x / wr.getWidth(); // two cycles of osc 1
                const float v = (1.0f - m) * sample (p.wave, t, dt) + (m > 0 ? m * sample (p.osc2Wave, t * ratio, dt * ratio) : 0.0f);
                const float y = wr.getCentreY() - juce::jlimit (-1.0f, 1.0f, v / 1.25f) * wr.getHeight() * 0.45f; // 1.25: band-limited overshoot
                if (x == 0) wave.startNewSubPath (wr.getX() + x, y); else wave.lineTo (wr.getX() + x, y);
            }
            g.setColour (juce::Colour (0xfff2b04e));
            g.strokePath (wave, juce::PathStrokeType (1.5f));

            const float a = p.attack, d = p.decay, s = p.sustain, rel = p.release, hold = 0.3f * (a + d + rel) + 0.05f;
            const float k = er.getWidth() / (a + d + hold + rel);
            auto at = [&] (float time, float level) { return juce::Point<float> (er.getX() + time * k, er.getBottom() - level * er.getHeight() * 0.9f); };
            juce::Path env;
            env.startNewSubPath (at (0, 0));
            env.lineTo (at (a, 1)); env.lineTo (at (a + d, s)); env.lineTo (at (a + d + hold, s)); env.lineTo (at (a + d + hold + rel, 0));
            g.setColour (juce::Colour (0xff6fd68f));
            g.strokePath (env, juce::PathStrokeType (1.5f));
        }

        std::function<SynthParams&()> params;
        std::vector<double> shown;
    };

    // One bar of the selected track, 16 cells per row: a row per key (wheel: up / down) or per drum sound. Click: a note on or off;
    // keep dragging to the right to make it longer. Every note of the track stays in `notes`; edits go to onCommit.
    struct NoteGrid : juce::Component
    {
        static constexpr int label = 94;
        int rowCount() const { return drums ? (int) sounds.size() : juce::jlimit (1, 128, juce::jmin (keyRows, getHeight() / 17)); }
        int noteOf (int row) const { return drums ? sounds[(size_t) row] : base + rowCount() - 1 - row; } // highest on top
        float rowH() const { return juce::jmin (58.0f, (float) getHeight() / (float) juce::jmax (1, rowCount())); }
        double step() const { return barSeconds / Grid::steps; }
        juce::Rectangle<float> cell (int row, int s) const
        {
            const float w = (float) (getWidth() - label + 2) / (float) Grid::steps;
            return { (float) label + (float) s * w, (float) row * rowH(), w - 2.0f, rowH() - 2.0f };
        }
        bool hidden() const // notes in this bar above or below the rows shown
        {
            for (auto& n : notes)
                if (! drums && n.start < (bar + 1) * barSeconds - 1e-6 && n.end > bar * barSeconds + 1e-6 && (n.note < base || n.note >= base + rowCount())) return true;
            return false;
        }
        void showAll() // after another track or song: the octave its notes are in
        {
            int lo = 127, hi = 0;
            for (auto& n : notes) { lo = juce::jmin (lo, n.note); hi = juce::jmax (hi, n.note); }
            base = lo > hi ? 60 : lo / 12 * 12;
            keyRows = lo > hi ? 13 : juce::jmax (13, hi - base + 1);
            base = juce::jlimit (0, 128 - rowCount(), base);
        }

        void paint (juce::Graphics& g) override
        {
            for (int r = 0; r < rowCount(); ++r)
            {
                const int note = noteOf (r);
                const bool black = ! drums && juce::MidiMessage::isMidiNoteBlack (note);
                g.setColour (Ui::text);
                g.setFont (Ui::font (13.0f, Ui::semibold));
                g.drawFittedText (nameOf (note), juce::Rectangle<float> (0, cell (r, 0).getY(), (float) label - 8, cell (r, 0).getHeight()).toNearestInt(), juce::Justification::centredLeft, rowH() > 36 ? 2 : 1, 0.75f);
                for (int s = 0; s < Grid::steps; ++s)
                {
                    const bool first = (s / 4) % 2 == 0; // beats in alternating shades
                    const int at = bar * Grid::steps + s;
                    const auto* n = noteAt (note, at);
                    auto c = n != nullptr ? colour.withMultipliedBrightness (0.55f + 0.45f * juce::jmin (1.0f, (float) n->velocity / 100.0f))
                           : juce::Colour (black ? (first ? 0xff26282d : 0xff1f2125) : first ? 0xff34373e : 0xff292b31);
                    if (at == playCell) c = c.brighter (0.35f);
                    g.setColour (c);
                    g.fillRoundedRectangle (cell (r, s), 3.0f);
                }
            }
        }

        const Notes::Note* noteAt (int note, int at) const { for (auto& n : notes) if (Grid::covers (n, note, at, step(), drums)) return &n; return nullptr; }

        void mouseDown (const juce::MouseEvent& e) override
        {
            added = -1;
            for (int r = 0; r < rowCount(); ++r)
                for (int s = 0; s < Grid::steps; ++s)
                    if (cell (r, s).expanded (1.0f).contains (e.position))
                    {
                        added = Grid::toggle (notes, noteOf (r), bar * Grid::steps + s, step(), drums);
                        changed = true;
                        repaint();
                        return;
                    }
        }
        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (added < 0 || drums) return;
            const float w = cell (0, 1).getX() - cell (0, 0).getX();
            auto& n = notes[(size_t) added];
            const int from = (int) std::lround (n.start / step()), s = juce::jlimit (0, Grid::steps - 1, (int) ((e.position.x - (float) label) / w)) + bar * Grid::steps;
            int to = from + 1;
            while (to <= s && std::none_of (notes.begin(), notes.end(), [&] (const Notes::Note& o) { return &o != &n && Grid::covers (o, n.note, to, step(), false); })) ++to; // up to the next note
            n.end = to * step();
            repaint();
        }
        void mouseUp (const juce::MouseEvent&) override { added = -1; if (changed) { changed = false; if (onCommit) onCommit(); } }

        void mouseWheelMove (const juce::MouseEvent&, const juce::MouseWheelDetails& w) override
        {
            if (drums || w.deltaY == 0.0f) return;
            base = juce::jlimit (0, 128 - rowCount(), base + (w.deltaY > 0 ? 1 : -1));
            repaint();
            if (onScroll) onScroll();
        }

        std::vector<Notes::Note> notes;
        std::vector<int> sounds; // drums: a kit sound per row, top first
        juce::Colour colour = Ui::amber;
        double barSeconds = 2.0;
        int bar = 0, base = 60, keyRows = 13, playCell = -1, added = -1; // playCell: from the start of the song
        bool drums = false, changed = false;
        std::function<juce::String (int)> nameOf;
        std::function<void()> onCommit, onScroll;
    };

    // "Battuta 1  Battuta 2 ...": which bar the grid shows. More than four: arrows move through them.
    struct BarPicker : juce::Component
    {
        static constexpr int cellW = 90, arrowW = 30, most = 4;
        int first() const { return count <= most ? 0 : juce::jlimit (0, count - most, current / most * most); }
        int wanted() const { return juce::jmin (count, most) * cellW + (count > most ? 2 * arrowW : 0); }
        void set (int n, int now) { count = n; current = now; repaint(); }
        void paint (juce::Graphics& g) override
        {
            auto r = getLocalBounds().toFloat();
            g.setFont (Ui::font (15.0f, Ui::semibold));
            if (count > most)
            {
                g.setColour (Ui::text.withAlpha (first() > 0 ? 1.0f : 0.3f));
                Ui::drawIcon (g, "back", r.removeFromLeft ((float) arrowW).withSizeKeepingCentre (12, 10));
                g.setColour (Ui::text.withAlpha (first() + most < count ? 1.0f : 0.3f));
                Ui::drawIcon (g, "forward", r.removeFromRight ((float) arrowW).withSizeKeepingCentre (12, 10));
            }
            for (int b = first(); b < juce::jmin (count, first() + most); ++b)
            {
                const auto box = r.removeFromLeft ((float) cellW);
                if (b == current) { g.setColour (Ui::blue); g.fillRoundedRectangle (box, 8.0f); }
                g.setColour (Ui::text);
                g.drawFittedText ("Battuta " + juce::String (b + 1), box.toNearestInt(), juce::Justification::centred, 1, 0.8f);
            }
        }
        void mouseDown (const juce::MouseEvent& e) override
        {
            const int left = count > most ? arrowW : 0;
            int b = e.x < left ? first() - most : e.x >= left + most * cellW ? first() + most : first() + (e.x - left) / cellW;
            b = juce::jlimit (0, count - 1, b);
            current = b;
            repaint();
            if (onPick) onPick (b);
        }
        int count = 4, current = 0;
        std::function<void (int)> onPick;
    };

    // The Voce tab of a track without a recording.
    struct VoicePage : juce::Component
    {
        VoicePage()
        {
            Ui::style (record, "red");
            Ui::style (options, "link");
            autotune.setTitle ("Autotune");
            for (auto* c : std::initializer_list<juce::Component*> { &record, &options, &autotune }) { c->setWantsKeyboardFocus (false); addAndMakeVisible (c); }
        }
        void setMic (const juce::String& name) { if (name != mic) { mic = name; repaint(); } }
        juce::Rectangle<int> left() const { return { 20, juce::jmax (0, getHeight() / 2 - 80), juce::jmin (540, getWidth() / 2 - 60), 160 }; }
        juce::Rectangle<int> right() const { return { juce::jmax (left().getRight() + 40, getWidth() * 43 / 100), left().getY(), juce::jmin (520, getWidth() * 40 / 100), 160 }; }
        void resized() override
        {
            record.setBounds (left().removeFromBottom (48).withWidth (162));
            autotune.setBounds (right().removeFromBottom (72).removeFromRight (20).withHeight (44));
            options.setBounds (right().removeFromBottom (24).withWidth (140).translated (-10, 6));
        }
        void paint (juce::Graphics& g) override
        {
            auto l = left();
            g.setColour (Ui::text);
            g.setFont (Ui::font (28.0f, Ui::semibold));
            g.drawText ("Registra la voce", l.removeFromTop (40), juce::Justification::centredLeft, false);
            g.setFont (Ui::font (16.0f));
            g.setColour (Ui::text.withAlpha (0.85f));
            g.drawFittedText ("Parte insieme al brano, cos\xc3\xac canti a tempo. Usa le cuffie: il microfono non riprender\xc3\xa0 la musica."_u, l.removeFromTop (54), juce::Justification::topLeft, 2);
            auto r = right().withTrimmedTop (12);
            const auto line = r.removeFromTop (48);
            g.setColour (Ui::text);
            g.drawText ("Microfono", line, juce::Justification::centredLeft, false);
            g.setFont (Ui::font (15.0f, Ui::semibold));
            g.drawText (mic, line.withTrimmedLeft (110), juce::Justification::centredRight, true);
            g.setColour (Ui::barLine);
            g.fillRect (r.removeFromTop (1));
            g.setColour (Ui::text);
            g.setFont (Ui::font (16.0f));
            r.removeFromTop (18);
            g.drawText ("Autotune", r.removeFromTop (22), juce::Justification::centredLeft, false);
            g.setColour (Ui::dim);
            g.setFont (Ui::font (14.0f));
            g.drawText ("Corregge l'intonazione della voce", r.removeFromTop (22), juce::Justification::centredLeft, false);
        }
        juce::TextButton record { "Registra la voce" }, options { "Tipo e tonalit\xc3\xa0"_u };
        juce::ToggleButton autotune;
        juce::String mic;
    };

    juce::String drumLabel (int note)
    {
        const auto kit = drums().instrument();
        return Ui::drumName (Sfz::drumName (note, static_cast<InstrumentSound*> (kit.get())));
    }

    void showDrumRows() // the grid's drum rows: the pads shown, and every other sound the track uses
    {
        std::vector<int> rows;
        auto add = [&rows] (int n) { if (std::find (rows.begin(), rows.end(), n) == rows.end()) rows.push_back (n); };
        if (pads.all) for (int n : pads.sounds) add (n); else for (size_t i : { 0, 1, 2, 7 }) add (pads.sounds[i]);
        for (auto& n : Notes::read (song.tracks[(size_t) drumTrack]->clip)) add (n.note);
        std::reverse (rows.begin(), rows.end()); // the kick at the bottom
        grid.sounds = rows;
    }

    static juce::File padsFile() { return settingsFile().getSiblingFile ("pads.json"); }

    // Read by the audio thread. The pads on screen have a channel of their own, so they (and the piano, on another) play what they
    // show even when the controller's pads were learnt on the notes of a normal keyboard.
    static constexpr int padChannel = 15, pianoChannel = 16;
    void rebuildRouter() // pads' (channel, note) -> their kit sound
    {
        router.clear();
        for (int i = 0; i < 16; ++i) router.set (pads.channels[(size_t) i], pads.notes[(size_t) i], pads.sounds[(size_t) i]);
        for (int i = 0; i < 16; ++i) router.set (padChannel, i, pads.sounds[(size_t) i]);
        pads.repaint();
        loadRoll (false);
    }

    void savePads()
    {
        rebuildRouter();
        auto list = [] (const std::array<int, 16>& a) { juce::Array<juce::var> l; for (int n : a) l.add (n); return l; };
        auto* o = new juce::DynamicObject();
        o->setProperty ("shown", pads.all ? 16 : 4);
        o->setProperty ("channels", list (pads.channels));
        o->setProperty ("notes", list (pads.notes));
        o->setProperty ("sounds", list (pads.sounds));
        padsFile().getParentDirectory().createDirectory();
        padsFile().replaceWithText (juce::JSON::toString (juce::var (o)));
    }

    void loadPads() // hand-editable file: anything missing or out of range keeps the default
    {
        const auto v = juce::JSON::parse (padsFile().loadFileAsString());
        auto read = [&] (const char* key, std::array<int, 16>& a, int lo, int hi)
        {
            if (auto* l = v[key].getArray(); l != nullptr && l->size() == 16)
                for (int i = 0; i < 16; ++i) if (const int n = (*l)[i]; n >= lo && n <= hi) a[(size_t) i] = n;
        };
        read ("channels", pads.channels, 1, 16);
        read ("notes", pads.notes, 0, 127);
        read ("sounds", pads.sounds, 0, 127);
        pads.all = (int) v["shown"] == 16;
        rebuildRouter();
    }

    void choosePadSound (int pad) // right-click on a pad: every sound of the loaded kit (or the General MIDI list)
    {
        std::map<int, juce::String> sounds;
        const auto kit = drums().instrument();
        if (const auto* inst = static_cast<InstrumentSound*> (kit.get()))
            for (auto& r : inst->regions) if (r.lokey == r.hikey) sounds[r.lokey] = Sfz::drumName (r.lokey, inst);
        if (sounds.empty()) for (int n = 35; n <= 81; ++n) sounds[n] = Sfz::drumName (n, nullptr);
        juce::PopupMenu menu;
        menu.addSectionHeader ("Pad " + juce::String (pad + 1) + " suona:");
        for (auto& [n, name] : sounds) menu.addItem (n + 1, name + "  (" + juce::String (n) + ")", true, n == pads.sounds[(size_t) pad]);
        menu.showMenuAsync (juce::PopupMenu::Options(), [this, pad] (int r)
        {
            if (r <= 0) return;
            pads.sounds[(size_t) pad] = r - 1;
            savePads();
        });
    }

    // ---- Instrument pickers: what the drum track and the selected track play (installed library instruments) ----
    static juce::File kitFile() { return settingsFile().getSiblingFile ("drum-kit.txt"); }

    void refreshInstrumentBoxes()
    {
        installedFiles = Library::installed (Library::folder());
        keysBox.clear (juce::dontSendNotification);
        keysBox.addItem ("Synth", 1);
        for (int i = 0; i < installedFiles.size(); ++i)
        {
            const auto folder = installedFiles[i].getParentDirectory().getFileName(), file = installedFiles[i].getFileNameWithoutExtension();
            const auto name = folder == "drums" ? "Kit " + file : folder + " / " + file;
            keysBox.addItem (name, 100 + i);
        }
        showInstrumentName();
    }

    void loadDefaultKit() // the last kit, else <library>/drums/ALL.sfz if it is there
    {
        auto f = juce::File (kitFile().loadFileAsString().trim());
        if (! f.existsAsFile()) f = Library::folder().getChildFile ("drums/ALL.sfz");
        if (f.existsAsFile()) loadInstrumentFile (f, drumTrack);
    }

    static void paintCue (juce::Graphics& g, float x, int rulerH, int height) // where Play starts
    {
        juce::Path p;
        p.addTriangle (x - 6.0f, 0.0f, x + 6.0f, 0.0f, x, (float) rulerH);
        g.setColour (juce::Colour (0xfff2b04e));
        g.fillPath (p);
        g.drawVerticalLine ((int) x, (float) rulerH, (float) height);
    }

    static constexpr const char* audioTypes = "wav;mp3;flac;ogg;aif;aiff"; // what readAudioFile opens

    static juce::Colour trackColour (int i)
    {
        static const juce::uint32 palette[] { 0xfff2b04e, 0xfff07f9a, 0xff6fd68f, 0xff5bb3ea, 0xffb99af0, 0xffeed35c, 0xff5fd6be, 0xffe08be0 };
        return juce::Colour (palette[i % 8]);
    }

    // Tracks as rows: name + instrument, Muto / Solo, their notes over time, the playhead. Click a row to select it:
    // the keys, knobs, presets and Registra then work on that track.
    // Ctrl+wheel zooms around the mouse, wheel scrolls in time (over the names, or when not every track fits: up / down;
    // Shift: always in time), double-click empty space fits the song.
    // Click the bar numbers: play from the nearest line there (bars, or beats once zoomed in enough to show them).
    // An audio file dropped on a track (or below the last one, for a new track) is added there as a region: drag it to
    // move it (Shift: snap to 1/16), drag its edges to trim it, right-click it to split, duplicate, delete or untrim.
    struct SongView : juce::Component, juce::FileDragAndDropTarget
    {
        SongView (Song& s, const juce::MidiMessageSequence& t, juce::CriticalSection& l) : song (s), take (t), takeLock (l) {}

        static constexpr int header = 264, rulerH = 24, gap = 6, addH = 48;
        enum Edit { splitHere = 1, duplicateIt, deleteIt, untrim };

        double fitLen() const // whole bars: those chosen, or the song's if longer, or as far as the playhead got
        {
            const double bar = song.barSeconds(), len = juce::jmax (song.length(), playhead);
            return bar * juce::jmax ((double) bars(), std::ceil (len / bar - 0.01));
        }
        double visible() const { return viewSecs > 0.0 ? viewSecs : drag.track >= 0 ? drag.len : fitLen(); } // fit is frozen while dragging
        float contentW() const { return juce::jmax (1.0f, (float) getWidth() - header); }
        float xOf (double t) const { return (float) header + (float) ((t - viewStart) / visible()) * contentW(); }
        double timeAt (float x) const { return viewStart + (x - (float) header) / contentW() * visible(); }
        bool beatsShown() const { return (double) contentW() / visible() * song.beatSeconds() > 18.0; }
        bool inRuler (juce::Point<float> p) const { return p.x >= (float) header && p.y < (float) rulerH; }
        float pitch() const { return juce::jlimit (62.0f, 154.0f, (float) (getHeight() - rulerH - addH - 14) / (float) juce::jmax (1, song.count.load())); } // from a row to the next
        float rowH() const { return pitch() - gap; }
        float rowY (int i) const { return (float) rulerH + (float) i * pitch() - scrollY; }
        int rowAt (float y) const { return y < (float) rulerH ? -1 : (int) std::floor ((y - (float) rulerH + scrollY) / pitch()); }
        float maxScroll() const { return juce::jmax (0.0f, (float) (rulerH + addH + 8) + pitch() * (float) song.count.load() - (float) getHeight()); }
        void reveal (int i) { scrollY = juce::jlimit (0.0f, maxScroll(), juce::jlimit ((float) (i + 1) * pitch() - (float) (getHeight() - rulerH), (float) i * pitch(), scrollY)); repaint(); }
        bool compact() const { return rowH() < 112.0f; } // buttons beside the name instead of under it
        juce::Rectangle<float> head (int i) const { return { 0.0f, rowY (i), (float) header, rowH() }; }
        juce::Rectangle<float> muteBox (int i) const
        {
            if (compact()) return { (float) header - 116, head (i).getCentreY() - 16, 52, 32 };
            return { 12, head (i).getBottom() - 54, 118, 44 };
        }
        juce::Rectangle<float> soloBox (int i) const { return muteBox (i).translated (muteBox (i).getWidth() + (compact() ? 4.0f : 6.0f), 0); }
        juce::Rectangle<float> addBox() const { return { 0.0f, rowY (song.count) + 4, (float) header, (float) addH }; }
        juce::Rectangle<float> exampleBox() const { return addBox().withX ((float) header + 10).withWidth (206); }
        bool blank (int i) const { const auto& t = *song.tracks[(size_t) i]; return ! recordingNow && t.clip.getNumEvents() == 0 && t.audio.empty(); }
        bool allBlank() const { for (int i = 0; i < song.count; ++i) if (! blank (i)) return false; return true; }
        static juce::String invite (int i) { return i == drumTrack ? "Costruisci il ritmo un colpo alla volta." : "Suona i tasti qui sotto, oppure scrivi le note a mano."; }
        juce::Rectangle<float> writeBox (int i) const
        {
            const int w = Ui::widthOf (i == drumTrack ? "Crea un ritmo" : "Scrivi le note", Ui::font (15.0f, Ui::semibold)) + 32;
            return { (float) (header + 24 + Ui::widthOf (invite (i), Ui::font (15.0f)) + 20), head (i).getCentreY() - 22, (float) w, 44 };
        }
        juce::Rectangle<float> regionRect (int i, int k) const
        {
            const auto& r = song.tracks[(size_t) i]->audio.regions[(size_t) k];
            const float x0 = xOf ((double) r.start.load() / song.rate);
            return { x0, rowY (i) + 6, juce::jmax (4.0f, xOf ((double) r.end() / song.rate) - x0), rowH() - 12 };
        }

        static void button (juce::Graphics& g, juce::Rectangle<float> r, const juce::String& text, juce::Colour fill, juce::Colour ink)
        {
            g.setColour (fill);
            g.fillRoundedRectangle (r, 8.0f);
            g.setColour (ink);
            g.setFont (Ui::font (15.0f, Ui::semibold));
            g.drawFittedText (text, r.toNearestInt(), juce::Justification::centred, 1, 0.75f);
        }

        void paint (juce::Graphics& g) override
        {
            scrollY = juce::jlimit (0.0f, maxScroll(), scrollY);
            const int n = song.count;
            const double bar = song.barSeconds(), beat = song.beatSeconds();
            const bool beats = beatsShown();
            bool anySolo = false;
            for (int i = 0; i < n; ++i) anySolo |= song.tracks[(size_t) i]->solo.load();

            const int every = juce::jmax (1, (int) std::ceil (40.0 / ((double) contentW() / visible() * bar))); // a number at least every 40 px
            g.setFont (Ui::font (13.0f));
            g.setColour (Ui::dim);
            for (int b = juce::jmax (0, (int) std::floor (viewStart / bar)); b * bar < viewStart + visible() - 1e-6; ++b)
                if (xOf (b * bar) >= (float) header - 1 && b % every == 0) g.drawText (juce::String (b + 1), (int) xOf (b * bar) + 9, 0, 40, 18, juce::Justification::centredLeft);
            if (const double l = looping(); l > 0.0) // what repeats
            {
                const float a = juce::jmax ((float) header, xOf (0.0)), z = xOf (l);
                if (z > a) { g.setColour (Ui::sky); g.fillRoundedRectangle (a, (float) rulerH - 5, z - a, 3.0f, 1.5f); }
            }

            juce::Graphics::ScopedSaveState below (g);
            g.reduceClipRegion (0, rulerH, getWidth(), getHeight() - rulerH);
            for (int i = 0; i < n; ++i)
            {
                const auto row = juce::Rectangle<float> (0, rowY (i), (float) getWidth(), rowH());
                if (row.getBottom() < 0 || row.getY() > (float) getHeight()) continue;
                auto& t = *song.tracks[(size_t) i];
                const auto colour = trackColour (i);
                const float seen = t.mute || (anySolo && ! t.solo) ? 0.35f : 1.0f;
                g.setColour (Ui::lane);
                g.fillRoundedRectangle (row, 8.0f);
                {
                    juce::Graphics::ScopedSaveState clip (g);
                    g.reduceClipRegion (row.withTrimmedLeft ((float) header).toNearestInt());
                    for (int b = juce::jmax (0, (int) std::floor (viewStart / bar)); b * bar < viewStart + visible(); ++b)
                        for (int q = 0; q < (beats ? 4 : 1); ++q)
                            if (const float x = xOf (b * bar + q * beat); x > (float) header + 1)
                            { g.setColour (q == 0 ? Ui::barLine : Ui::beatLine); g.drawVerticalLine ((int) x, row.getY(), row.getBottom()); }

                    // notes: this track's clip, or the take being recorded on it
                    const bool rec = song.recordTrack == i;
                    const juce::ScopedLock sl (takeLock);
                    const auto& seq = rec ? take : t.clip;
                    std::set<int> used;
                    double from = 1e9, to = 0;
                    for (auto* e : seq) if (e->message.isNoteOn()) { used.insert (e->message.getNoteNumber()); from = juce::jmin (from, e->message.getTimeStamp()); }
                    if (! used.empty())
                    {
                        to = juce::jmax (seq.getEndTime(), rec ? playhead : 0.0);
                        const float x0 = xOf (std::floor (from / bar + 0.01) * bar), x1 = xOf (std::ceil (to / bar - 0.01) * bar);
                        const auto block = juce::Rectangle<float> (x0, row.getY() + 6, juce::jmax (4.0f, x1 - x0), row.getHeight() - 12);
                        g.setColour (Ui::tint (colour).withAlpha (seen));
                        g.fillRoundedRectangle (block, 8.0f);
                        const bool roomy = block.getHeight() > 90;
                        if (roomy)
                        {
                            g.setColour (colour.withAlpha (seen));
                            g.setFont (Ui::font (13.0f, Ui::semibold));
                            g.drawText (rec ? "In registrazione" : i == drumTrack ? "Ritmo" : "Note", block.withLeft (juce::jmax (block.getX(), (float) header)).reduced (10, 0).withHeight (28).translated (0, 1), juce::Justification::centredLeft, true);
                        }
                        // keys by pitch, drums evenly by sound; lowest at the bottom
                        const auto room = block.withTrimmedTop (roomy ? 36.0f : 5.0f).withTrimmedBottom (roomy ? 14.0f : 5.0f);
                        const float nh = juce::jlimit (2.0f, 6.0f, room.getHeight() / 8);
                        const int lo = *used.begin(), hi = *used.rbegin();
                        for (int k = 0; k < seq.getNumEvents(); ++k)
                        {
                            const auto& m = seq.getEventPointer (k)->message;
                            if (! m.isNoteOn()) continue;
                            const int off = seq.getIndexOfMatchingKeyUp (k);
                            const double end = off >= 0 ? seq.getEventTime (off) : juce::jmax (m.getTimeStamp(), playhead);
                            const float nx = xOf (m.getTimeStamp()), nw = juce::jmax (2.0f, xOf (end) - nx - 2);
                            if (nx + nw < (float) header || nx > (float) getWidth()) continue;
                            const float up = i == drumTrack ? (float) std::distance (used.begin(), used.find (m.getNoteNumber())) / (float) juce::jmax (1, (int) used.size() - 1)
                                                            : (float) (m.getNoteNumber() - lo) / (float) juce::jmax (8, hi - lo);
                            g.setColour ((rec ? Ui::redOn : colour).withAlpha (seen * juce::jmin (1.0f, 0.5f + 0.7f * m.getFloatVelocity())));
                            g.fillRoundedRectangle (nx, room.getBottom() - nh - up * (room.getHeight() - nh), nw, nh, juce::jmin (2.0f, nh / 2));
                        }
                    }
                    for (int k = 0; k < t.audio.count; ++k) // audio regions and their waveforms (the part heard)
                    {
                        const auto r = regionRect (i, k);
                        if (r.getRight() < (float) header || r.getX() > (float) getWidth()) continue;
                        const auto& reg = t.audio.regions[(size_t) k];
                        g.setColour (Ui::tint (colour).withAlpha (seen));
                        g.fillRoundedRectangle (r, 8.0f);
                        g.setColour (colour.withAlpha (0.8f * seen));
                        const double perPx = (double) (reg.out.load() - reg.in.load()) / juce::jmax (1.0f, r.getWidth()) / AudioClip::peakBlock;
                        for (int px = juce::jmax (0, (int) ((float) header - r.getX())); px < (int) r.getWidth() && r.getX() + px < (float) getWidth(); ++px)
                        {
                            const auto b0 = (size_t) (reg.in.load() / AudioClip::peakBlock + px * perPx), b1 = juce::jmin (t.audio.peaks.size(), b0 + (size_t) juce::jmax (1.0, perPx));
                            float pk = 0;
                            for (auto b = b0; b < b1; ++b) pk = juce::jmax (pk, t.audio.peaks[b]);
                            const float h = juce::jmin (1.0f, pk) * (r.getHeight() - 8) * 0.5f;
                            g.drawVerticalLine ((int) r.getX() + px, r.getCentreY() - h, r.getCentreY() + h + 1);
                        }
                        if (i == selTrack && k == selRegion) { g.setColour (juce::Colours::white); g.drawRoundedRectangle (r.reduced (1), 7.0f, 2.0f); }
                    }
                    if (blank (i))
                    {
                        g.setColour (Ui::text.withAlpha (0.85f));
                        g.setFont (Ui::font (15.0f));
                        g.drawText (invite (i), juce::Rectangle<float> ((float) header + 24, row.getY(), 600, row.getHeight()), juce::Justification::centredLeft, false);
                        button (g, writeBox (i), i == drumTrack ? "Crea un ritmo" : "Scrivi le note", colour, Ui::ground);
                    }
                }

                const auto h = head (i); // on top of whatever is scrolled under it
                juce::Path left;
                left.addRoundedRectangle (h.getX(), h.getY(), h.getWidth(), h.getHeight(), 8.0f, 8.0f, true, false, true, false);
                g.setColour (i == song.selected ? Ui::selected : Ui::panel);
                g.fillPath (left);
                const auto badge = juce::Rectangle<float> (12, compact() ? h.getCentreY() - 18 : h.getY() + 14, 36, 36);
                g.setColour (colour);
                g.fillRoundedRectangle (badge, 8.0f);
                g.setColour (Ui::ground);
                Ui::drawIcon (g, i == drumTrack ? "drum" : "keys", badge.withSizeKeepingCentre (18, 17), 2.0f);
                const float nameW = compact() ? muteBox (i).getX() - 64 : (float) header - 72;
                g.setColour (Ui::text);
                g.setFont (Ui::font (16.0f, Ui::semibold));
                g.drawText (title (i), juce::Rectangle<float> (60, badge.getY() - 3, nameW, 22), juce::Justification::centredLeft, true);
                g.setColour (Ui::dim);
                g.setFont (Ui::font (13.5f));
                g.drawText (subtitle (i), juce::Rectangle<float> (60, badge.getY() + 18, nameW, 20), juce::Justification::centredLeft, true);
                for (auto [box, on, label] : { std::tuple { muteBox (i), t.mute.load(), "Muto" }, std::tuple { soloBox (i), t.solo.load(), "Solo" } })
                    button (g, box, label, on ? Ui::text : Ui::ground, on ? Ui::ground : Ui::text);
            }

            {
                juce::Path outline, dashed;
                outline.addRoundedRectangle (addBox().reduced (0.5f), 8.0f);
                const float dashes[] { 4.0f, 3.0f };
                juce::PathStrokeType (1.0f).createDashedStroke (dashed, outline, dashes, 2);
                g.setColour (juce::Colour (0xff7a7d84));
                g.fillPath (dashed);
                button (g, addBox(), "+ Aggiungi traccia", juce::Colours::transparentBlack, Ui::text);
                if (allBlank()) button (g, exampleBox(), "Apri un brano di esempio", Ui::control, Ui::text);
            }
            if (const float x = xOf (playhead >= 0.0 ? playhead : cue); x >= (float) header - 1) // where it is, or where Ascolta starts
            {
                g.setColour (juce::Colours::white);
                for (int i = 0; i < n; ++i) g.fillRect (x - 1, rowY (i), 2.0f, rowH());
            }
            if (maxScroll() > 0.0f)
            {
                const float view = (float) (getHeight() - rulerH), all = view + maxScroll();
                g.setColour (Ui::text.withAlpha (0.3f));
                g.fillRoundedRectangle ((float) getWidth() - 5, (float) rulerH + scrollY / all * view, 4.0f, view / all * view, 2.0f);
            }
        }

        void setPlayhead (double t) // keeps it in view while zoomed in
        {
            playhead = t;
            if (t >= 0.0 && viewSecs > 0.0 && drag.track < 0 && (t > viewStart + viewSecs || t < viewStart)) viewStart = juce::jmax (0.0, t - 0.1 * viewSecs);
        }

        enum class Grab { none, move, left, right };
        std::pair<int, Grab> grabAt (int i, juce::Point<float> p) const // region under p (the topmost) and which part of it
        {
            if (i < 0 || i >= song.count || p.x < (float) header) return { -1, Grab::none };
            for (int k = song.tracks[(size_t) i]->audio.count; --k >= 0;)
                if (const auto r = regionRect (i, k); r.expanded (4, 0).contains (p))
                    return { k, p.x < r.getX() + 6 ? Grab::left : p.x > r.getRight() - 6 ? Grab::right : Grab::move };
            return { -1, Grab::none };
        }

        bool overButton (juce::Point<float> p) const
        {
            const int i = rowAt (p.y);
            if (i >= 0 && i < song.count) return muteBox (i).contains (p) || soloBox (i).contains (p) || (blank (i) && writeBox (i).contains (p));
            return addBox().contains (p) || (allBlank() && exampleBox().contains (p));
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto g = grabAt (rowAt (e.position.y), e.position).second;
            setMouseCursor (inRuler (e.position) || overButton (e.position) ? juce::MouseCursor::PointingHandCursor : g == Grab::move ? juce::MouseCursor::DraggingHandCursor : g == Grab::none ? juce::MouseCursor::NormalCursor : juce::MouseCursor::LeftRightResizeCursor);
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            const float delta = std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX;
            if (delta == 0.0f) return;
            const double secs = visible();
            if (e.mods.isCtrlDown()) // zoom, keeping the time under the mouse where it is
            {
                const double at = timeAt (e.position.x), next = juce::jlimit (0.25, 3600.0, secs * (delta > 0 ? 0.8 : 1.25));
                viewStart = juce::jmax (0.0, at - (e.position.x - (float) header) / contentW() * next);
                viewSecs = next;
            }
            else if (! e.mods.isShiftDown() && w.deltaX == 0.0f && maxScroll() > 0.0f) scrollY = juce::jlimit (0.0f, maxScroll(), scrollY - delta * 200.0f);
            else if (viewSecs > 0.0) viewStart = juce::jmax (0.0, viewStart - delta * secs * 0.25); // zoomed out there is nothing to scroll to
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (e.position.x >= (float) header && ! inRuler (e.position) && ! overButton (e.position) && grabAt (rowAt (e.position.y), e.position).first < 0) { viewSecs = 0.0; viewStart = 0.0; repaint(); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (inRuler (e.position))
            {
                const double step = beatsShown() ? song.beatSeconds() : song.barSeconds();
                if (onSeek) onSeek (std::round (timeAt (e.position.x) / step) * step);
                return;
            }
            const int i = rowAt (e.position.y);
            if (allBlank() && exampleBox().contains (e.position)) { if (onExample) onExample(); return; }
            if (addBox().contains (e.position)) { if (onAddTrack) onAddTrack(); return; }
            if (i < 0 || i >= song.count) return;
            auto& t = *song.tracks[(size_t) i];
            if (muteBox (i).contains (e.position)) t.mute = ! t.mute;
            else if (soloBox (i).contains (e.position)) t.solo = ! t.solo;
            else if (song.recordTrack < 0 && song.voiceTrack < 0) // not while recording: the take belongs to one track
            {
                if (blank (i) && writeBox (i).contains (e.position)) { if (onWrite) onWrite (i); return; }
                if (onSelect) onSelect (i);
                if (e.position.x < (float) header && e.mods.isPopupMenu()) { if (onTrackMenu) onTrackMenu (i); return; }
                const auto [k, g] = grabAt (i, e.position);
                selTrack = i; selRegion = k;
                if (k >= 0 && e.mods.isPopupMenu())
                {
                    const auto& r = t.audio.regions[(size_t) k];
                    const double at = timeAt (e.position.x);
                    juce::PopupMenu m;
                    m.addItem (splitHere, "Dividi qui");
                    m.addItem (duplicateIt, "Duplica (Ctrl+D)");
                    m.addItem (deleteIt, "Elimina (Canc)");
                    m.addItem (untrim, "Riporta alla lunghezza intera", r.in.load() > r.lo || r.out.load() < r.hi);
                    m.showMenuAsync (juce::PopupMenu::Options(), [this, i, k, at] (int item) { if (item > 0) edit (i, k, item, at); });
                }
                else if (k >= 0)
                {
                    const auto& r = t.audio.regions[(size_t) k];
                    drag = { i, k, g, visible(), r.start.load(), r.in.load(), r.out.load() };
                }
            }
            repaint();
        }

        void edit (int track, int region, int what, double at) // via the owner: structural edits need the transport stopped
        {
            if (onRegionEdit && track < song.count && region >= 0 && region < song.tracks[(size_t) track]->audio.count)
            { selTrack = track; selRegion = onRegionEdit (track, region, what, at); }
            repaint();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (drag.track < 0) return;
            auto& a = song.tracks[(size_t) drag.track]->audio;
            auto& r = a.regions[(size_t) drag.region];
            auto d = std::llround ((timeAt (e.position.x) - timeAt (e.mouseDownPosition.x)) * song.rate); // samples
            const int minLen = (int) (0.01 * song.rate);
            if (drag.grab == Grab::move)
            {
                auto s = juce::jmax<juce::int64> (0, drag.start + d);
                if (e.mods.isShiftDown()) { const double step = song.beatSeconds() / 4 * song.rate; s = std::llround (std::round ((double) s / step) * step); }
                r.start = s;
            }
            else if (drag.grab == Grab::left) // the start moves with the cut, so what stays keeps its place in the song
            {
                d = juce::jlimit<juce::int64> (juce::jmax<juce::int64> (r.lo - drag.in, -drag.start), drag.out - minLen - drag.in, d);
                r.in = drag.in + (int) d;
                r.start = drag.start + d;
            }
            else r.out = juce::jlimit (drag.in + minLen, r.hi, drag.out + (int) d);
            a.refreshFades();
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override { drag.track = -1; repaint(); }

        bool isInterestedInFileDrag (const juce::StringArray& files) override
        {
            for (auto& f : files) if (juce::File (f).hasFileExtension (audioTypes)) return true;
            return false;
        }
        void filesDropped (const juce::StringArray& files, int x, int y) override
        {
            for (auto& f : files)
                if (juce::File (f).hasFileExtension (audioTypes) && onDropAudio)
                {
                    const int track = juce::jlimit (0, song.count.load(), rowAt ((float) y));
                    if (const int k = onDropAudio (juce::File (f), track, juce::jmax (0.0, timeAt ((float) x))); k >= 0) { selTrack = song.selected; selRegion = k; }
                    repaint();
                    return; // one file per drop
                }
        }

        Song& song;
        const juce::MidiMessageSequence& take;
        juce::CriticalSection& takeLock;
        std::function<juce::String (int)> title, subtitle;
        std::function<int()> bars;                // how many to show at least
        std::function<double()> looping;          // seconds that repeat, 0 none
        std::function<void (int)> onWrite;        // an empty track's button: write its notes
        std::function<void()> onExample, onAddTrack;
        std::function<void (int)> onSelect;
        std::function<void (double)> onSeek; // seconds
        std::function<int (const juce::File&, int, double)> onDropAudio; // file, track (count = a new one), seconds -> new region or -1
        std::function<int (int, int, int, double)> onRegionEdit;         // track, region, Edit, seconds -> region to select (-1 none)
        std::function<void (int)> onTrackMenu;                            // right-click on a track's name
        double playhead = -1.0, cue = 0.0, viewStart = 0.0, viewSecs = 0.0; // viewSecs 0: the whole song fits
        float scrollY = 0.0f;       // pixels, when not every track fits
        bool recordingNow = false;
        int selTrack = -1, selRegion = -1;
        struct Drag { int track = -1, region = -1; Grab grab = Grab::none; double len = 0; juce::int64 start = 0; int in = 0, out = 0; } drag;
    };

    // Playlist: patterns placed on lanes and bars. Click an empty cell: place the current pattern; drag a block: move it
    // (whole bars, any lane); right-click: edit / duplicate / delete; double-click: edit. Every change goes to onEdit.
    // Click the ruler: play from the nearest bar.
    struct PlaylistView : juce::Component
    {
        explicit PlaylistView (Patterns::Set& s) : set (s) {}

        static constexpr int header = 36, rulerH = 20;
        enum Edit { editIt = 1, duplicateIt, deleteIt };

        int barsOf (const Patterns::Block& b) const { return set.patterns[(size_t) b.pattern].bars; }
        int visibleBars() const
        {
            if (viewBars > 0) return viewBars;
            int end = 16;
            for (const auto& b : set.playlist) end = juce::jmax (end, b.bar + barsOf (b) + 4);
            return end;
        }
        float barW() const { return juce::jmax (1.0f, (float) (getWidth() - header) / (float) visibleBars()); }
        float xOf (double bar) const { return (float) header + (float) (bar - viewStart) * barW(); }
        double barAt (float x) const { return viewStart + (x - (float) header) / barW(); }
        float laneH() const { return (float) (getHeight() - rulerH) / (float) Patterns::lanes; }
        int laneAt (float y) const { return juce::jlimit (0, Patterns::lanes - 1, (int) std::floor ((y - (float) rulerH) / laneH())); }
        juce::Rectangle<float> blockRect (int k) const
        {
            const auto& b = set.playlist[(size_t) k];
            const float x0 = xOf (b.bar);
            return { x0, (float) rulerH + (float) b.lane * laneH() + 2, juce::jmax (4.0f, xOf (b.bar + barsOf (b)) - x0), laneH() - 4 };
        }
        int blockAt (juce::Point<float> p) const
        {
            for (int k = (int) set.playlist.size(); --k >= 0;) if (blockRect (k).contains (p)) return k;
            return -1;
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Ui::lane);
            const int every = juce::jmax (1, (int) std::ceil (30.0f / barW())); // a bar number at least every 30 px
            for (int b = juce::jmax (0, (int) std::floor (viewStart)); b < viewStart + visibleBars() + 1; ++b)
            {
                const float x = xOf (b);
                if (x < (float) header) continue;
                g.setColour (juce::Colour (b % 4 == 0 ? 0xff4a545e : 0xff2e353c));
                g.drawVerticalLine ((int) x, (float) rulerH, (float) getHeight());
                if (b % every == 0)
                {
                    g.setColour (juce::Colours::grey);
                    g.setFont (Ui::font (11.0f));
                    g.drawText (juce::String (b + 1), (int) x + 2, 0, 40, rulerH, juce::Justification::centredLeft);
                }
            }
            for (int l = 0; l < Patterns::lanes; ++l)
            {
                const float y = (float) rulerH + (float) l * laneH();
                g.setColour (juce::Colour (0xff34373e));
                g.drawHorizontalLine ((int) (y + laneH()) - 1, 0, (float) getWidth());
                g.setColour (juce::Colours::grey);
                g.setFont (Ui::font (12.0f));
                g.drawText (juce::String (l + 1), 0, (int) y, header - 4, (int) laneH(), juce::Justification::centred);
            }
            {
                juce::Graphics::ScopedSaveState clip (g);
                g.reduceClipRegion (getLocalBounds().withTrimmedLeft (header));
                for (int k = 0; k < (int) set.playlist.size(); ++k)
                {
                    const auto r = blockRect (k);
                    const auto& b = set.playlist[(size_t) k];
                    const auto colour = trackColour (b.pattern);
                    g.setColour (colour.withAlpha (b.pattern == set.current ? 0.55f : 0.32f));
                    g.fillRoundedRectangle (r, 3.0f);
                    g.setColour (k == sel ? juce::Colours::white : colour);
                    g.drawRoundedRectangle (r, 3.0f, k == sel ? 2.0f : 1.0f);
                    g.setColour (juce::Colours::white);
                    g.setFont (Ui::font (13.0f, Ui::semibold));
                    g.drawText (set.patterns[(size_t) b.pattern].name, r.reduced (5, 0), juce::Justification::centredLeft, true);
                }
            }
            if (set.empty())
            {
                g.setColour (juce::Colours::grey);
                g.setFont (Ui::font (15.0f));
                g.drawText ("Ancora nessun pattern: premi Pattern, poi Nuovo pattern (le note scritte finora diventano il Pattern 1)", getLocalBounds().withTrimmedLeft (header), juce::Justification::centred);
            }
            if (xOf (cueBar) >= (float) header) paintCue (g, xOf (cueBar), rulerH, getHeight());
            if (playheadBar >= 0.0 && xOf (playheadBar) >= (float) header) { g.setColour (juce::Colours::white); g.drawVerticalLine ((int) xOf (playheadBar), 0, (float) getHeight()); }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.position.x < (float) header) return;
            if (e.position.y < (float) rulerH) { if (onSeek) onSeek (std::round (barAt (e.position.x))); return; }
            const int k = blockAt (e.position);
            sel = k;
            if (k >= 0 && e.mods.isPopupMenu())
            {
                juce::PopupMenu m;
                m.addItem (editIt, "Modifica (doppio clic)");
                m.addItem (duplicateIt, "Duplica subito dopo (Ctrl+D)");
                m.addItem (deleteIt, "Elimina (Canc)");
                m.showMenuAsync (juce::PopupMenu::Options(), [this, k] (int item) { if (item > 0 && onMenu) onMenu (k, item); });
            }
            else if (k >= 0) drag = { k, set.playlist[(size_t) k].bar, set.playlist[(size_t) k].lane, false };
            else if (! e.mods.isPopupMenu() && set.now() != nullptr)
            {
                set.playlist.push_back ({ set.current, laneAt (e.position.y), juce::jlimit (0, Patterns::maxBars - 1, (int) std::floor (barAt (e.position.x))) });
                sel = (int) set.playlist.size() - 1;
                if (onEdit) onEdit();
            }
            repaint();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (drag.block < 0 || drag.block >= (int) set.playlist.size()) return;
            auto& b = set.playlist[(size_t) drag.block];
            const int bar = juce::jlimit (0, Patterns::maxBars - 1, drag.bar + (int) std::lround (barAt (e.position.x) - barAt (e.mouseDownPosition.x)));
            const int lane = laneAt (e.position.y);
            if (bar != b.bar || lane != b.lane) { b.bar = bar; b.lane = lane; drag.moved = true; repaint(); }
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (drag.moved && onEdit) onEdit();
            drag = {};
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (const int k = blockAt (e.position); k >= 0 && onOpen) onOpen (set.playlist[(size_t) k].pattern);
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            const float delta = std::abs (w.deltaY) > std::abs (w.deltaX) ? w.deltaY : -w.deltaX;
            if (delta == 0.0f) return;
            const int bars = visibleBars();
            if (e.mods.isCtrlDown()) viewBars = juce::jlimit (4, Patterns::maxBars, (int) std::lround (bars * (delta > 0 ? 0.8 : 1.25)));
            else { viewBars = bars; viewStart = juce::jmax (0.0, viewStart - delta * bars * 0.25); }
            repaint();
        }

        Patterns::Set& set;
        std::function<void()> onEdit;           // a block was placed or moved
        std::function<void (double)> onSeek;    // bars from the start
        std::function<void (int)> onOpen;       // pattern index: edit it
        std::function<void (int, int)> onMenu;  // block, Edit
        double playheadBar = -1.0, cueBar = 0.0, viewStart = 0.0;
        int viewBars = 0, sel = -1;             // viewBars 0: everything placed fits
        struct Drag { int block = -1, bar = 0, lane = 0; bool moved = false; } drag;
    };

    // Split: a song goes in, its elements come out (bass, guitar, each cymbal...), one per row with where they play.
    struct SplitView : juce::Component, juce::FileDragAndDropTarget
    {
        SplitView()
        {
            for (auto* c : std::initializer_list<juce::Component*> { &chooseButton, &earlierButton, &openButton, &filesButton, &bar, &info })
            {
                c->setWantsKeyboardFocus (false);
                addAndMakeVisible (c);
            }
            openButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2f7d4a));
            info.setColour (juce::Label::textColourId, juce::Colour (0xffb8c0c8));
            chooseButton.onClick = [this] { if (busy) { if (onCancel) onCancel(); } else if (onChoose) onChoose(); };
            earlierButton.onClick = [this] { if (onEarlier) onEarlier(); };
            openButton.onClick = [this] { if (onOpen) onOpen(); };
            filesButton.onClick = [this] { folder.startAsProcess(); };
            refresh();
        }

        static constexpr int headerH = 48, footH = 20, playW = 38, nameW = 176, addW = 76; // nameW: with the Play button

        void start (const juce::String& songName)
        {
            busy = true;
            part = 0.0;
            title = songName;
            elements.clear();
            refresh();
            info.setText (songName, juce::dontSendNotification);
        }

        void progress (double p, const juce::String& what)
        {
            part = p;
            info.setText (title + ": " + what, juce::dontSendNotification);
        }

        void finish (const juce::File& out, std::vector<Separate::Element> all, const juce::String& message)
        {
            busy = false;
            folder = out;
            elements.clear();
            juce::StringArray absent;
            for (auto& e : all) if (e.found) elements.push_back (e); else absent.add (e.name.toLowerCase());
            missing = absent.isEmpty() ? juce::String() : "Non presenti in questa canzone: " + absent.joinIntoString (", ");
            refresh();
            info.setText (message, juce::dontSendNotification);
        }

        void refresh()
        {
            chooseButton.setButtonText (busy ? "Annulla" : "Scegli una canzone...");
            earlierButton.setVisible (! busy);
            openButton.setVisible (! elements.empty());
            filesButton.setVisible (! elements.empty());
            bar.setVisible (busy);
            resized();
            repaint();
        }

        float rowH() const { return juce::jmin (34.0f, (float) (getHeight() - headerH - footH) / (float) juce::jmax ((size_t) 1, elements.size())); }
        juce::Rectangle<float> row (int i) const { return { 0.0f, (float) headerH + (float) i * rowH(), (float) getWidth(), rowH() }; }
        juce::Rectangle<float> addBox (int i) const { return row (i).removeFromRight ((float) addW).reduced (4, 3); }
        juce::Rectangle<float> playBox (int i) const { return row (i).withWidth ((float) playW).withTrimmedLeft (10).reduced (0, 3); }
        juce::Rectangle<float> strip (int i) const { return row (i).withTrimmedBottom (1).withTrimmedLeft ((float) nameW).withTrimmedRight ((float) addW); }

        void setPlaying (const juce::File& f, double where) // no file: nothing is playing
        {
            if (f == playingFile && (where == playhead || f == juce::File())) return;
            playingFile = f;
            playhead = where;
            repaint();
        }

        void resized() override
        {
            auto top = getLocalBounds().removeFromTop (headerH).reduced (0, 3);
            chooseButton.setBounds (top.removeFromLeft (190)); top.removeFromLeft (6);
            if (earlierButton.isVisible()) { earlierButton.setBounds (top.removeFromLeft (150)); top.removeFromLeft (6); }
            if (openButton.isVisible())
            {
                openButton.setBounds (top.removeFromLeft (210)); top.removeFromLeft (6);
                filesButton.setBounds (top.removeFromLeft (130)); top.removeFromLeft (6);
            }
            if (bar.isVisible()) { bar.setBounds (top.removeFromLeft (200)); top.removeFromLeft (6); }
            info.setBounds (top);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Ui::lane);
            if (dragOver) { g.setColour (juce::Colour (0xff5bb3ea)); g.drawRect (getLocalBounds(), 2); }
            g.setFont (Ui::font (14.0f));
            if (elements.empty())
            {
                g.setColour (juce::Colours::grey);
                g.drawFittedText (busy ? "Intanto puoi usare le altre schede."
                                       : "Trascina qui una canzone (WAV, MP3, FLAC, Ogg, AIFF; fino a 10 minuti).\n\n"
                                         "Ottieni ogni elemento da solo: basso, chitarra, piano, voce, il resto,\n"
                                         "e la batteria pezzo per pezzo: cassa, rullante, tom, hi-hat, ride, crash.",
                                  getLocalBounds().withTrimmedTop (headerH), juce::Justification::centred, 6);
                return;
            }
            for (int i = 0; i < (int) elements.size(); ++i)
            {
                const auto& e = elements[(size_t) i];
                const auto colour = trackColour (i); // as its track has in the song opened from here
                auto r = row (i).withTrimmedBottom (1);
                g.setColour (juce::Colour (0xff34373e));
                g.fillRect (r.withTop (r.getBottom()).withHeight (1));
                g.setColour (colour);
                g.fillRect (r.withWidth (5).reduced (0, 2));
                auto text = r.removeFromLeft ((float) nameW).withTrimmedLeft ((float) playW + 8).withTrimmedRight (10);
                g.setColour (juce::Colours::white);
                g.setFont (Ui::font (14.0f, Ui::semibold));
                g.drawText (e.name, text, juce::Justification::centredLeft, true);
                g.setColour (juce::Colours::grey);
                g.setFont (Ui::font (12.0f));
                g.drawText (juce::String (juce::roundToInt (e.db)) + " dB", text, juce::Justification::centredRight);
                const auto strip = this->strip (i);
                g.setColour (colour.withAlpha (0.8f));
                for (size_t k = 0; k < e.peaks.size(); ++k)
                {
                    const float w = strip.getWidth() / (float) e.peaks.size(), h = e.peaks[k] * (strip.getHeight() - 4);
                    g.fillRect (strip.getX() + (float) k * w, strip.getCentreY() - h / 2, w, juce::jmax (1.0f, h));
                }
                const bool on = e.file == playingFile;
                if (on) { g.setColour (juce::Colours::white); g.fillRect (strip.withX (strip.getX() + (float) playhead * strip.getWidth()).withWidth (1.5f)); }
                const auto button = playBox (i);
                g.setColour (on ? juce::Colour (0xff2f7d4a) : juce::Colour (0xff34373e));
                g.fillRoundedRectangle (button, 3.0f);
                const auto icon = button.withSizeKeepingCentre (10, 10);
                juce::Path shape;
                if (on) shape.addRectangle (icon); else shape.addTriangle (icon.getTopLeft(), icon.getBottomLeft(), { icon.getRight(), icon.getCentreY() });
                g.setColour (juce::Colours::white);
                g.fillPath (shape);
                g.setColour (juce::Colour (0xff34373e));
                g.fillRoundedRectangle (addBox (i), 3.0f);
                g.setColour (juce::Colours::white);
                g.drawText ("+ Brano", addBox (i), juce::Justification::centred);
            }
            g.setColour (juce::Colours::grey);
            g.setFont (Ui::font (12.0f));
            g.drawText (missing, getLocalBounds().removeFromBottom (footH).withTrimmedLeft (12), juce::Justification::centredLeft, true);
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            for (int i = 0; i < (int) elements.size(); ++i)
            {
                const auto& x = elements[(size_t) i];
                if (addBox (i).contains (e.position) && onAdd) onAdd (x);
                if (playBox (i).contains (e.position) && onPlay) onPlay (x, x.file == playingFile ? -1.0 : 0.0);
                if (strip (i).contains (e.position) && onPlay) onPlay (x, (e.position.x - strip (i).getX()) / strip (i).getWidth());
            }
        }
        void mouseMove (const juce::MouseEvent& e) override
        {
            bool over = false;
            for (int i = 0; i < (int) elements.size(); ++i) over |= addBox (i).contains (e.position) || playBox (i).contains (e.position) || strip (i).contains (e.position);
            setMouseCursor (over ? juce::MouseCursor::PointingHandCursor : juce::MouseCursor::NormalCursor);
        }

        bool isInterestedInFileDrag (const juce::StringArray& files) override { return ! busy && files.size() == 1 && juce::File (files[0]).hasFileExtension (audioTypes); }
        void fileDragEnter (const juce::StringArray&, int, int) override { dragOver = true; repaint(); }
        void fileDragExit (const juce::StringArray&) override { dragOver = false; repaint(); }
        void filesDropped (const juce::StringArray& files, int, int) override
        {
            dragOver = false;
            repaint();
            if (onSong) onSong (juce::File (files[0]));
        }

        std::function<void()> onChoose, onCancel, onOpen, onEarlier;
        std::function<void (const juce::File&)> onSong;
        std::function<void (const Separate::Element&)> onAdd;
        std::function<void (const Separate::Element&, double)> onPlay; // from where (0..1); below 0: stop
        juce::File playingFile;
        double playhead = 0.0; // 0..1 of playingFile
        std::vector<Separate::Element> elements; // those found
        juce::File folder;                       // where they are
        bool busy = false, dragOver = false;
        double part = 0.0;                       // of the work done, 0..1
        juce::String title, missing;
        juce::TextButton chooseButton, earlierButton { "Divise prima..." }, openButton { "Apri come nuovo brano" }, filesButton { "Mostra i file" };
        juce::ProgressBar bar { part };
        juce::Label info;
    };

    void chooseSplit()
    {
        chooser = std::make_unique<juce::FileChooser> ("Dividi una canzone", juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*." + juce::String (audioTypes).replace (";", ";*."));
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() != juce::File()) startSplit (fc.getResult());
        });
    }

    static juce::File splitFolder() { return takesFolder().getChildFile ("Separated"); }

    void showEarlierSplits()
    {
        juce::PopupMenu m;
        const auto done = Separate::done (splitFolder());
        if (done.isEmpty()) m.addItem ("Nessuna canzone divisa finora", false, false, nullptr);
        for (int i = 0; i < done.size(); ++i) m.addItem (1 + i, done[i].getFileName(), true, done[i] == splitView.folder && ! splitView.elements.empty());
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&splitView.earlierButton), [safe = SafePointer<MainComponent> (this), done] (int item)
        {
            if (safe != nullptr && item > 0) safe->showSplit (done[item - 1]);
        });
    }

    void showSplit (const juce::File& folder) // a song split earlier, back in the tab
    {
        if (splitView.busy) return;
        preview.stop();
        auto all = Separate::read (folder);
        const auto text = all.empty() ? "ERRORE: non riesco a leggere " + folder.getFileName() + "." : folder.getFileName();
        if (all.empty()) log (text);
        splitView.finish (folder, std::move (all), text);
    }

    void startSplit (const juce::File& f)
    {
        if (Separate::installed()) { runSplit (f); return; }
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Dividi una canzone",
                                            "La prima volta l'app deve scaricare ciò che riconosce gli elementi, circa 4 GB: programmi da pypi.org e pytorch.org, "_u
                                            "e due modelli da github.com/nomadkaraoke/python-audio-separator (gli autori non indicano una licenza: solo per uso personale).\n\n"
                                            "Vanno in " + Separate::folder().getFullPathName() + "\n\nPoi funziona senza internet, e le tue canzoni non escono mai da questo PC.",
                                            "Scarica e dividi", "Annulla", this,
                                            juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this), f] (int ok) { if (ok == 1 && safe != nullptr) safe->runSplit (f); }));
    }

    void runSplit (const juce::File& f)
    {
        if (splitView.busy) return;
        const auto name = f.getFileNameWithoutExtension().trimCharactersAtEnd (". "); // Windows drops them from a folder's name
        const auto out = splitFolder().getNonexistentChildFile (name.isEmpty() ? "song" : name, {}); // never over an earlier one
        preview.stop(); // its row goes away
        splitJob = std::make_shared<Separate::Job>();
        splitView.start (f.getFileName());
        log ("Divido " + f.getFullPathName() + " nei suoi elementi...");
        juce::Thread::launch ([safe = SafePointer<MainComponent> (this), job = splitJob, f, out]
        {
            const auto err = Separate::split (*job, f, out, [safe] (double part, const juce::String& what)
            {
                juce::MessageManager::callAsync ([safe, part, what] { if (safe != nullptr && safe->splitView.busy) safe->splitView.progress (part, what); });
            });
            juce::MessageManager::callAsync ([safe, err, f, out]
            {
                if (safe == nullptr) return;
                const auto text = err.isNotEmpty() ? (err == "cancelled" ? "Annullato." : "ERRORE: " + f.getFileName() + " non divisa: " + err) : f.getFileName() + " divisa: " + out.getFullPathName();
                safe->splitView.finish (out, err.isEmpty() ? Separate::read (out) : std::vector<Separate::Element>(), err.isEmpty() ? f.getFileName() : text);
                safe->log (text);
            });
        });
    }

    void openSplit() // its elements, a track each, in place of the current song
    {
        auto open = [safe = SafePointer<MainComponent> (this), f = splitView.folder.getChildFile (splitView.folder.getFileName() + ".lmsong")] (int ok)
        {
            if (ok != 1 || safe == nullptr) return;
            safe->openSong (f);
            safe->showView (0);
        };
        if (song.length() <= 0.0) { open (1); return; }
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Apri come nuovo brano", "Quello che non hai salvato con Salva brano va perso. Continuare?", "Apri", "Annulla", this,
                                            juce::ModalCallbackFunction::create (open));
    }

    void playElement (const Separate::Element& e, double from) // by itself, in place of the song; below 0: stop
    {
        if (recording) { log ("Prima ferma la registrazione."); return; }
        stopAll();
        if (from < 0.0) return;
        if (previewFile != e.file || previewRate != song.rate)
        {
            juce::MouseCursor::showWaitCursor();
            preview.buf = readAudioFile (e.file, song.rate, maxVoiceSeconds);
            juce::MouseCursor::hideWaitCursor();
            previewFile = e.file;
            previewRate = song.rate;
        }
        if (preview.buf.getNumSamples() == 0) { previewFile = juce::File(); log ("Non riesco a leggere " + e.file.getFullPathName() + "."); return; }
        preview.play (std::llround (from * preview.buf.getNumSamples()));
    }

    void addElement (const Separate::Element& e) // to the current song, on a track of its own
    {
        const int track = song.count;
        if (dropAudio (e.file, track, 0.0) < 0) return;
        song.tracks[(size_t) track]->name = e.name;
        showInstrumentName();
        log (e.name + " aggiunto al brano come traccia " + juce::String (track + 1) + ".");
    }

    // Piano roll of the selected track: click empty space to add a note (drag to make it longer), drag a note to move it,
    // drag its right edge to change its length, right-click to delete. Selection: Ctrl+click a note, Ctrl+drag a box,
    // Shift+click adds; dragging one selected note moves them all. Del, Ctrl+A / C / V (at the bar under the mouse) / D.
    // The strip at the bottom is velocity: drag over it. Wheel: notes up/down; Shift+wheel: time; Ctrl+wheel: zoom.
    struct PianoRoll : juce::Component
    {
        static constexpr int rowH = 12, laneH = 44;
        float x (double t) const { return (float) keysW + (float) ((t - viewStart) * pxPerSec); }
        double timeAt (float px) const { return viewStart + (px - (float) keysW) / pxPerSec; }
        int noteAt (float py) const { return juce::jlimit (0, 127, topNote - (int) std::floor (py / rowH)); }
        double snap (double t) const { return std::round (t / grid) * grid; }
        int laneTop() const { return getHeight() - laneH; }
        juce::Rectangle<float> rect (const Notes::Note& n) const
        {
            return { x (n.start), (float) ((topNote - n.note) * rowH), juce::jmax (3.0f, (float) ((n.end - n.start) * pxPerSec)), (float) rowH };
        }
        bool anySelected() const { return std::find (sel.begin(), sel.end(), 1) != sel.end(); }
        std::vector<Notes::Note> selectedNotes() const
        {
            std::vector<Notes::Note> out;
            for (size_t i = 0; i < notes.size(); ++i) if (sel[i]) out.push_back (notes[i]);
            return out;
        }
        void select (const std::vector<Notes::Note>& wanted) { sel = Notes::find (notes, wanted); repaint(); }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Ui::lane);
            g.saveState();
            g.reduceClipRegion (0, 0, getWidth(), laneTop());
            for (int n = topNote, y = 0; n >= 0 && y < laneTop(); --n, y += rowH)
            {
                const bool black = juce::MidiMessage::isMidiNoteBlack (n);
                g.setColour (black ? juce::Colour (0xff1f2125) : juce::Colour (0xff292b31));
                g.fillRect (keysW, y, getWidth() - keysW, rowH);
                g.setColour (black ? juce::Colour (0xff30363d) : juce::Colour (0xffc8cdd2));
                g.fillRect (0, y, keysW - 2, rowH - 1);
                if (nameOf || n % 12 == 0)
                {
                    g.setColour (black ? juce::Colours::white : juce::Colours::black);
                    g.setFont (Ui::font (11.0f));
                    g.drawText (nameOf ? nameOf (n) : Ui::noteName (n), 2, y, keysW - 6, rowH, juce::Justification::centredLeft, true);
                }
            }
            const int first = (int) std::floor (viewStart / grid);
            for (int s = juce::jmax (0, first); x (s * grid) < (float) getWidth(); ++s) // steps, beats, bars
            {
                g.setColour (juce::Colour (s % perBar == 0 ? 0xff6d717b : (s * 4) % perBar == 0 ? 0xff474b54 : 0xff2f3238));
                g.drawVerticalLine ((int) x (s * grid), 0.0f, (float) getHeight());
            }
            for (size_t i = 0; i < notes.size(); ++i)
            {
                const auto r = rect (notes[i]);
                if (r.getRight() < (float) keysW || r.getX() > (float) getWidth()) continue;
                g.setColour (colour.withAlpha (0.45f + 0.55f * (float) notes[i].velocity / 127.0f));
                g.fillRoundedRectangle (r.reduced (0.5f), 2.0f);
                g.setColour (sel[i] ? juce::Colours::white : colour.brighter (0.6f));
                g.drawRoundedRectangle (r.reduced (0.5f), 2.0f, sel[i] ? 2.0f : 1.0f);
            }
            if (band) { g.setColour (juce::Colours::white.withAlpha (0.15f)); g.fillRect (*band); g.setColour (juce::Colours::white); g.drawRect (*band); }
            g.restoreState();

            g.setColour (juce::Colour (0xff17181b)); // velocity lane: one bar per note, as tall as its velocity
            g.fillRect (keysW, laneTop(), getWidth() - keysW, laneH);
            g.setColour (juce::Colours::grey);
            g.setFont (Ui::font (11.0f));
            g.drawText ("Forza", 2, laneTop(), keysW - 4, laneH, juce::Justification::centredLeft, true);
            for (size_t i = 0; i < notes.size(); ++i)
            {
                const float px = x (notes[i].start), h = (float) (laneH - 4) * (float) notes[i].velocity / 127.0f;
                if (px < (float) keysW || px > (float) getWidth()) continue;
                g.setColour (sel[i] ? juce::Colours::white : colour);
                g.fillRect (px, (float) getHeight() - h, 3.0f, h);
            }
            if (loopEnd > 0.0 && x (loopEnd) < (float) getWidth()) // past the pattern's end: notes there are cut
            {
                g.setColour (juce::Colours::black.withAlpha (0.45f));
                g.fillRect (juce::Rectangle<float> (juce::jmax ((float) keysW, x (loopEnd)), 0.0f, (float) getWidth(), (float) getHeight()));
            }
            if (playhead >= 0.0 && x (playhead) >= (float) keysW) { g.setColour (juce::Colours::white); g.drawVerticalLine ((int) x (playhead), 0.0f, (float) getHeight()); }
        }

        void setVelocity (juce::Point<float> p) // the notes starting under the mouse (only selected ones, if any are)
        {
            const int v = juce::jlimit (1, 127, (int) std::lround ((float) (getHeight() - p.y) / (float) (laneH - 4) * 127.0f));
            const bool only = anySelected();
            for (size_t i = 0; i < notes.size(); ++i)
                if (std::abs (x (notes[i].start) - p.x) <= 4.0f && (! only || sel[i]) && notes[i].velocity != v) { notes[i].velocity = v; changed = true; }
            repaint();
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.position.x < (float) keysW) return;
            changed = false;
            inLane = e.position.y >= (float) laneTop();
            if (inLane) { setVelocity (e.position); return; }
            int hit = -1;
            for (int i = (int) notes.size(); --i >= 0;) if (rect (notes[(size_t) i]).contains (e.position)) { hit = i; break; }
            if (e.mods.isPopupMenu()) // delete it, or every selected note if it is one of them
            {
                if (hit < 0) return;
                if (! sel[(size_t) hit]) { std::fill (sel.begin(), sel.end(), 0); sel[(size_t) hit] = 1; }
                erase();
                return;
            }
            if (e.mods.isCtrlDown())
            {
                if (hit >= 0) { sel[(size_t) hit] = ! sel[(size_t) hit]; repaint(); }
                else band = juce::Rectangle<float> (e.position, e.position);
                return;
            }
            if (hit < 0) // a new note, one step long, on the step under the mouse
            {
                const double t = juce::jmax (0.0, std::floor (timeAt (e.position.x) / grid) * grid);
                std::fill (sel.begin(), sel.end(), 0);
                notes.push_back ({ t, t + grid, noteAt (e.position.y), 100, channel });
                sel.push_back (1);
                hit = (int) notes.size() - 1;
                changed = true;
                resizing = true;
            }
            else
            {
                if (! sel[(size_t) hit]) { if (! e.mods.isShiftDown()) std::fill (sel.begin(), sel.end(), 0); sel[(size_t) hit] = 1; }
                resizing = e.position.x > rect (notes[(size_t) hit]).getRight() - 6.0f;
            }
            dragging = hit;
            before = notes;
            grab = timeAt (e.position.x) - notes[(size_t) hit].start;
            repaint();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (inLane) { setVelocity (e.position); return; }
            if (band) { band = juce::Rectangle<float> (e.mouseDownPosition, e.position); repaint(); return; }
            if (dragging < 0) return;
            const auto& d = before[(size_t) dragging];
            if (resizing) // every selected note grows or shrinks by the same amount
            {
                const double grow = juce::jmax (d.start + grid, snap (timeAt (e.position.x))) - d.end;
                for (size_t i = 0; i < notes.size(); ++i)
                    if (sel[i]) notes[i].end = juce::jmax (before[i].start + grid, before[i].end + grow);
            }
            else // every selected note moves with the one dragged, none before 0 or off the keyboard
            {
                double dt = juce::jmax (0.0, snap (timeAt (e.position.x) - grab)) - d.start;
                int dn = noteAt (e.position.y) - d.note;
                for (size_t i = 0; i < notes.size(); ++i)
                    if (sel[i]) { dt = juce::jmax (dt, -before[i].start); dn = juce::jlimit (-before[i].note, 127 - before[i].note, dn); }
                for (size_t i = 0; i < notes.size(); ++i)
                    if (sel[i]) { notes[i].start = before[i].start + dt; notes[i].end = before[i].end + dt; notes[i].note = before[i].note + dn; }
            }
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (band) // the notes the box touches become the selection
            {
                for (size_t i = 0; i < notes.size(); ++i) sel[i] = rect (notes[i]).intersects (*band);
                band.reset();
                repaint();
                return;
            }
            if (dragging >= 0)
                for (size_t i = 0; i < before.size() && ! changed; ++i)
                    changed = before[i].start != notes[i].start || before[i].end != notes[i].end || before[i].note != notes[i].note;
            dragging = -1;
            inLane = false;
            if (changed && onCommit) onCommit();
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            if (e.mods.isCtrlDown()) pxPerSec = juce::jlimit (10.0, 4000.0, pxPerSec * (w.deltaY > 0 ? 1.25 : 0.8));
            else if (e.mods.isShiftDown() || w.deltaX != 0.0f)
                viewStart = juce::jmax (0.0, viewStart - (w.deltaX != 0.0f ? w.deltaX : w.deltaY) * 300.0 / pxPerSec);
            else topNote = juce::jlimit (laneTop() / rowH, 127, topNote + (w.deltaY > 0 ? 2 : -2));
            repaint();
        }

        void erase() // the selected notes
        {
            for (size_t i = notes.size(); i-- > 0;) if (sel[i]) notes.erase (notes.begin() + (std::ptrdiff_t) i);
            sel.assign (notes.size(), 0);
            repaint();
            if (onCommit) onCommit();
        }

        void add (std::vector<Notes::Note> block, double shift) // pasted or duplicated: they become the selection
        {
            sel.assign (notes.size(), 0);
            for (auto n : block)
            {
                n.start += shift;
                n.end += shift;
                const bool same = std::any_of (notes.begin(), notes.end(), [&] (const Notes::Note& o) { return o.note == n.note && std::abs (o.start - n.start) < 1e-6; });
                if (n.start >= 0.0 && ! same) { notes.push_back (n); sel.push_back (1); } // two equal notes at once would play as one
            }
            repaint();
            if (onCommit) onCommit();
        }

        bool key (const juce::KeyPress& k) // Del, Ctrl+A / C / V / D; false = not for the piano roll
        {
            const bool ctrl = k.getModifiers().isCtrlDown();
            const int c = juce::CharacterFunctions::toLowerCase ((juce::juce_wchar) k.getKeyCode());
            if (ctrl && c == 'a') { sel.assign (notes.size(), 1); repaint(); return true; }
            if (ctrl && c == 'v' && ! clipboard.empty()) // at the bar under the mouse, each note where it was in its bar
            {
                const auto m = getMouseXYRelative();
                const bool over = m.x > keysW && m.x < getWidth() && m.y >= 0 && m.y < getHeight();
                const double lo = std::min_element (clipboard.begin(), clipboard.end(), [] (auto& a, auto& b) { return a.start < b.start; })->start;
                const double to = over ? timeAt ((float) m.x) : lo + Notes::barsSpan (clipboard, bar);
                add (clipboard, std::floor (to / bar + 1e-9) * bar - std::floor (lo / bar + 1e-9) * bar);
                return true;
            }
            if (! anySelected()) return false;
            if (k == juce::KeyPress::deleteKey || k == juce::KeyPress::backspaceKey) { erase(); return true; }
            if (ctrl && c == 'c') { clipboard = selectedNotes(); return true; }
            if (ctrl && c == 'd') { const auto block = selectedNotes(); add (block, Notes::barsSpan (block, bar)); return true; }
            return false;
        }

        std::vector<Notes::Note> notes, before, clipboard; // before: all notes when the drag started
        std::vector<char> sel;                              // per note: selected
        std::optional<juce::Rectangle<float>> band;         // Ctrl+drag selection box
        double grid = 0.125, bar = 2.0, viewStart = 0.0, pxPerSec = 100.0, playhead = -1.0, grab = 0.0, loopEnd = 0.0; // loopEnd > 0: a pattern's length
        int topNote = 84, channel = 1, keysW = 44, dragging = -1, perBar = 16;
        bool resizing = false, changed = false, inLane = false;
        juce::Colour colour { 0xfff2b04e };
        std::function<juce::String (int)> nameOf; // drum track: the kit's sound names on the keys
        std::function<void()> onCommit;           // the notes changed (mouse up / delete / paste)
    };

    // The selected track's voice as notes: a block for each note autotune pulls it to (blue: found, orange: chosen by hand),
    // the line sung (grey) and the line heard (white). Drag a block up or down: that part of the voice goes to that note;
    // double-click: automatic again; right-click: split. Click the ruler: play from there. Wheel as in the piano roll.
    // Times: a block is in seconds of the recording; each audio region shows its part of it where it sounds in the song.
    struct VoiceView : juce::Component
    {
        explicit VoiceView (Song& s) : song (s) {}

        static constexpr int rowH = 14, rulerH = 20, infoH = 20, keysW = 44, top = rulerH + infoH;
        AudioClip& clip() const { return song.tracks[(size_t) track]->audio; }
        float x (double t) const { return (float) keysW + (float) ((t - viewStart) * pxPerSec); }
        double timeAt (float px) const { return viewStart + (px - (float) keysW) / pxPerSec; }
        float y (double note) const { return (float) top + (float) ((topNote - note) * rowH); } // top edge of its row
        int noteAt (float py) const { return juce::jlimit (0, 127, topNote - (int) std::floor ((py - (float) top) / (float) rowH)); }
        static juce::String noteName (int n) { return Ui::noteName (n); } // as in the piano roll
        double offset (int region) const { const auto& r = clip().regions[(size_t) region]; return (double) (r.start.load() - r.in.load()) / song.rate; } // recording -> song seconds
        int maxTop() const { return 127; }
        int minTop() const { return juce::jmin (127, (getHeight() - top) / rowH); }

        void load (bool resetView) // after the voice, its settings or the selected track changed
        {
            const bool other = track != song.selected.load();
            track = song.selected.load();
            const auto& pitch = clip().pitch();
            const auto to = Autotune::targets (pitch, clip().tune);
            shift = Autotune::correction (pitch, clip().tune);
            blocks = Autotune::blocks (to);
            grabbed = -1;
            if ((resetView || other) && ! blocks.empty())
            {
                int hi = 0;
                for (const auto& b : blocks) if (b.to - b.from > 0.05) hi = juce::jmax (hi, b.note);
                topNote = juce::jlimit (minTop(), maxTop(), (hi > 0 ? hi : blocks[0].note) + juce::jmax (4, minTop() / 3)); // room above to drag into
                pxPerSec = juce::jmax (10.0, (getWidth() - keysW) / (4.0 * song.barSeconds())); // four bars across
                viewStart = 1e9;
                for (int k = 0; k < clip().count; ++k) viewStart = juce::jmin (viewStart, juce::jmax (0.0, offset (k) + blocks[0].from - 0.3));
                if (viewStart > 1e8) viewStart = 0.0;
            }
            repaint();
        }

        juce::Rectangle<float> rect (int region, const Autotune::Block& b, int note) const
        {
            const auto& r = clip().regions[(size_t) region];
            const double o = offset (region), a = juce::jmax (b.from, r.in.load() / song.rate), z = juce::jmin (b.to, r.out.load() / song.rate); // the part the region plays
            return { x (a + o), y (note), (float) ((z - a) * pxPerSec), (float) rowH }; // negative width: not in this region
        }

        std::pair<int, int> hit (juce::Point<float> p) const // region, block under the mouse; -1 none
        {
            if (p.x >= (float) keysW && p.y >= (float) top)
                for (int k = clip().count; --k >= 0;)
                    for (int i = 0; i < (int) blocks.size(); ++i)
                        if (const auto r = rect (k, blocks[(size_t) i], blocks[(size_t) i].note); r.getWidth() > 0.0f && r.expanded (1.0f, 2.0f).contains (p)) return { k, i };
            return { -1, -1 };
        }

        juce::String info() const // what is sung and where it goes, at the playhead (or where Play starts)
        {
            const double t = playhead >= 0.0 ? playhead : cue;
            const auto& pitch = clip().pitchFound;
            for (int k = 0; k < clip().count; ++k)
            {
                const auto& r = clip().regions[(size_t) k];
                const double at = t - offset (k);
                if (at < r.in.load() / song.rate || at >= r.out.load() / song.rate) continue;
                const auto f = (size_t) (at / Autotune::hopSeconds);
                for (const auto& b : blocks)
                    if (at >= b.from && at < b.to && f < pitch.size())
                    {
                        const int n = (int) std::lround (pitch[f]), cents = (int) std::lround ((pitch[f] - n) * 100.0);
                        return "Cantata: " + noteName (n) + (cents < 0 ? " " : " +") + juce::String (cents) + " centesimi   ->   " + noteName (b.note) + (b.fixed ? " (tua)" : "");
                    }
            }
            return {};
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (Ui::lane);
            const auto& tune = clip().tune;
            const auto& pitch = clip().pitchFound;
            g.saveState();
            g.reduceClipRegion (0, top, getWidth(), getHeight() - top);
            for (int n = topNote; n >= 0 && y (n) < (float) getHeight(); --n) // dark rows: outside the key
            {
                const bool black = juce::MidiMessage::isMidiNoteBlack (n), in = tune.key > 0 ? Autotune::inKey (n, tune.key) : ! black;
                g.setColour (in ? juce::Colour (0xff292b31) : juce::Colour (0xff1f2125));
                g.fillRect ((float) keysW, y (n), (float) (getWidth() - keysW), (float) rowH);
                g.setColour (black ? juce::Colour (0xff30363d) : juce::Colour (0xffc8cdd2));
                g.fillRect (0.0f, y (n), (float) keysW - 2.0f, (float) rowH - 1.0f);
                g.setColour (black ? juce::Colours::white : juce::Colours::black);
                g.setFont (Ui::font (11.0f));
                g.drawText (noteName (n), 4, (int) y (n), keysW - 8, rowH, juce::Justification::centredLeft);
            }
            g.restoreState();

            const double beat = song.beatSeconds();
            const bool beats = beat * pxPerSec > 12.0;
            const int every = juce::jmax (1, (int) std::ceil (40.0 / (song.barSeconds() * pxPerSec))); // a bar number at least every 40 px
            g.setFont (Ui::font (11.0f));
            for (int b = juce::jmax (0, (int) std::floor (viewStart / beat)); x (b * beat) < (float) getWidth(); ++b)
            {
                const float px = x (b * beat);
                if (px < (float) keysW || (b % 4 != 0 && ! beats)) continue;
                g.setColour (juce::Colour (b % 4 == 0 ? 0xff4a545e : 0xff2f3238));
                g.drawVerticalLine ((int) px, (float) top, (float) getHeight());
                if (b % 4 == 0 && (b / 4) % every == 0) { g.setColour (juce::Colours::grey); g.drawText (juce::String (b / 4 + 1), (int) px + 2, 0, 40, rulerH, juce::Justification::centredLeft); }
            }

            g.saveState();
            g.reduceClipRegion (keysW, top, getWidth() - keysW, getHeight() - top);
            for (int k = 0; k < clip().count; ++k)
            {
                for (int i = 0; i < (int) blocks.size(); ++i)
                {
                    const auto& b = blocks[(size_t) i];
                    const bool held = i == grabbed && dragNote != b.note;
                    auto r = rect (k, b, held ? dragNote : b.note);
                    if (r.getWidth() <= 0.0f || r.getRight() < (float) keysW || r.getX() > (float) getWidth()) continue;
                    r = r.withWidth (juce::jmax (2.0f, r.getWidth()));
                    const auto c = juce::Colour (b.fixed || held ? 0xfff2b04e : 0xff5bb3ea).withMultipliedAlpha (tune.mode > 0 || held ? 1.0f : 0.4f);
                    g.setColour (c.withMultipliedAlpha (0.55f));
                    g.fillRoundedRectangle (r.reduced (0.5f), 2.0f);
                    g.setColour (i == grabbed ? juce::Colours::white : c);
                    g.drawRoundedRectangle (r.reduced (0.5f), 2.0f, 1.0f);
                }
                const auto& r = clip().regions[(size_t) k];
                const double o = offset (k);
                for (const bool heard : { false, true }) // the line sung, then the line heard
                {
                    if (heard && tune.mode == 0) break;
                    juce::Path line;
                    bool on = false;
                    const auto f0 = (size_t) (juce::jmax (r.in.load() / song.rate, viewStart - o) / Autotune::hopSeconds);
                    for (auto f = f0; f < pitch.size() && f < shift.size(); ++f)
                    {
                        const double t = (double) f * Autotune::hopSeconds;
                        if (t >= r.out.load() / song.rate || x (t + o) > (float) getWidth()) break;
                        if (pitch[f] <= 0.0) { on = false; continue; }
                        const juce::Point<float> p (x (t + o), y (pitch[f] + (heard ? shift[f] : 0.0)) + (float) rowH * 0.5f);
                        if (on) line.lineTo (p); else line.startNewSubPath (p);
                        on = true;
                    }
                    g.setColour (heard ? juce::Colours::white : juce::Colour (0xff9aa4ae));
                    g.strokePath (line, juce::PathStrokeType (heard ? 1.6f : 1.0f));
                }
                g.setFont (Ui::font (12.0f, Ui::semibold));
                g.setColour (juce::Colours::white);
                for (int i = 0; i < (int) blocks.size(); ++i) // the names just above, clear of the lines
                {
                    const int n = i == grabbed ? dragNote : blocks[(size_t) i].note;
                    if (const auto b = rect (k, blocks[(size_t) i], n); b.getWidth() > 10.0f) g.drawText (noteName (n), b.translated (0.0f, -(float) rowH).withWidth (30.0f), juce::Justification::centredLeft);
                }
            }
            if (blocks.empty())
            {
                g.setColour (juce::Colours::lightgrey);
                g.setFont (Ui::font (16.0f));
                g.drawText (clip().empty() ? "Nessuna voce in questa traccia: registrala, o trascina un file audio sulla traccia." : "Nessuna nota cantata trovata nell'audio di questa traccia.",
                            getLocalBounds().withTrimmedTop (top), juce::Justification::centred);
            }
            g.restoreState();

            g.setColour (juce::Colour (0xff17181b));
            g.fillRect (0, rulerH, getWidth(), infoH);
            g.setFont (Ui::font (13.0f));
            g.setColour (juce::Colours::grey);
            g.drawText (tune.mode == 0 ? "Autotune spento: spostando una nota si accende (Deciso)" : "Doppio clic: automatica  |  tasto destro: dividi  |  blu: trovata, giallo: tua",
                        6, rulerH, getWidth() - 300, infoH, juce::Justification::centredLeft, true);
            g.setColour (juce::Colours::white);
            g.drawText (info(), getWidth() - 290, rulerH, 284, infoH, juce::Justification::centredRight, true);
            if (x (cue) >= (float) keysW) paintCue (g, x (cue), rulerH, getHeight());
            if (playhead >= 0.0 && x (playhead) >= (float) keysW) { g.setColour (juce::Colours::white); g.drawVerticalLine ((int) x (playhead), 0.0f, (float) getHeight()); }
        }

        void setPlayhead (double t) // while playing it stays in view
        {
            playhead = t;
            if (t >= 0.0 && grabbed < 0 && (x (t) > (float) getWidth() || x (t) < (float) keysW)) viewStart = juce::jmax (0.0, t - 0.1 * (getWidth() - keysW) / pxPerSec);
        }

        void change (const Autotune::Block& b, int note) // note < 0: automatic
        {
            auto s = clip().tune;
            s.setNote (b.from, b.to, note);
            if (s.mode == 0 && note >= 0) s.mode = 2;
            if (onChange) onChange (track, s);
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            if (e.position.x < (float) keysW) return;
            if (e.position.y < (float) rulerH) { if (onSeek) onSeek (juce::jmax (0.0, timeAt (e.position.x))); return; }
            const auto [region, i] = hit (e.position);
            if (i < 0) return;
            const auto b = blocks[(size_t) i];
            if (! e.mods.isPopupMenu()) { grabbed = i; dragNote = b.note; repaint(); return; }
            const double at = std::round ((timeAt (e.position.x) - offset (region)) / Autotune::hopSeconds) * Autotune::hopSeconds;
            juce::PopupMenu m;
            m.addItem (1, "Split here (two notes to move separately)", at - b.from > 0.03 && b.to - at > 0.03);
            m.addItem (2, "Nota automatica (doppio clic)", b.fixed);
            m.addSeparator();
            m.addItem (3, "Tutte le note automatiche", ! clip().tune.fixed.empty());
            m.showMenuAsync (juce::PopupMenu::Options(), [safe = SafePointer<VoiceView> (this), b, at, t = track] (int item)
            {
                if (safe == nullptr || item == 0 || safe->track != t) return;
                if (item == 1) safe->split (b, at);
                if (item == 2) safe->change (b, -1);
                if (item == 3) { auto s = safe->clip().tune; s.fixed.clear(); if (safe->onChange) safe->onChange (t, s); }
            });
        }

        void split (const Autotune::Block& b, double at)
        {
            auto s = clip().tune;
            s.setNote (b.from, at, b.note);
            s.setNote (at, b.to, b.note);
            if (onChange) onChange (track, s);
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            if (grabbed < 0) return;
            dragNote = juce::jlimit (0, 127, blocks[(size_t) grabbed].note + noteAt (e.position.y) - noteAt (e.mouseDownPosition.y));
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (grabbed < 0) return;
            const auto b = blocks[(size_t) grabbed];
            grabbed = -1;
            repaint();
            if (dragNote != b.note) change (b, dragNote);
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (const int i = hit (e.position).second; i >= 0 && blocks[(size_t) i].fixed) { grabbed = -1; change (blocks[(size_t) i], -1); }
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            if (e.mods.isCtrlDown()) // keeping the time under the mouse where it is
            {
                const double at = timeAt (e.position.x);
                pxPerSec = juce::jlimit (10.0, 2000.0, pxPerSec * (w.deltaY > 0 ? 1.25 : 0.8));
                viewStart = juce::jmax (0.0, at - (e.position.x - (float) keysW) / pxPerSec);
            }
            else if (e.mods.isShiftDown() || w.deltaX != 0.0f)
                viewStart = juce::jmax (0.0, viewStart - (w.deltaX != 0.0f ? w.deltaX : w.deltaY) * 300.0 / pxPerSec);
            else topNote = juce::jlimit (minTop(), maxTop(), topNote + (w.deltaY > 0 ? 2 : -2));
            repaint();
        }

        Song& song;
        int track = 0, topNote = 72, grabbed = -1, dragNote = 0; // grabbed: index into blocks
        double viewStart = 0.0, pxPerSec = 100.0, playhead = -1.0, cue = 0.0;
        std::vector<Autotune::Block> blocks;
        std::vector<double> shift; // semitones added per frame
        std::function<void (double)> onSeek; // seconds
        std::function<void (int, const Autotune::Settings&)> onChange; // track, its new settings
    };

    void loadRoll (bool resetView = true) // the piano roll and the grid show the selected track's clip
    {
        grid.drums = song.selected == drumTrack;
        grid.notes = Notes::read (song.tracks[(size_t) song.selected.load()]->clip);
        grid.barSeconds = song.barSeconds();
        grid.colour = trackColour (song.selected);
        if (grid.drums) showDrumRows();
        if (resetView) { grid.bar = 0; grid.showAll(); }
        refreshBars();
        repaint (hintArea);
        const int t = song.selected;
        const bool drumsSel = t == drumTrack;
        const auto keep = resetView ? std::vector<Notes::Note>() : roll.selectedNotes(); // an edit keeps the selection
        roll.notes = Notes::read (song.tracks[(size_t) t]->clip);
        roll.select (keep);
        roll.perBar = gridBox.getSelectedId();
        roll.bar = song.barSeconds();
        roll.grid = roll.bar / roll.perBar;
        roll.loopEnd = patMode ? pats.now()->bars * song.barSeconds() : 0.0;
        roll.channel = drumsSel ? 10 : 1;
        roll.colour = trackColour (t);
        roll.keysW = drumsSel ? 96 : 44;
        roll.nameOf = drumsSel ? std::function<juce::String (int)> ([this] (int n) { return drumLabel (n); }) : nullptr;
        if (! resetView) { roll.repaint(); return; } // after an edit the view stays where the user put it
        if (! roll.notes.empty())
        {
            int hi = 0;
            for (auto& n : roll.notes) hi = juce::jmax (hi, n.note);
            roll.topNote = juce::jlimit (roll.laneTop() / PianoRoll::rowH, 127, hi + 3);
        }
        roll.pxPerSec = juce::jmax (10.0, (roll.getWidth() - roll.keysW) / (4.0 * song.barSeconds())); // four bars across
        roll.viewStart = 0.0;
        roll.repaint();
    }

    void commitNotes (const std::vector<Notes::Note>& notes) // edits in the grid or the piano roll go into the selected track
    {
        if (recording) { log ("Ferma la registrazione prima di cambiare le note."); loadRoll (false); return; }
        const int t = song.selected;
        setClip (t, Notes::write (notes, song.tracks[(size_t) t]->clip));
    }

    void quantizeTrack()
    {
        if (recording) { log ("Prima ferma la registrazione."); return; }
        const int t = song.selected;
        auto notes = Notes::read (song.tracks[(size_t) t]->clip);
        if (notes.empty()) { log ("Traccia " + juce::String (t + 1) + " non ha note da mettere a tempo."); return; }
        Notes::quantize (notes, song.barSeconds() / gridBox.getSelectedId());
        setClip (t, Notes::write (notes, song.tracks[(size_t) t]->clip));
        log ("Traccia " + juce::String (t + 1) + ": " + juce::String ((int) notes.size()) + " note spostate al più vicino "_u + gridBox.getText() + " (Annulla torna indietro).");
    }

    // Replaces a track's notes (undoable); while playing, the song carries on from where it was.
    void setClip (int track, const juce::MidiMessageSequence& next, bool undoable = true)
    {
        const bool wasPlaying = playing;
        const double pos = song.position.load();
        stopTransport(); // the audio thread doesn't read clips once stopped
        if (undoable) history.changed (track, song.tracks[(size_t) track]->clip);
        song.tracks[(size_t) track]->clip = next;
        if (patMode) // editing a pattern: it keeps what fits in its length, and the track holds exactly that
        {
            Patterns::store (pats, track, next, song.beatSeconds());
            song.tracks[(size_t) track]->clip = Patterns::part (pats, track, song.beatSeconds());
        }
        if (wasPlaying && pos >= 0.0) resumeAt (pos);
        songView.repaint();
        loadRoll (false);
    }

    void undo (bool redo)
    {
        if (recording) { log ("Prima ferma la registrazione."); return; }
        Notes::History::Step s;
        const auto current = [this] (int t) { return song.tracks[(size_t) t]->clip; };
        if (! (redo ? history.redo (current, s) : history.undo (current, s))) { log (redo ? "Niente da ripetere." : "Niente da annullare."); return; }
        if (const auto* m = std::any_cast<Song::Mixer> (&s.mixer)) { song.setMixer (*m); log (redo ? "Effetti: ripetuto." : "Effetti: annullato."); return; }
        setClip (s.track, s.clip, false);
        log ((redo ? "Ripetuto" : "Annullato") + juce::String (" nella traccia ") + juce::String (s.track + 1) + " (" + juce::String ((int) history.undos.size()) + " da annullare, "
             + juce::String ((int) history.redos.size()) + " da ripetere).");
    }

    // ---- Patterns: the playlist compiles into the clips (SONG); Notes, Steps and Rec edit the current pattern (PAT) ----
    void setPatMode (bool on)
    {
        on = on && pats.now() != nullptr;
        if (on == patMode) return;
        stopAll();
        patMode = on;
        cue = 0.0; // a place in the song means nothing in a pattern, and the other way round
        history.clear(); // its steps are clips of the other mode
        patternsChanged();
    }

    // Every track's clip from the patterns: the current pattern from 0 (PAT, looping) or the whole playlist (SONG).
    // While playing, the song carries on from where it was.
    void patternsChanged()
    {
        if (pats.empty() || recording) return;
        const bool wasPlaying = playing;
        const double pos = song.position.load();
        stopTransport(); // the audio thread doesn't read clips once stopped
        const double beat = song.beatSeconds();
        for (int i = 0; i < Song::maxTracks; ++i)
            song.tracks[(size_t) i]->clip = patMode ? Patterns::part (pats, i, beat) : Patterns::compile (pats, i, beat);
        if (wasPlaying && pos >= 0.0) resumeAt (pos);
        loadRoll (false);
        songView.repaint();
        playlistView.repaint();
    }

    void refreshPatternBox()
    {
        patternBox.clear (juce::dontSendNotification);
        for (int k = 0; k < (int) pats.patterns.size(); ++k) patternBox.addItem (pats.patterns[(size_t) k].name, k + 1);
        patternBox.setSelectedId (pats.current + 1, juce::dontSendNotification);
        patternBox.setVisible (view == 3 || (view == 1 && ! pats.empty()));
        patternMenuButton.setVisible (patternBox.isVisible());
    }

    void selectPattern (int k)
    {
        if (recording || k < 0 || k >= (int) pats.patterns.size()) return;
        pats.current = k;
        history.clear(); // its steps belong to the previous pattern
        refreshPatternBox();
        if (patMode) { patternsChanged(); showView (view); } // showView: the hint names the pattern
        playlistView.repaint();
    }

    void patternMenu()
    {
        juce::PopupMenu m, length;
        const bool any = pats.now() != nullptr;
        for (int bars : { 1, 2, 4, 8, 16 })
            length.addItem (100 + bars, juce::String (bars) + (bars == 1 ? " battuta" : " battute"), any, any && pats.now()->bars == bars);
        m.addItem (1, "Nuovo pattern");
        m.addItem (2, "Copia questo pattern", any);
        m.addItem (3, "Rinomina...", any);
        m.addItem (4, "Elimina questo pattern", pats.patterns.size() > 1);
        m.addSubMenu ("Durata", length, any);
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (patternMenuButton), [safe = SafePointer<MainComponent> (this)] (int item)
        {
            if (safe == nullptr || item == 0 || safe->recording) return;
            if (item == 1 || item == 2) safe->newPattern (item == 2);
            else if (item == 3) safe->renamePattern();
            else if (item == 4) safe->deletePattern();
            else if (item > 100 && safe->pats.now() != nullptr)
            {
                safe->pats.now()->bars = item - 100; // notes past a shorter end are kept in the pattern, just not played
                safe->patternsChanged();
                safe->loadRoll (false);
                safe->log (safe->pats.now()->name + ": " + juce::String (item - 100) + " battute.");
            }
        });
    }

    void newPattern (bool clone)
    {
        if (pats.empty()) // the song's notes so far become Pattern 1, placed at bar 1: nothing is lost
        {
            bool anyNotes = false;
            for (int i = 0; i < song.count; ++i) anyNotes |= song.tracks[(size_t) i]->clip.getNumEvents() > 0;
            if (anyNotes)
            {
                Patterns::Pattern first;
                first.name = "Pattern 1";
                if (! Patterns::fromSong (song, first)) { log ("Questo brano supera le " + juce::String (Patterns::maxBars) + " battute: non può diventare un pattern."_u); return; }
                pats.patterns.push_back (first);
                pats.playlist.push_back ({ 0, 0, 0 });
                log ("Le note scritte finora sono ora il Pattern 1 (" + juce::String (first.bars) + " battute), messo alla battuta 1 della playlist.");
            }
        }
        auto p = clone && pats.now() != nullptr ? *pats.now() : Patterns::Pattern();
        p.name = clone && pats.now() != nullptr ? pats.now()->name + " copia" : "Pattern " + juce::String (pats.patterns.size() + 1);
        pats.patterns.push_back (p);
        selectPattern ((int) pats.patterns.size() - 1);
        patternsChanged();
        refreshPatternBox();
        log (p.name + " creato: Note e Registra lo modificano; clicca nella Playlist per metterlo nel brano.");
    }

    void renamePattern()
    {
        if (pats.now() == nullptr) return;
        auto* w = new juce::AlertWindow ("Rinomina il pattern", "Nuovo nome:", juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", pats.now()->name);
        w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Annulla", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w] (int result)
        {
            const auto name = w->getTextEditorContents ("name").trim();
            if (result != 1 || name.isEmpty() || pats.now() == nullptr) return;
            pats.now()->name = name;
            refreshPatternBox();
            playlistView.repaint();
        }), true);
    }

    void deletePattern()
    {
        if (pats.patterns.size() < 2) return; // a song with patterns keeps at least one
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Elimina il pattern",
                                            "Eliminare \"" + pats.now()->name + "\" e i suoi blocchi nella playlist?", "Elimina", "Annulla", this,
                                            juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this)] (int ok)
        {
            if (ok != 1 || safe == nullptr || safe->recording || safe->pats.patterns.size() < 2) return;
            auto& s = safe->pats;
            const int k = s.current;
            const auto name = s.patterns[(size_t) k].name;
            s.patterns.erase (s.patterns.begin() + k);
            s.playlist.erase (std::remove_if (s.playlist.begin(), s.playlist.end(), [k] (const Patterns::Block& b) { return b.pattern == k; }), s.playlist.end());
            for (auto& b : s.playlist) if (b.pattern > k) --b.pattern;
            safe->playlistView.sel = -1;
            safe->selectPattern (juce::jmin (k, (int) s.patterns.size() - 1));
            safe->patternsChanged();
            safe->log ("Eliminato " + name + ".");
        }));
    }

    void playlistEdit (int k, int what) // a playlist block: edit / duplicate / delete
    {
        if (recording || k < 0 || k >= (int) pats.playlist.size()) return;
        const auto b = pats.playlist[(size_t) k];
        if (what == PlaylistView::editIt) { selectPattern (b.pattern); showView (1); return; }
        if (what == PlaylistView::duplicateIt)
        {
            pats.playlist.push_back ({ b.pattern, b.lane, juce::jmin (Patterns::maxBars - 1, b.bar + pats.patterns[(size_t) b.pattern].bars) });
            playlistView.sel = (int) pats.playlist.size() - 1;
        }
        else if (what == PlaylistView::deleteIt)
        {
            pats.playlist.erase (pats.playlist.begin() + k);
            playlistView.sel = -1;
        }
        patternsChanged();
    }

    // ---- Presets: built-in ones, plus the user's as JSON files in Documents\LocalMIDIStudio\Presets ----
    static juce::File presetsFolder() { return takesFolder().getChildFile ("Presets"); }

    void refreshPresetList()
    {
        presetBox.clear (juce::dontSendNotification);
        presetBox.addSectionHeading ("Dell'app");
        for (size_t i = 0; i < Presets::factory().size(); ++i) presetBox.addItem (Presets::factory()[i].name, (int) i + 1);
        userPresets = presetsFolder().findChildFiles (juce::File::findFiles, false, "*.json");
        userPresets.sort();
        if (! userPresets.isEmpty()) presetBox.addSectionHeading ("I tuoi");
        for (int i = 0; i < userPresets.size(); ++i) presetBox.addItem (userPresets[i].getFileNameWithoutExtension(), 1000 + i);
    }

    void loadSelectedPreset()
    {
        const int id = presetBox.getSelectedId();
        if (id <= 0) return;
        const auto json = id < 1000 ? Presets::factoryJson (Presets::factory()[(size_t) id - 1]) : userPresets[id - 1000].loadFileAsString();
        juce::String name;
        const auto error = Presets::fromJson (json, sel().params, name);
        if (error.isNotEmpty()) { log ("Preset non caricato: " + error); return; }
        for (auto& r : refreshers) r();
        log ("Preset: " + name);
    }

    void savePreset()
    {
        auto* w = new juce::AlertWindow ("Salva preset", "Nome di questo suono:", juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", "Il mio suono");
        w->addButton ("Salva", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Annulla", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w] (int result)
        {
            const auto name = w->getTextEditorContents ("name").trim();
            if (result != 1 || name.isEmpty()) return;
            presetsFolder().createDirectory();
            const auto file = presetsFolder().getChildFile (juce::File::createLegalFileName (name) + ".json");
            if (! file.replaceWithText (Presets::toJson (sel().params, name))) { log ("ERRORE: non riesco a salvare " + file.getFullPathName()); return; }
            refreshPresetList();
            presetBox.setSelectedId (1000 + userPresets.indexOf (file), juce::dontSendNotification);
            log ("Preset salvato: " + file.getFullPathName());
        }), true);
    }

    // ---- Sampler: an .sfz sample set or a single audio file, read on a background thread ----
    void chooseInstrument()
    {
        chooser = std::make_unique<juce::FileChooser> ("Carica uno strumento campionato", takesFolder(), "*.sfz;*.wav;*.flac;*.ogg;*.aif;*.aiff");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() != juce::File()) loadInstrumentFile (fc.getResult());
        });
    }

    void loadInstrumentFile (const juce::File& file, int track = -1) // -1 = the selected track
    {
        if (track < 0) track = song.selected;
        log ("Carico " + file.getFullPathName() + " nella traccia " + juce::String (track + 1) + " ...");
        say ("Carico " + file.getFileName() + "...");
        juce::Thread::launch ([safe = SafePointer<MainComponent> (this), file, track]
        {
            juce::String error;
            auto inst = Sfz::load (file, error);
            juce::MessageManager::callAsync ([safe, inst, error, file, track]
            {
                if (safe == nullptr) return;
                if (inst == nullptr) { safe->log ("Strumento non caricato: " + error); safe->showInstrumentName(); return; }
                safe->song.tracks[(size_t) track]->engine.setInstrument (inst);
                safe->instrumentFiles[(size_t) track] = file;
                if (track == drumTrack) safe->kitFile().replaceWithText (file.getFullPathName());
                const auto* s = static_cast<InstrumentSound*> (inst.get());
                safe->showInstrumentName();
                safe->log ("Traccia " + juce::String (track + 1) + ": " + s->name + " (" + juce::String ((int) s->regions.size()) + " suoni)");
            });
        });
    }

    void showInstrumentName() // everything that names the instruments: picker, pads, track rows
    {
        const auto inst = sel().instrument();
        keysBox.setTextWhenNothingSelected (inst != nullptr ? static_cast<InstrumentSound*> (inst.get())->name : juce::String ("Synth")); // a file outside the library
        auto idOf = [this] (int track) { const int k = installedFiles.indexOf (instrumentFiles[(size_t) track]);
                                         return song.tracks[(size_t) track]->engine.instrument() == nullptr ? 1 : k >= 0 ? 100 + k : 0; };
        keysBox.setSelectedId (idOf (song.selected), juce::dontSendNotification);
        pads.repaint(); // the pad names follow the loaded kit
        grid.repaint();
        songView.repaint();
    }

    SynthEngine& sel()   { return song.tracks[(size_t) song.selected.load()]->engine; } // what the keys, knobs and presets act on
    SynthEngine& drums() { return song.tracks[(size_t) drumTrack]->engine; }

    juce::String trackTitle (int i)
    {
        const auto& name = song.tracks[(size_t) i]->name;
        return name.isNotEmpty() ? name : i == 0 ? juce::String ("Tastiera") : i == drumTrack ? juce::String ("Batteria") : "Traccia " + juce::String (i + 1);
    }

    juce::String trackSubtitle (int i) // what it plays
    {
        const auto& t = *song.tracks[(size_t) i];
        const auto inst = t.engine.instrument();
        const auto* s = static_cast<InstrumentSound*> (inst.get());
        if (s == nullptr) return t.audio.empty() ? "Synth" : t.clip.getNumEvents() == 0 ? "Audio" : "Synth e audio";
        return (i == drumTrack ? "Kit " + s->name + ", " + juce::String ((int) s->regions.size()) + " suoni" : s->name) + (t.audio.empty() ? "" : " e audio");
    }

    void selectTrack (int i)
    {
        const bool changed = i != song.selected.load();
        song.selected = i;
        if (changed) { keyboardState.allNotesOff (pianoChannel); updatePanels(); songView.reveal (i); } // the bottom panel follows the track
        for (auto& r : refreshers) r(); // knobs and menus now show this track's sound
        presetBox.setSelectedId (0, juce::dontSendNotification);
        showInstrumentName();
        loadRoll(); // songs and MIDI files land here after replacing the clips
        if (view == 5) showVoice (true);
        if (view == 6) fxView.follow (i);
        repaint();
    }

    // ---- Instrument library: what is installed in the library folder, and free downloads ----
    void showLibraryMenu()
    {
        const auto root = Library::folder();
        const auto files = Library::installed (root);
        const auto sep = juce::File::getSeparatorString();
        std::map<juce::String, juce::PopupMenu> byFolder; // one submenu per top-level folder (one library each)
        for (int i = 0; i < files.size(); ++i)
        {
            const auto rel = files[i].getRelativePathFrom (root);
            byFolder[rel.contains (sep) ? rel.upToFirstOccurrenceOf (sep, false, false) : juce::String ("(cartella principale)")]
                .addItem (1 + i, rel.contains (sep) ? rel.fromFirstOccurrenceOf (sep, false, false) : rel);
        }
        juce::PopupMenu menu;
        menu.addSectionHeader ("Installati - " + root.getFullPathName());
        if (files.isEmpty()) menu.addItem (-1, "(ancora niente: scaricane uno qui sotto)", false);
        for (auto& [name, sub] : byFolder) menu.addSubMenu (name, sub);
        menu.addSectionHeader ("Da scaricare (gratis)");
        const auto& cat = Library::catalog();
        for (size_t j = 0; j < cat.size(); ++j)
        {
            const bool have = root.getChildFile (cat[j].id).isDirectory();
            menu.addItem (10000 + (int) j, juce::String (cat[j].name) + " - " + cat[j].kind + ", " + cat[j].licence + ", ~" + juce::String (cat[j].approxMb) + " MB"
                                              + (have ? "  (installato)" : ""), ! downloading && ! have);
        }
        menu.addSeparator();
        if (downloading) menu.addItem (20002, "Annulla lo scaricamento");
        menu.addItem (20000, "Scegli la cartella dei suoni...");
        menu.addItem (20001, "Apri la cartella dei suoni");
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (libraryButton), [this, files, root] (int r)
        {
            if (r >= 1 && r <= files.size()) loadInstrumentFile (files[r - 1]);
            else if (r >= 10000 && r < 10000 + (int) Library::catalog().size()) startDownload (Library::catalog()[(size_t) r - 10000], root);
            else if (r == 20002) *downloadCancel = true;
            else if (r == 20001) { root.createDirectory(); root.startAsProcess(); }
            else if (r == 20000)
            {
                chooser = std::make_unique<juce::FileChooser> ("Cartella dei suoni", root);
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
                {
                    if (fc.getResult() == juce::File()) return;
                    Library::setFolder (fc.getResult());
                    log ("Cartella dei suoni: " + fc.getResult().getFullPathName());
                });
            }
        });
    }

    void startDownload (const Library::Item& item, const juce::File& root) // clicking the menu item is the user's go-ahead
    {
        downloading = true;
        downloadCancel = std::make_shared<std::atomic<bool>> (false);
        log ("Scarico " + juce::String (item.name) + " (" + item.licence + ", ~" + juce::String (item.approxMb) + " MB) da " + item.url);
        juce::Thread::launch ([safe = SafePointer<MainComponent> (this), url = juce::String (item.url), id = juce::String (item.id),
                               name = juce::String (item.name), mb = item.approxMb, root, cancel = downloadCancel]
        {
            juce::int64 shown = 0;
            const auto err = Library::install (url, id, root, [&] (juce::int64 n)
            {
                if (n - shown < (1 << 20)) return; // update the label every MB
                shown = n;
                juce::MessageManager::callAsync ([safe, name, n, mb]
                {
                    if (safe) safe->say ("Scarico " + name + ": " + juce::String ((int) (n >> 20)) + " MB di circa " + juce::String (mb));
                });
            }, *cancel);
            juce::MessageManager::callAsync ([safe, err, name, id, root]
            {
                if (safe == nullptr) return;
                safe->downloading = false;
                safe->showInstrumentName();
                safe->log (err.isEmpty() ? name + " installato in " + root.getChildFile (id).getFullPathName() + ": sceglilo da Libreria suoni."
                                         : "Scaricamento di " + name + " non riuscito: " + err);
            });
        });
    }

    void enableAllMidiInputs()
    {
        for (auto& d : juce::MidiInput::getAvailableDevices())
            if (! deviceManager.isMidiInputDeviceEnabled (d.identifier))
                deviceManager.setMidiInputDeviceEnabled (d.identifier, true);
    }

    void say (const juce::String& line) { message = line; messageHold = 8 * 30; } // in the bottom bar for 8 seconds

    void log (const juce::String& line, bool show = true)
    {
        if (monitor.getTotalNumChars() > 50000) monitor.clear();
        monitor.moveCaretToEnd();
        monitor.insertTextAtCaret (line + "\n");
        if (show) say (line);
    }

    void addKnob (const juce::String& name, const juce::String& key, double lo, double hi, std::atomic<float> SynthParams::* member, double mid = 0)
    {
        auto* s = knobs.add (new juce::Slider (juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::TextBoxBelow));
        s->setRange (lo, hi, hi >= 24 ? 1.0 : 0.0); // semitones, cents and Hz in whole steps
        if (mid > 0) s->setSkewFactorFromMidPoint (mid);
        s->setNumDecimalPlacesToDisplay (hi >= 24 ? 0 : 3);
        s->setValue ((sel().params.*member).load(), juce::dontSendNotification);
        s->onValueChange = [this, s, member] { sel().params.*member = (float) s->getValue(); }; // always the selected track
        refreshers.push_back ([this, s, member] { s->setValue ((sel().params.*member).load(), juce::dontSendNotification); });
        knobs_[key] = { s, addLabel (name, *s), name };
        s->addMouseListener (this, false); // right-click -> MIDI Learn
        addAndMakeVisible (s);
    }

    void addCombo (juce::ComboBox& box, const juce::String& name, const juce::StringArray& items, std::atomic<int> SynthParams::* member)
    {
        box.addItemList (items, 1);
        box.setSelectedItemIndex ((sel().params.*member).load(), juce::dontSendNotification);
        box.onChange = [this, &box, member] { sel().params.*member = box.getSelectedItemIndex(); };
        refreshers.push_back ([this, &box, member] { box.setSelectedItemIndex ((sel().params.*member).load(), juce::dontSendNotification); });
        addLabel (name, box);
        addAndMakeVisible (box);
    }

    juce::Label* addLabel (const juce::String& name, juce::Component& c)
    {
        auto* l = labels.add (new juce::Label ({}, name));
        l->setJustificationType (juce::Justification::centred);
        l->setFont (Ui::font (12.5f));
        l->setMinimumHorizontalScale (0.6f); // narrow knobs: squeeze "Delay time" rather than cut it to "Delay ..."
        l->attachToComponent (&c, false);
        return l;
    }

    // ---- MIDI Learn: right-click a knob, move a hardware knob; bindings persist in midi-map.json ----
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu()) return;
        for (auto& [key, k] : knobs_)
            if (k.slider == e.eventComponent || std::any_of (mainSliders.begin(), mainSliders.end(), [&, s = k.slider] (Ui::SoundSlider* m) { return &m->slider == e.eventComponent && &m->source == s; }))
            {
                juce::PopupMenu menu;
                menu.addItem (1, "Collega a una manopola della tastiera MIDI (poi muovila)");
                menu.addItem (2, "Scollega dalla tastiera MIDI", midiMap.forParam (key) != nullptr);
                menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (e.eventComponent), [this, key = key] (int r)
                {
                    if (r == 1) { learnParam = key; log ("Muovi una manopola o un cursore della tastiera MIDI per collegarlo a " + knobs_[key].name + "..."); }
                    if (r == 2) { midiMap.forget (key); saveMidiMap(); log ("Scollegato dalla tastiera MIDI: " + knobs_[key].name); }
                });
                return;
            }
    }

    void handleController (int channel, int cc, int value) // message thread
    {
        if (learnParam.isNotEmpty() && cc != 64 && cc < 120) // not the sustain pedal (easy to hit by accident) nor channel-mode messages
        {
            midiMap.bind (channel, cc, learnParam);
            log ("Fatto: il CC " + juce::String (cc) + " del canale " + juce::String (channel) + " ora comanda " + knobs_[learnParam].name);
            learnParam = {};
            saveMidiMap();
            return;
        }
        const auto it = knobs_.find (midiMap.find (channel, cc));
        if (it != knobs_.end()) // follows the knob's own scale (e.g. log cutoff); onValueChange updates the engine
            it->second.slider->setValue (it->second.slider->proportionOfLengthToValue (value / 127.0));
    }

    void saveMidiMap()
    {
        midiMapFile().getParentDirectory().createDirectory();
        if (! midiMapFile().replaceWithText (midiMap.toJson())) log ("ERRORE: non riesco a salvare " + midiMapFile().getFullPathName());
        updateKnobLabels();
    }

    void updateKnobLabels()
    {
        for (auto& [key, k] : knobs_)
        {
            const auto* b = midiMap.forParam (key);
            k.label->setText (b != nullptr ? k.name + " CC" + juce::String (b->cc) : k.name, juce::dontSendNotification);
        }
    }

    static juce::File midiMapFile() { return settingsFile().getSiblingFile ("midi-map.json"); }

    static juce::File settingsFile()
    {
        return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory)
                   .getChildFile ("LocalMIDIStudio/audio-settings.xml");
    }

    Song song;
    PadRouter router;
    static constexpr int drumTrack = 1; // the pads always play this track
    std::array<juce::File, Song::maxTracks> instrumentFiles; // what each track loaded (for the pickers)
    juce::Array<juce::File> installedFiles;
    juce::MidiBuffer midi, keysMidi, padMidi;
    MidiQueue queue;
    double currentRate = 48000.0;
    static inline thread_local bool fromHardware = false; // set while hardware MIDI updates the on-screen keys
    juce::MidiKeyboardState keyboardState;
    Ui::Piano keyboard;
    juce::AudioDeviceSelectorComponent selector;
    juce::ComboBox wave, filterType, lfoTarget, presetBox, osc2WaveBox;
    ShapeView shapeView;
    juce::TextButton savePresetButton { "Salva preset" }, loadInstrumentButton { "Carica strumento" };
    juce::TextButton libraryButton { "Libreria suoni" };
    bool downloading = false;                                  // one download at a time (message thread)
    std::shared_ptr<std::atomic<bool>> downloadCancel = std::make_shared<std::atomic<bool>> (false); // shared with the download thread
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Array<juce::File> userPresets;
    std::vector<std::function<void()>> refreshers; // put every control back in line with engine.params
    struct Knob { juce::Slider* slider; juce::Label* label; juce::String name; };
    std::map<juce::String, Knob> knobs_; // by parameter key
    MidiMap midiMap;
    juce::String learnParam;             // parameter waiting for a hardware knob
    juce::OwnedArray<juce::Slider> knobs;
    juce::OwnedArray<Ui::SoundSlider> mainSliders; // the seven main knobs as sliders (deleted before `knobs`)
    std::vector<juce::Rectangle<int>> panels; // rebuilt by resized, drawn by paint
    std::vector<Text> texts;
    juce::Rectangle<int> soundArea, accentArea, recordArea, placeArea, hintArea, footArea, masterText;
    juce::String placeText, placeHint, message, shownFoot; // message: the last one, for messageHold ticks
    Text audioState { {}, {}, Ui::font (14.0f), Ui::green };
    juce::StringArray footItems;
    int messageHold = 0, lateHold = 0, lastOver = 0;
    bool details = false, needsMic = false, recordVoice = false, shownMoving = false, shownRecording = false;
    juce::TooltipWindow tooltips { this, 600 };
    juce::OwnedArray<juce::Label> labels;
    juce::TextEditor monitor;

    // Take being recorded (MIDI + GUI threads, guarded by takeLock) and the last saved file.
    juce::CriticalSection takeLock;
    juce::MidiMessageSequence take;
    std::atomic<bool> recording { false };
    bool playing = false;
    double cue = 0.0; // seconds: where Play starts (message thread)

    // Diagnostics: written by the audio thread, read and held by the GUI timer.
    std::atomic<double> worstBlockMs { 0.0 };
    std::atomic<int> overBudget { 0 };
    double shownWorstMs = 0.0;
    int worstHold = 0, limitHold = 0;
    juce::int64 lastHits = 0;
    float shownPeak = 0.0f;

    juce::TextButton recButton { "Registra" }, keysSource { "Tastiera" }, voiceSource { "Voce" }, micButton { "Scegli il microfono" }, playButton { "Ascolta" }, fileButton { "File" };
    juce::TextButton stopButton, backButton, forwardButton, undoButton, redoButton; // icons
    SongView songView { song, take, takeLock };
    int songBars = 4; // shown, written and looped (a pattern has its own length)
    Ui::Stepper bpmSlider { 40, 240, "Velocit\xc3\xa0"_u }, loopBars { 1, Patterns::maxBars, "Battute" };
    juce::ToggleButton clickToggle { "Metronomo" }, loopToggle { "Ripeti in loop" };
    juce::Slider masterVolume { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::TextButton tracksTab { "Tracce" }, allControlsButton { "Tutti i controlli" }, higherButton { "Pi\xc3\xb9 acuto"_u }, lowerButton { "Pi\xc3\xb9 grave"_u };
    juce::File songFile; // where the song was last saved or opened
    DrumPads pads;
    juce::ComboBox keysBox;
    juce::TextButton learnPadsButton { "Collega i pad" }, allPadsButton { "Tutti i pad" };
    NoteGrid grid;
    BarPicker barPicker;
    VoicePage voicePage;
    bool rollOn = false; // the Note tab shows the piano roll instead of the grid
    PianoRoll roll;
    Patterns::Set pats;         // empty: a song without patterns (the clips are edited directly)
    bool patMode = false;       // the clips hold the current pattern from 0 (it loops) instead of the compiled playlist
    int view = 0;               // what the SONG panel shows (showView)
    PlaylistView playlistView { pats };
    juce::TextButton playlistTab { "Playlist" }, patternMenuButton { "Pattern" };
    juce::ComboBox patternBox;
    juce::TextButton editNotesButton { "Note" }, quantizeButton, repeatBarButton { "Ripeti battuta" }, rollButton { "Piano roll" };
    juce::ComboBox gridBox;
    Notes::History history;
    juce::TextButton voiceButton { "Registra la voce" }, autotuneButton { "Autotune" };
    static constexpr double maxVoiceSeconds = 600.0; // shortcut: a voice take reserves 10 min (~115 MB at 48 kHz) while recording
    std::vector<float> micBuf;                        // audio thread: this block's microphone samples
    std::atomic<bool> hasMic { false };
    juce::TextButton settingsButton { "Impostazioni audio" }, logButton { "Log" }, detailsButton { "Dettagli tecnici" };
    SplitView splitView;
    Preview preview;        // the element playing in splitView
    juce::File previewFile; // what preview.buf holds, and at which rate
    double previewRate = 0.0;
    juce::TextButton splitTab { "Split" };
    VoiceView voiceView { song };
    juce::TextButton voiceTab { "Voce" };
    FxView fxView { song };
    juce::TextButton fxTab { "Effetti" };
    std::shared_ptr<Separate::Job> splitJob; // the last one started; shared with its thread
    // shortcut: on hot-plug every input gets re-enabled, even ones the user switched off; track user choices if that annoys
    juce::MidiDeviceListConnection midiListener = juce::MidiDeviceListConnection::make ([this]
    {
        enableAllMidiInputs();
        log ("Dispositivi MIDI cambiati: ingressi riattivati.");
    });

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

class App : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Local MIDI Studio"; }
    const juce::String getApplicationVersion() override { return "0.4.0"; }

    void initialise (const juce::String&) override
    {
        juce::LocalisedStrings::setCurrentMappings (new juce::LocalisedStrings (juce::String (R"it(language: Italian
"Audio device type:" = "Tipo di audio:"
"Output:" = "Uscita:"
"Input:" = "Ingresso:"
"Test" = "Prova"
"none" = "nessuno"
"Sample rate:" = "Frequenza:"
"Audio buffer size:" = "Blocco audio (ritardo):"
"Active MIDI inputs:" = "Ingressi MIDI attivi:"
"No MIDI inputs available" = "Nessun ingresso MIDI"
"Plays a test tone" = "Fa sentire un suono di prova"
"Control Panel" = "Pannello di controllo"
"Reset Device" = "Riavvia il dispositivo"
"Error when trying to open audio device!" = "Non riesco ad aprire il dispositivo audio!"
"Cancel" = "Annulla"
)it"), false)); // JUCE's own audio settings
        juce::LookAndFeel::setDefaultLookAndFeel (&look);
        window = std::make_unique<Window>();
        window->setUsingNativeTitleBar (true);
        window->setContentOwned (new MainComponent(), true);
        window->setResizable (true, true);
        window->setResizeLimits (MainComponent::minWidth, MainComponent::minHeight, 10000, 10000);
        window->centreWithSize (window->getWidth(), window->getHeight());
        window->setVisible (true);
    }

    void shutdown() override { window.reset(); juce::LookAndFeel::setDefaultLookAndFeel (nullptr); }
    void systemRequestedQuit() override { quit(); }

private:
    struct Window : juce::DocumentWindow
    {
        Window() : DocumentWindow ("Local MIDI Studio", juce::Colours::black, allButtons) {}
        void closeButtonPressed() override { juce::JUCEApplication::getInstance()->systemRequestedQuit(); }
    };
    Ui::Look look;
    std::unique_ptr<juce::DocumentWindow> window;
};

START_JUCE_APPLICATION (App)
