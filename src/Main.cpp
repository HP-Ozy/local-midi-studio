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
#include "Steps.h"
#include "Notes.h"
#include "Patterns.h"

class MainComponent : public juce::AudioAppComponent,
                      private juce::MidiInputCallback,
                      private juce::MidiKeyboardState::Listener,
                      private juce::Timer
{
public:
    MainComponent()
        : keyboard (keyboardState, juce::MidiKeyboardComponent::horizontalKeyboard),
          selector (deviceManager, 0, 1, 2, 2, true, false, true, false) // 0..1 input: the microphone for voice takes
    {
        auto saved = juce::XmlDocument::parse (settingsFile());
        setAudioChannels (1, 2, saved.get());
        enableAllMidiInputs();
        deviceManager.addMidiInputDeviceCallback ({}, this);
        keyboardState.addListener (this);

        song.count = 2; // track 1 = keys, track 2 = drums (the pads always play it)
        addCombo (wave, "Waveform", { "Sine", "Saw", "Square", "Triangle", "Noise", "Pulse" }, &SynthParams::wave); // index = SynthParams::wave
        addCombo (filterType, "Filter", { "Low-pass", "High-pass", "Band-pass" }, &SynthParams::filterType);
        addCombo (lfoTarget, "LFO to", { "Pitch", "Filter", "Volume", "Width" }, &SynthParams::lfoTarget); // mod wheel adds to LFO depth
        addKnob ("Tune",      "tune",      -24.0, 24.0,  &SynthParams::tune);
        addKnob ("Fine",      "fine",      -100,  100,   &SynthParams::fine);
        addKnob ("Width",     "pulseWidth", 0.05,  0.95,  &SynthParams::pulseWidth); // pulse wave only
        addCombo (osc2WaveBox, "Osc 2", { "Sine", "Saw", "Square", "Triangle", "Noise", "Pulse" }, &SynthParams::osc2Wave);
        addKnob ("Tune 2",    "osc2Tune",  -24.0, 24.0,  &SynthParams::osc2Tune);
        addKnob ("Fine 2",    "osc2Fine",  -100,  100,   &SynthParams::osc2Fine);
        addKnob ("Mix",       "osc2Mix",    0.0,  1.0,   &SynthParams::osc2Mix);
        shapeView.params = [this]() -> SynthParams& { return sel().params; };
        addAndMakeVisible (shapeView);
        addKnob ("Attack",    "attack",    0.001, 5.0,   &SynthParams::attack,    0.3);
        addKnob ("Decay",     "decay",     0.001, 5.0,   &SynthParams::decay,     0.5);
        addKnob ("Sustain",   "sustain",   0.0,   1.0,   &SynthParams::sustain);
        addKnob ("Release",   "release",   0.001, 8.0,   &SynthParams::release,   0.5);
        addKnob ("Cutoff",    "cutoff",    20.0,  20000, &SynthParams::cutoff,    1000);
        addKnob ("Resonance", "resonance", 0.5,   10.0,  &SynthParams::resonance, 2.0);
        addKnob ("LFO rate",  "lfoRate",   0.1,   20.0,  &SynthParams::lfoRate,   3.0);
        addKnob ("LFO depth", "lfoDepth",  0.0,   1.0,   &SynthParams::lfoDepth);
        addKnob ("Volume",    "gain",      0.0,   1.0,   &SynthParams::gain);
        addKnob ("Pan",       "pan",      -1.0,   1.0,   &SynthParams::pan);
        addKnob ("Drive",     "drive",     0.0,   36.0,  &SynthParams::drive); // dB into the safety clip = saturation
        addKnob ("Chorus",     "chorusMix",     0.0,  1.0, &SynthParams::chorusMix);
        addKnob ("Delay time", "delayTime",     0.02, 1.5, &SynthParams::delayTime, 0.3);
        addKnob ("Feedback",   "delayFeedback", 0.0,  0.9, &SynthParams::delayFeedback);
        addKnob ("Delay mix",  "delayMix",      0.0,  1.0, &SynthParams::delayMix);
        addKnob ("Room size",  "reverbSize",    0.0,  1.0, &SynthParams::reverbSize);
        addKnob ("Reverb mix", "reverbMix",     0.0,  1.0, &SynthParams::reverbMix);
        for (auto& gr : soundGroups())
            for (auto& key : gr.keys)
                for (auto id : { juce::Slider::rotarySliderFillColourId, juce::Slider::thumbColourId }) knobs_[key].slider->setColour (id, gr.colour);
        midiMap = MidiMap::fromJson (midiMapFile().loadFileAsString());
        updateKnobLabels();

        presetBox.setTextWhenNothingSelected ("Presets");
        presetBox.onChange = [this] { loadSelectedPreset(); };
        savePresetButton.onClick = [this] { savePreset(); };
        loadInstrumentButton.onClick = [this] { chooseInstrument(); };
        libraryButton.onClick = [this] { showLibraryMenu(); };
        pads.nameOf = [this] (int n) { const auto i = drums().instrument(); return Sfz::drumName (n, static_cast<InstrumentSound*> (i.get())); };
        pads.play = [this] (int ch, int note, bool down) { if (down) keyboardState.noteOn (ch, note, 0.8f); else keyboardState.noteOff (ch, note, 0.0f); }; // routed like the real pad
        pads.onAssign = [this] (int pad) { choosePadSound (pad); };
        pads.onLearnt = [this] { learnPadsButton.setButtonText ("Learn pads"); savePads(); log ("Pads learnt and saved: they now play the drum track."); };
        padsLabel.setText ("Drums", juce::dontSendNotification);
        padLayout.addItemList ({ "4 x 4", "2 x 8" }, 1);
        padLayout.onChange = [this] { pads.wide = padLayout.getSelectedItemIndex() == 1; resized(); pads.repaint(); savePads(); }; // 2 x 8 takes less height
        learnPadsButton.onClick = [this]
        {
            if (pads.learning >= 0) { pads.learning = -1; loadPads(); learnPadsButton.setButtonText ("Learn pads"); log ("Pad learning cancelled."); }
            else { pads.learning = 0; learnPadsButton.setButtonText ("Cancel learning"); log ("Learn pads: hit, on the keyboard, the pad lit in blue on screen - 16 in order (pad 1 = bottom-left)."); }
            pads.repaint();
        };
        stepsButton.setClickingTogglesState (true);
        stepsButton.setTooltip ("Step sequencer: click the squares to build a one-bar drum pattern, repeated over the bars");
        stepsButton.onClick = [this]
        {
            if (stepsButton.getToggleState() && ! pats.empty() && view != 1) showView (1); // in a song with patterns the steps edit the current one
            refreshSteps();
            updatePanels();
        };
        stepBars.setRange (1.0, 64.0, 1.0);
        stepBars.setValue (4.0, juce::dontSendNotification);
        stepBars.setTextValueSuffix (" bars");
        stepBars.onValueChange = [this] { writeSteps(); };
        steps.nameOf = [this] (int r) { return pads.nameOf (pads.sounds[(size_t) r]); };
        steps.onChange = [this] { writeSteps(); };
        loadPads();
        for (auto* c : std::initializer_list<juce::Component*> { &pads, &padsLabel, &padLayout, &learnPadsButton, &stepsButton, &steps, &stepBars })
        {
            c->setWantsKeyboardFocus (false);
            addAndMakeVisible (c);
        }
        showInstrumentName();
        for (auto* c : std::initializer_list<juce::Component*> { &presetBox, &savePresetButton, &libraryButton, &loadInstrumentButton, &instrumentLabel })
        {
            c->setWantsKeyboardFocus (false);
            addAndMakeVisible (c);
        }
        refreshPresetList();

        monitor.setMultiLine (true);
        monitor.setReadOnly (true);
        monitor.setFont (juce::Font (juce::Font::getDefaultMonospacedFontName(), 14.0f, juce::Font::plain));
        keyboard.setKeyPressBaseOctave (5); // computer keys A..K play from middle C (MIDI 60)
        for (auto* b : { &recButton, &backButton, &playButton, &stopButton, &forwardButton, &fileButton })
        {
            b->setWantsKeyboardFocus (false); // keep computer keys playing the on-screen piano
            addAndMakeVisible (b);
        }
        recButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff8b1e1e));
        playButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff2f7d4a));
        recButton.onClick = [this] { startRecording(); };
        playButton.onClick = [this] { startPlayback(); };
        stopButton.onClick = [this] { if (playing || recording || preview.playing()) stopAll(); else seek (0.0); }; // already stopped: back to bar 1
        backButton.onClick = [this] { skipBar (-1); };
        forwardButton.onClick = [this] { skipBar (1); };
        for (auto* b : { &backButton, &forwardButton }) b->setRepeatSpeed (400, 150); // held down: keeps going
        backButton.setTooltip ("Back one bar (Left arrow; Home: start of the song)");
        forwardButton.setTooltip ("Forward one bar (Right arrow)");
        fileButton.onClick = [this] { showFileMenu(); };

        // Song: tracks view, tempo, metronome, more tracks
        songView.trackName = [this] (int i) { return trackName (i); };
        songView.onSelect = [this] (int i) { selectTrack (i); };
        songView.onSeek = [this] (double t) { seek (t); };
        songView.onDropAudio = [this] (const juce::File& f, int track, double at) { return dropAudio (f, track, at); };
        songView.onRegionEdit = [this] (int track, int region, int what, double at) { return editRegion (track, region, what, at); };
        songView.onTrackMenu = [this] (int i)
        {
            juce::PopupMenu m;
            m.addItem (1, "Delete track " + juce::String (i + 1), i > drumTrack); // tracks 1 (keys) and 2 (drums the pads play) stay
            m.addItem (2, "Clear track " + juce::String (i + 1) + " (notes and audio)");
            m.showMenuAsync (juce::PopupMenu::Options(), [this, i] (int item) { if (item == 1) deleteTrack (i); else if (item == 2) clearTrack (i); });
        };
        bpmSlider.setRange (40.0, 240.0, 1.0);
        bpmSlider.setValue (song.bpm.load(), juce::dontSendNotification);
        bpmSlider.setTextValueSuffix (" BPM");
        bpmSlider.onValueChange = [this] // patterns and a step pattern follow the tempo
        {
            song.bpm = bpmSlider.getValue();
            if (! pats.empty()) patternsChanged();
            else if (stepsOwnClip()) writeSteps();
        };
        clickToggle.setToggleState (song.metronome.load(), juce::dontSendNotification);
        clickToggle.onClick = [this] { song.metronome = clickToggle.getToggleState(); };
        masterVolume.setRange (0.0, 1.0);
        masterVolume.setValue (song.master.load(), juce::dontSendNotification);
        masterVolume.onValueChange = [this] { song.master = (float) masterVolume.getValue(); };
        masterVolume.setTooltip ("Master volume (all tracks, also the exported song)");
        addTrackButton.onClick = [this]
        {
            if (song.count >= Song::maxTracks) { log ("All " + juce::String (Song::maxTracks) + " tracks are in use."); return; }
            ++song.count; // engines exist already: nothing is allocated for the audio thread
            selectTrack (song.count - 1);
            songView.repaint();
        };
        // The SONG panel shows one view at a time, the bottom panel one tab at a time
        tracksTab.onClick = [this] { showView (0); };
        editNotesButton.onClick = [this] { showView (1); };
        playlistTab.onClick = [this] { showView (3); };
        splitTab.onClick = [this] { showView (4); };
        voiceTab.onClick = [this] { showView (5); };
        voiceTab.setTooltip ("The selected track's voice as notes: see which note autotune takes it to, and drag it to another");
        voiceView.onSeek = [this] (double t) { seek (t); };
        voiceView.onChange = [this] (int track, const Autotune::Settings& s) { setAutotune (track, s); };
        splitTab.setTooltip ("Split a finished song into its elements: bass, guitar, piano, voice, each drum and cymbal");
        splitView.onChoose = [this] { chooseSplit(); };
        splitView.onSong = [this] (const juce::File& f) { startSplit (f); };
        splitView.onCancel = [this] { if (splitJob != nullptr) splitJob->cancel(); };
        splitView.onEarlier = [this] { showEarlierSplits(); };
        splitView.onOpen = [this] { openSplit(); };
        splitView.onPlay = [this] (const Separate::Element& e, double from) { playElement (e, from); };
        splitView.onAdd = [this] (const Separate::Element& e) { addElement (e); };
        playlistTab.setTooltip ("Patterns placed over the song: click to place the current pattern, drag to move, right-click to duplicate or delete");
        patternMenuButton.setTooltip ("New, clone, rename, delete the current pattern, or change its length");
        patternMenuButton.onClick = [this] { patternMenu(); };
        patternBox.setTooltip ("The current pattern: Notes, Steps and Rec edit it, the playlist places it");
        patternBox.onChange = [this] { if (const int k = patternBox.getSelectedId() - 1; k >= 0 && k != pats.current) selectPattern (k); };
        playlistView.onEdit = [this] { patternsChanged(); };
        playlistView.onSeek = [this] (double bar) { seek (bar * song.barSeconds()); };
        playlistView.onOpen = [this] (int pattern) { selectPattern (pattern); showView (1); };
        playlistView.onMenu = [this] (int block, int item) { playlistEdit (block, item); };
        tracksTab.setTooltip ("The tracks over time: select, mute, solo, drop audio files");
        editNotesButton.setTooltip ("Piano roll of the selected track: add, move, stretch and delete notes");
        soundTab.onClick = [this] { drumsTab.setToggleState (false, juce::dontSendNotification); updatePanels(); };
        drumsTab.onClick = [this] { drumsTab.setToggleState (true, juce::dontSendNotification); updatePanels(); };
        soundTab.setTooltip ("Instrument, preset and knobs of the selected track");
        drumsTab.setTooltip ("Drum kit, pads and step sequencer (the pads always play the drum track)");
        allControlsButton.setClickingTogglesState (true);
        allControlsButton.setTooltip ("Show every knob: oscillators, envelope, filter, LFO, effects");
        allControlsButton.onClick = [this] { updatePanels(); };
        keyboardButton.setClickingTogglesState (true);
        keyboardButton.setToggleState (true, juce::dontSendNotification);
        keyboardButton.setTooltip ("Show or hide the on-screen piano");
        keyboardButton.onClick = [this] { updatePanels(); if (keyboard.isVisible()) keyboard.grabKeyboardFocus(); };
        for (auto* b : { &tracksTab, &playlistTab, &editNotesButton, &voiceTab, &splitTab, &soundTab, &drumsTab, &allControlsButton, &keyboardButton })
            b->setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff2d6f99));
        roll.onCommit = [this] { commitRoll(); };
        quantizeButton.onClick = [this] { quantizeTrack(); };
        undoButton.onClick = [this] { undo (false); };
        redoButton.onClick = [this] { undo (true); };
        loopToggle.setTooltip ("Loop recording: Rec cycles over these bars, every pass is added to the track and heard on the next");
        voiceButton.setTooltip ("Records the microphone into the selected track while the song plays; click again (or Stop) to finish");
        voiceButton.setColour (juce::TextButton::buttonColourId, juce::Colour (0xff8b1e1e));
        voiceButton.onClick = [this] { if (recording) stopAll(); else startRecording (true); };
        autotuneButton.setTooltip ("Autotune for the selected track's voice, already recorded or still to record. The original is kept: Off brings it back");
        autotuneButton.setColour (juce::TextButton::buttonOnColourId, juce::Colour (0xff2d6f99));
        autotuneButton.onClick = [this] { showAutotuneMenu(); };
        loopBars.setRange (1.0, 16.0, 1.0);
        loopBars.setValue (4.0, juce::dontSendNotification);
        loopBars.setTextValueSuffix (" bars");
        quantizeButton.setTooltip ("Move the selected track's notes to the nearest grid step");
        for (auto [name, perBar] : { std::pair<const char*, int> { "1/4", 4 }, { "1/8", 8 }, { "1/16", 16 }, { "1/32", 32 }, { "1/8 triplet", 12 }, { "1/16 triplet", 24 } })
            gridBox.addItem (name, perBar); // id = steps per bar
        gridBox.setSelectedId (16, juce::dontSendNotification);
        gridBox.setTooltip ("Piano roll grid: where notes snap, and what Quantize moves them to");
        gridBox.onChange = [this] { loadRoll (false); };
        roll.setVisible (false);
        fileButton.setTooltip ("New, open, save and export songs, MIDI files");
        songHint.setColour (juce::Label::textColourId, juce::Colours::grey);

        // Drums section (by the pads) and what the keys play (by the keyboard)
        kitBox.onChange = [this] { if (const int k = kitBox.getSelectedId() - 100; k >= 0 && k < installedFiles.size()) loadInstrumentFile (installedFiles[k], drumTrack); };
        keysBox.onChange = [this]
        {
            const int id = keysBox.getSelectedId();
            if (id == 1) { sel().setInstrument (nullptr); instrumentFiles[(size_t) song.selected.load()] = juce::File(); showInstrumentName(); }
            else if (id >= 100 && id - 100 < installedFiles.size()) loadInstrumentFile (installedFiles[id - 100]);
        };
        keysLabel.setText ("Instrument", juce::dontSendNotification);
        drumVolume.setRange (0.0, 1.0);
        drumVolume.setValue (drums().params.gain.load(), juce::dontSendNotification);
        drumVolume.onValueChange = [this] { drums().params.gain = (float) drumVolume.getValue(); if (song.selected == drumTrack) for (auto& r : refreshers) r(); };
        drumVolume.setTooltip ("Drum volume");
        padsLabel.setText ("Kit", juce::dontSendNotification);
        settingsButton.onClick = [this] { openSettings(); };
        logButton.setClickingTogglesState (true);
        logButton.onClick = [this] { monitor.setVisible (logButton.getToggleState()); }; // the full log covers the tracks
        lastLog.setColour (juce::Label::textColourId, juce::Colour (0xffb8c0c8));
        status.setFont (juce::Font (12.0f));
        for (auto* c : std::initializer_list<juce::Component*> { &monitor, &keyboard, &status, &songView, &bpmSlider, &clickToggle,
                                                                 &addTrackButton, &songHint, &kitBox, &keysBox, &keysLabel, &drumVolume, &masterVolume, &masterLabel,
                                                                 &settingsButton, &logButton, &lastLog,
                                                                 &editNotesButton, &quantizeButton, &gridBox, &undoButton, &redoButton, &loopToggle, &loopBars, &voiceButton, &autotuneButton,
                                                                 &splitTab, &voiceTab, &tracksTab, &playlistTab, &patternBox, &patternMenuButton,
                                                                 &soundTab, &drumsTab, &allControlsButton, &keyboardButton })
        {
            if (c != &keyboard) c->setWantsKeyboardFocus (false);
            addAndMakeVisible (c);
        }
        roll.setWantsKeyboardFocus (false);
        addChildComponent (roll);
        addChildComponent (playlistView);
        addChildComponent (splitView);
        addChildComponent (voiceView);
        monitor.setVisible (false);
        setWantsKeyboardFocus (true);              // Space and Delete still work with the piano hidden (the timer gives focus here)
        setMouseClickGrabsKeyboardFocus (false);   // ...but a click on the background doesn't take it from the piano
        showView (0);
        updatePanels();
        if (deviceManager.getCurrentAudioDevice() == nullptr) juce::MessageManager::callAsync ([safe = SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->openSettings(); });
        refreshInstrumentBoxes();
        // "Local MIDI Studio.exe" <song.lmsong> opens that song; without it, the last kit. Never both: two async kit loads would race.
        const auto arg = juce::JUCEApplication::getCommandLineParameterArray()[0]; // Windows' own parsing: quotes and spaces handled
        const auto startSong = arg.isEmpty() ? juce::File() : juce::File::getCurrentWorkingDirectory().getChildFile (arg);
        if (startSong.hasFileExtension ("lmsong") && startSong.existsAsFile()) openSong (startSong);
        else loadDefaultKit();

        log ("MIDI inputs: " + juce::String (juce::MidiInput::getAvailableDevices().size()) + " found, all enabled.");
        setSize (1280, 800);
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

    // Knob groups of the sound panels: title, accent colour, optional selector, knobs by parameter key.
    struct SoundGroup { juce::String title; juce::Colour colour; juce::ComboBox* combo; juce::StringArray keys; juce::Component* view = nullptr; };
    std::vector<SoundGroup> soundGroups()
    {
        return { { "OSCILLATOR", juce::Colour (0xfff0a030), &wave,       { "tune", "fine", "pulseWidth" } },
                 { "OSC 2",      juce::Colour (0xfff0a030), &osc2WaveBox, { "osc2Tune", "osc2Fine", "osc2Mix" } },
                 { "ENVELOPE",   juce::Colour (0xff5ec27a), nullptr,     { "attack", "decay", "sustain", "release" } },
                 { "SHAPE",      juce::Colour (0xffdde2e7), nullptr,     {}, &shapeView },
                 { "FILTER",     juce::Colour (0xff3fa7d6), &filterType, { "cutoff", "resonance" } },
                 { "LFO",        juce::Colour (0xffb07ee8), &lfoTarget,  { "lfoRate", "lfoDepth" } },
                 { "EFFECTS",    juce::Colour (0xffe8687a), nullptr,     { "chorusMix", "delayTime", "delayFeedback", "delayMix", "reverbSize", "reverbMix" } },
                 { "OUTPUT",     juce::Colour (0xffdde2e7), nullptr,     { "drive", "gain", "pan" } } };
    }

    // Registers a titled panel (drawn by paint) and returns the room inside it.
    juce::Rectangle<int> panel (juce::Rectangle<int> area, const juce::String& title, juce::Colour colour)
    {
        panels.push_back ({ area, title, colour });
        return area.reduced (6).withTrimmedTop (16);
    }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (findColour (juce::ResizableWindow::backgroundColourId));
        g.setColour (juce::Colour (0xff15181c)); // top and bottom bars
        g.fillRect (getLocalBounds().removeFromTop (barH));
        g.fillRect (getLocalBounds().removeFromBottom (footH));
        for (auto& p : panels)
        {
            g.setColour (juce::Colour (0xff252a30));
            g.fillRoundedRectangle (p.area.toFloat(), 6.0f);
            g.setColour (p.colour);
            g.fillRect (p.area.getX() + 6, p.area.getY(), p.area.getWidth() - 12, 2);
            g.setFont (juce::Font (11.0f, juce::Font::bold));
            g.drawText (p.title, p.area.reduced (8, 4).removeFromTop (14), juce::Justification::centredLeft);
        }
    }

    void resized() override
    {
        panels.clear();
        auto r = getLocalBounds();
        auto bar = r.removeFromTop (barH).reduced (8, 7); // transport (with the voice), tempo, master | file menu, audio settings
        for (auto [b, w] : { std::pair<juce::Component*, int> { &recButton, 64 }, { &voiceButton, 90 }, { &autotuneButton, 130 }, { &backButton, 40 }, { &playButton, 64 }, { &stopButton, 64 }, { &forwardButton, 40 } })
        { b->setBounds (bar.removeFromLeft (w)); bar.removeFromLeft (4); }
        bar.removeFromLeft (12);
        bpmSlider.setBounds (bar.removeFromLeft (140));
        bar.removeFromLeft (6);
        clickToggle.setBounds (bar.removeFromLeft (64));
        masterLabel.setBounds (bar.removeFromLeft (46));
        masterVolume.setBounds (bar.removeFromLeft (120));
        settingsButton.setBounds (bar.removeFromRight (120));
        bar.removeFromRight (6);
        fileButton.setBounds (bar.removeFromRight (80));

        auto foot = r.removeFromBottom (footH).reduced (10, 1); // keyboard toggle | last message | diagnostics | log
        keyboardButton.setBounds (foot.removeFromLeft (84).reduced (0, 4));
        foot.removeFromLeft (10);
        logButton.setBounds (foot.removeFromRight (56).reduced (0, 4));
        foot.removeFromRight (10);
        status.setBounds (foot.removeFromRight (foot.getWidth() / 2));
        lastLog.setBounds (foot);

        r.reduce (8, 6);
        if (keyboardButton.getToggleState()) { keyboard.setBounds (r.removeFromBottom (110)); r.removeFromBottom (6); }

        // Bottom panel: Sound or Drums of the selected track; its height follows what it shows
        const bool drumsOn = drumsTab.getToggleState(), all = allControlsButton.getToggleState(), stepsOn = stepsButton.getToggleState();
        auto bottom = r.removeFromBottom (28 + (drumsOn ? (stepsOn ? 360 : pads.wide ? 150 : 210) : (all ? 296 : 162)));
        r.removeFromBottom (6);
        auto tabs = bottom.removeFromTop (28).withTrimmedBottom (4);
        soundTab.setBounds (tabs.removeFromLeft (80));
        tabs.removeFromLeft (2);
        drumsTab.setBounds (tabs.removeFromLeft (80));
        tabs.removeFromLeft (12);
        allControlsButton.setBounds (tabs.removeFromRight (110));
        instrumentLabel.setBounds (tabs);
        if (drumsOn)
        {
            auto d = panel (bottom, "DRUMS", juce::Colour (0xfff0a030));
            auto row = d.removeFromTop (26); // kit + volume, steps, pad layout
            padsLabel.setBounds (row.removeFromLeft (34));
            kitBox.setBounds (row.removeFromLeft (300));
            row.removeFromLeft (6);
            drumVolume.setBounds (row.removeFromLeft (100));
            row.removeFromLeft (12);
            stepsButton.setBounds (row.removeFromLeft (60));
            row.removeFromLeft (6);
            stepBars.setBounds (row.removeFromLeft (150));
            learnPadsButton.setBounds (row.removeFromRight (130));
            row.removeFromRight (6);
            padLayout.setBounds (row.removeFromRight (80));
            d.removeFromTop (6);
            steps.setBounds (d);
            pads.setBounds (d.withWidth (juce::jmin (d.getWidth(), pads.wide ? 1100 : 560)));
        }
        else
        {
            auto row = bottom.removeFromTop (28); // what the keys play on this track, its presets
            keysLabel.setBounds (row.removeFromLeft (72));
            keysBox.setBounds (row.removeFromLeft (280));
            row.removeFromLeft (14);
            presetBox.setBounds (row.removeFromLeft (220));
            row.removeFromLeft (6);
            savePresetButton.setBounds (row.removeFromLeft (110));
            row.removeFromLeft (14);
            libraryButton.setBounds (row.removeFromLeft (90));
            row.removeFromLeft (6);
            loadInstrumentButton.setBounds (row.removeFromLeft (140));
            bottom.removeFromTop (6);
            if (! all)
            {
                const int n = (int) std::size (simpleKnobs), sw = juce::jmin (100, (bottom.getWidth() - 12) / n);
                auto line = panel (bottom.removeFromTop (128).withWidth (n * sw + 12), "SOUND", juce::Colour (0xff3fa7d6)).withTrimmedTop (18); // 18: knob labels
                for (auto* key : simpleKnobs) knobs_.at (key).slider->setBounds (line.removeFromLeft (sw));
            }
            const auto groups = soundGroups();
            auto slotsOf = [] (const SoundGroup& gr) { return gr.keys.size() + (gr.combo != nullptr ? 2 : 0) + (gr.view != nullptr ? 3 : 0); }; // a selector takes two slots, a view three
            for (auto [from, to] : { std::pair { 0, 4 }, std::pair { 4, 8 } }) // every knob: two rows of sound panels
            {
                if (! all) break;
                auto line = bottom.removeFromTop (128);
                int slots = 0;
                for (int g = from; g < to; ++g) slots += slotsOf (groups[(size_t) g]);
                const int w = (line.getWidth() - 6 * (to - from - 1)) / juce::jmax (1, slots);
                for (int g = from; g < to; ++g)
                {
                    const auto& gr = groups[(size_t) g];
                    const int n = slotsOf (gr);
                    auto area = panel (g == to - 1 ? line : line.removeFromLeft (n * w), gr.title, gr.colour).withTrimmedTop (18); // 18: knob labels
                    line.removeFromLeft (6);
                    const int sw = area.getWidth() / n;
                    if (gr.combo != nullptr) gr.combo->setBounds (area.removeFromLeft (2 * sw).withSizeKeepingCentre (2 * sw - 12, 26));
                    if (gr.view != nullptr) gr.view->setBounds (area.withTop (area.getY() - 18)); // no knob labels above it
                    for (auto& key : gr.keys) knobs_.at (key).slider->setBounds (area.removeFromLeft (sw));
                }
                bottom.removeFromTop (6);
            }
        }

        auto songArea = panel (r, "SONG", juce::Colour (0xff3fa7d6));
        auto songHeader = songArea.removeFromTop (26);
        for (auto* b : { &tracksTab, &playlistTab, &editNotesButton, &voiceTab, &splitTab }) { b->setBounds (songHeader.removeFromLeft (70)); songHeader.removeFromLeft (2); }
        songHeader.removeFromLeft (14);
        patternBox.setBounds (songHeader.removeFromLeft (120));
        songHeader.removeFromLeft (4);
        patternMenuButton.setBounds (songHeader.removeFromLeft (76));
        songHeader.removeFromLeft (14);
        for (auto [b, w] : { std::pair<juce::Component*, int> { &addTrackButton, 80 }, { &undoButton, 56 }, { &redoButton, 56 }, { &loopToggle, 54 }, { &loopBars, 118 }, { &quantizeButton, 80 }, { &gridBox, 96 } })
        { b->setBounds (songHeader.removeFromLeft (w)); songHeader.removeFromLeft (6); }
        songHint.setBounds (songHeader);
        songArea.removeFromTop (4);
        songView.setBounds (songArea);
        roll.setBounds (songArea);
        playlistView.setBounds (songArea);
        splitView.setBounds (songArea);
        voiceView.setBounds (songArea);
        monitor.setBounds (songArea);
    }

    // The SONG panel shows one view: 0 the tracks, 1 the notes of the selected track, 3 the playlist, 4 a song split into its elements,
    // 5 the voice of the selected track as notes.
    // In a song with patterns, Notes edits the current pattern (PAT: it loops) and every other view plays the song.
    void showView (int v)
    {
        view = v;
        if (v != 4) preview.stop(); // its Stop button is there
        setPatMode (v == 1);
        tracksTab.setToggleState (v == 0, juce::dontSendNotification);
        editNotesButton.setToggleState (v == 1, juce::dontSendNotification);
        playlistTab.setToggleState (v == 3, juce::dontSendNotification);
        splitTab.setToggleState (v == 4, juce::dontSendNotification);
        if (v == 1) loadRoll();
        roll.setVisible (v == 1);
        songView.setVisible (v == 0);
        playlistView.setVisible (v == 3);
        splitView.setVisible (v == 4);
        voiceTab.setToggleState (v == 5, juce::dontSendNotification);
        if (v == 5) voiceView.load (true);
        voiceView.setVisible (v == 5);
        quantizeButton.setVisible (v == 1);
        gridBox.setVisible (v == 1);
        refreshPatternBox();
        songHint.setText (v == 0 ? "Click the bar numbers: play from there  |  click a track to select it  |  drop audio files on it  |  Ctrl+wheel: zoom"
                        : v == 1 ? (patMode ? "Editing " + pats.now()->name + " (it loops)  |  click: add  |  Ctrl+drag: select  |  Ctrl+C / V / D  |  bottom strip: velocity"
                                            : juce::String ("Click: add  |  drag: move / stretch  |  Ctrl+drag: select  |  Ctrl+C / V / D, Del  |  bottom strip: velocity"))
                        : v == 2 ? "Drag on the curves: your own target  |  double-click a suggestion: play it"
                        : v == 4 ? "Play: hear one element  |  click its wave: from there  |  + Song: adds it to the current song"
                        : v == 5 ? "Wheel: up / down  |  Shift+wheel: move in time"
                                 : "Click the bar numbers: play from there  |  click: place the current pattern  |  drag: move  |  right-click: duplicate / delete  |  double-click: edit", juce::dontSendNotification);
    }

    // What the bottom panel and the keyboard show: one tab at a time, every knob only on request.
    static constexpr const char* simpleKnobs[] = { "gain", "pan", "cutoff", "attack", "release", "reverbMix", "delayMix" };
    void updatePanels()
    {
        const bool drumsOn = drumsTab.getToggleState(), all = allControlsButton.getToggleState(), stepsOn = stepsButton.getToggleState();
        soundTab.setToggleState (! drumsOn, juce::dontSendNotification);
        for (auto* c : std::initializer_list<juce::Component*> { &keysLabel, &keysBox, &presetBox, &savePresetButton, &libraryButton, &loadInstrumentButton, &allControlsButton })
            c->setVisible (! drumsOn);
        for (auto& gr : soundGroups())
        {
            for (auto& key : gr.keys)
                knobs_.at (key).slider->setVisible (! drumsOn && (all || std::any_of (std::begin (simpleKnobs), std::end (simpleKnobs), [&] (const char* k) { return key == k; })));
            if (gr.combo != nullptr) gr.combo->setVisible (! drumsOn && all);
            if (gr.view != nullptr) gr.view->setVisible (! drumsOn && all);
        }
        for (auto* c : std::initializer_list<juce::Component*> { &padsLabel, &kitBox, &drumVolume, &stepsButton }) c->setVisible (drumsOn);
        steps.setVisible (drumsOn && stepsOn);
        stepBars.setVisible (drumsOn && stepsOn);
        for (auto* c : std::initializer_list<juce::Component*> { &pads, &padLayout, &learnPadsButton }) c->setVisible (drumsOn && ! stepsOn);
        keyboard.setVisible (keyboardButton.getToggleState());
        resized();
        repaint();
    }

    void showFileMenu()
    {
        juce::PopupMenu m;
        m.addItem (1, "New song (default sounds, no notes)");
        m.addItem (2, "Open song...");
        m.addItem (3, "Save song...");
        m.addSeparator();
        m.addItem (4, "Open MIDI file...");
        m.addItem (5, "Export song as WAV...");
        m.addSeparator();
        m.addItem (6, "Make the current sounds and tracks the default for New song");
        m.addItem (7, "Open the LocalMIDIStudio folder");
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

    void showAutotuneMenu()
    {
        const int track = song.selected.load();
        const auto& now = song.tracks[(size_t) track]->audio.tune;
        juce::PopupMenu m, major, minor, key;
        m.addSectionHeader ("Autotune, track " + trackName (track));
        const char* hints[] { "", " (gentle, keeps vibrato)", " (clearly in tune)", " (the famous effect)" };
        for (int i = 0; i < Autotune::modeNames.size(); ++i) m.addItem (1 + i, Autotune::modeNames[i] + hints[i], true, now.mode == i);
        key.addItem (100, Autotune::keyName (0) + " (if you don't know the key)", true, now.key == 0);
        for (int k = 1; k < Autotune::keys; ++k) (k <= 12 ? major : minor).addItem (100 + k, Autotune::keyName (k), true, now.key == k);
        key.addSubMenu ("Major", major);
        key.addSubMenu ("Minor", minor);
        m.addSeparator();
        m.addSubMenu ("Key of the song: " + Autotune::keyName (now.key), key, now.mode > 0);
        m.addItem (200, "See and change the notes...");
        m.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&autotuneButton), [safe = SafePointer<MainComponent> (this), track] (int item)
        {
            if (safe == nullptr || item == 0) return;
            if (item == 200) { safe->showView (5); return; }
            auto s = safe->song.tracks[(size_t) track]->audio.tune; // the notes chosen by hand stay
            (item >= 100 ? s.key : s.mode) = item >= 100 ? item - 100 : item - 1;
            safe->setAutotune (track, s);
        });
    }

    void openSettings() // audio device, sample rate, buffer, MIDI inputs, test tone
    {
        selector.setSize (520, 380);
        juce::DialogWindow::LaunchOptions o;
        o.content.setNonOwned (&selector);
        o.dialogTitle = "Audio & MIDI settings";
        o.dialogBackgroundColour = findColour (juce::ResizableWindow::backgroundColourId);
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
                                         { if (safe) safe->log (text); });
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
            else grabKeyboardFocus(); // piano hidden: Space and Delete come here
        }
        const double pos = song.position.load();
        if (playing && ! recording && song.loopLen.load() == 0 && pos > song.length() + 2.0) stopTransport(); // played to the end (+ release tails)
        songView.setPlayhead ((playing || recording) ? pos : -1.0);
        songView.cue = cue;
        if (voiceView.isVisible()) { voiceView.setPlayhead ((playing || recording) ? pos : -1.0); voiceView.cue = cue; voiceView.repaint(); }
        if (splitView.isVisible()) splitView.setPlaying (preview.playing() ? previewFile : juce::File(), preview.part());
        if (roll.isVisible()) { roll.playhead = (playing || recording) ? pos : cue; roll.repaint(); } // stopped: where Play starts
        if (playlistView.isVisible()) { playlistView.cueBar = cue / song.barSeconds(); playlistView.playheadBar = songView.playhead >= 0.0 ? songView.playhead / song.barSeconds() : -1.0; playlistView.repaint(); }
        if (const int s = (playing || recording) && pos >= 0.0 ? (int) (std::fmod (pos, song.barSeconds()) / song.barSeconds() * Steps::steps) : -1; s != steps.playStep)
        { steps.playStep = s; steps.repaint(); }
        recButton.setButtonText (! recording ? "Rec" : pos < 0.0 ? "count-in " + juce::String ((int) std::ceil (-pos / song.beatSeconds()))
                                                                 : "REC  " + juce::String (pos, 1) + " s");
        voiceButton.setButtonText (recording && song.voiceTrack.load() >= 0 ? "Stop voice" : "Rec voice");
        {
            const int mode = song.tracks[(size_t) song.selected.load()]->audio.tune.mode;
            autotuneButton.setButtonText (mode > 0 ? "Autotune: " + Autotune::modeNames[mode] : juce::String ("Autotune"));
            autotuneButton.setToggleState (mode > 0, juce::dontSendNotification);
        }
        songView.repaint();
        pads.tick();
        shapeView.check();
        // Diagnostics, held so they're readable: worst callback for 2 s, limiter flag for 1 s, level with a falling peak.
        const double w = worstBlockMs.exchange (0.0);
        if (w > shownWorstMs || ++worstHold > 60) { shownWorstMs = w; worstHold = 0; }
        const auto hits = song.limiterHits.load();
        limitHold = hits != lastHits ? 30 : juce::jmax (0, limitHold - 1);
        lastHits = hits;
        shownPeak = juce::jmax (song.peakLevel.exchange (0.0f), shownPeak * 0.9f);

        juce::String s;
        double budgetMs = 0;
        if (auto* d = deviceManager.getCurrentAudioDevice())
        {
            const double sr = d->getCurrentSampleRate();
            budgetMs = d->getCurrentBufferSizeSamples() * 1000.0 / sr;
            const double ms = (d->getCurrentBufferSizeSamples() + d->getOutputLatencyInSamples()) * 1000.0 / sr;
            s << d->getName() << "  |  " << sr << " Hz  |  ~" << juce::String (ms, 1) << " ms output latency";
            s << "  |  mic: " << (hasMic ? deviceManager.getAudioDeviceSetup().inputDeviceName : juce::String ("none"));
            if (d->getXRunCount() >= 0) s << "  |  driver underruns " << d->getXRunCount();
        }
        else s << "NO AUDIO DEVICE - open Audio settings";
        s << "\nCPU " << juce::String (deviceManager.getCpuUsage() * 100.0, 1) << "%"
          << "  |  worst block " << juce::String (shownWorstMs, 2) << " of " << juce::String (budgetMs, 1) << " ms"
          << "  |  over budget " << overBudget.load()
          << "  |  level " << (shownPeak > 1e-4f ? juce::String (juce::Decibels::gainToDecibels (shownPeak), 1) + " dBFS" : juce::String ("-inf"))
          << "  |  voices " << song.activeVoices();
        if (limitHold > 0) s << "  |  LIMITING";
        if (queue.dropped > 0) s << "  |  MIDI dropped " << queue.dropped.load();
        const bool problem = limitHold > 0 || overBudget > 0 || queue.dropped > 0;
        status.setColour (juce::Label::textColourId, problem ? juce::Colours::orange : juce::Colours::white);
        status.setText (s, juce::dontSendNotification);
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
            if (! hasMic) { openSettings(); log ("No microphone: pick it under \"Input\" in these settings, close them, then press Rec voice again."); return; }
            if (loopToggle.getToggleState()) { log ("Voice takes don't loop: untick Loop first."); return; }
            song.voiceTake.setSize (1, (int) (maxVoiceSeconds * currentRate), false, true); // here, never on the audio thread
            song.voiceEnd = 0;
            song.voiceTrack = song.selected.load(); // the track's notes keep playing; its old voice doesn't
            song.recordTrack = -1;
            song.loopLen = 0;
            song.startPos = -(juce::int64) std::llround (song.barSeconds() * currentRate);
            song.run = true;
            recording = true;
            log ("Recording the microphone into track " + juce::String (song.selected + 1) + " after a one-bar count-in (max "
                 + juce::String ((int) maxVoiceSeconds / 60) + " min)... press Stop when done.");
            return;
        }
        song.recordTrack = song.selected.load();
        song.startPos = -(juce::int64) std::llround (song.barSeconds() * currentRate); // one bar of count-in
        const int bars = patMode ? pats.now()->bars : (int) loopBars.getValue(); // a pattern always records in a loop over its length
        song.loopLen = patMode || loopToggle.getToggleState() ? std::llround (bars * song.barSeconds() * currentRate) : 0; // MIDI thread: loop takes are kept by the audio thread
        song.run = true;
        recording = true;
        log ("Recording track " + juce::String (song.selected + 1) + " after a one-bar count-in" + (song.loopLen > 0 ? ", looping " + juce::String (bars) + " bars" : juce::String())
             + "... press Stop when done.");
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
        if (! anyNote || rec < 0) { take.clear(); log ("Nothing recorded: the track keeps what it had."); songView.repaint(); return; }
        for (int ch = 1; ch <= 16; ++ch) // release a held sustain pedal too
            take.addEvent (juce::MidiMessage::controllerEvent (ch, 64, 0).withTimeStamp (end));
        take.updateMatchedPairs();
        setClip (rec, take); // Undo brings back what the track had before this take
        writeSong (songsFolder().getChildFile ("autosave.lmsong")); // a take is never lost, even if the app is closed unsaved
        take.clear();
        log ("Track " + juce::String (rec + 1) + " recorded (" + juce::String (end, 1) + " s). Play to hear the song.");
    }

    // Voice take: what the mic recorded, moved earlier by the round-trip latency, becomes the track's voice.
    void stopVoiceTake (int v)
    {
        // shortcut: latency = what the driver reports (buffer in + out + device latencies), not measured with a loopback cable
        juce::int64 shift = 0;
        if (auto* d = deviceManager.getCurrentAudioDevice())
            shift = 2 * d->getCurrentBufferSizeSamples() + d->getInputLatencyInSamples() + d->getOutputLatencyInSamples();
        const auto len = song.voiceEnd.load() - shift;
        if (len < (juce::int64) (0.2 * currentRate)) { song.voiceTake.setSize (1, 0); log ("Nothing recorded: the track keeps its voice."); return; }
        juce::AudioBuffer<float> voice (1, (int) len);
        voice.copyFrom (0, 0, song.voiceTake, 0, (int) shift, (int) len);
        song.voiceTake.setSize (1, 0); // free the minutes reserved for the take
        const auto backup = audioFolder (songsFolder()).getChildFile ("voice-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S") + ".wav");
        backup.getParentDirectory().createDirectory();
        const bool kept = writeWav (voice, currentRate, backup); // every take kept as a file: replacing a voice never loses one
        song.tracks[(size_t) v]->audio.add (voice, 0); // transport stopped: the audio thread doesn't read it; older takes stay (delete them by right-click)
        writeSong (songsFolder().getChildFile ("autosave.lmsong"));
        songView.repaint();
        if (view == 5) voiceView.load (true);
        log ("Track " + juce::String (v + 1) + ": voice recorded (" + juce::String (len / currentRate, 1) + " s, latency "
             + juce::String (shift * 1000.0 / currentRate, 1) + " ms compensated)" + (kept ? ", also saved as " + backup.getFileName() : juce::String (", WARNING: backup WAV not written")) + ".");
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
        if (notes.empty() || rec < 0) { log ("Nothing recorded: the track keeps what it had."); songView.repaint(); return; }
        Notes::fold (notes, (double) L / song.rate);
        auto all = Notes::read (song.tracks[(size_t) rec]->clip);
        all.insert (all.end(), notes.begin(), notes.end());
        setClip (rec, Notes::write (all, song.tracks[(size_t) rec]->clip)); // shortcut: pedal/CC/bend played in a loop take are not kept
        writeSong (songsFolder().getChildFile ("autosave.lmsong"));
        log ("Track " + juce::String (rec + 1) + ": " + juce::String ((int) notes.size()) + " notes from the loop added" + (song.loopCount >= Song::loopTakeMax ? " (take full: later notes dropped)" : "") + ".");
    }

    void startPlayback()
    {
        stopAll();
        song.loopLen = patMode ? std::llround (playLength() * currentRate) : 0; // a pattern loops (Song::render wraps)
        if (playLength() <= 0.0) { log ("Nothing to play yet: select a track and press Rec."); return; }
        cue = song.startPoint (cue, playLength()); // the song may have got shorter since
        song.recordTrack = -1;
        song.startPos = std::llround (juce::jmax (0.0, cue - 0.005) * currentRate); // 5 ms early: a note rounded to just before the bar line still plays
        song.run = true;
        playing = true;
    }

    double playLength() { return patMode ? pats.now()->bars * song.barSeconds() : song.length(); }

    void seek (double seconds) // moves the place Play starts from; while playing, goes on from there at once
    {
        if (recording) { log ("Stop recording first."); return; }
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
            log ("Track " + juce::String (track + 1) + ": " + f.getFileName() + " missing, unreadable or longer than " + juce::String ((int) maxVoiceSeconds / 60) + " min, left out.");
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
        if (wasPlaying && pos >= 0.0) { song.recordTrack = -1; song.startPos = std::llround (pos * currentRate); song.run = true; playing = true; }
        songView.repaint();
        if (view == 5) voiceView.load (false); // its notes come from the audio just changed
        return result;
    }

    void setAutotune (int track, const Autotune::Settings& s)
    {
        if (recording) { log ("Stop recording first."); return; }
        if (track >= song.count) return; // deleted while the menu was open
        auto& a = song.tracks[(size_t) track]->audio;
        juce::MouseCursor::showWaitCursor();
        auto tuned = a.tunedWith (s); // before stopping: the song goes on meanwhile
        juce::MouseCursor::hideWaitCursor();
        whileStopped ([&] { a.tune = s; a.tuned = std::move (tuned); return 0; });
        log ("Track " + juce::String (track + 1) + ": autotune " + Autotune::modeNames[s.mode] + (s.mode > 0 ? ", " + Autotune::keyName (s.key) : juce::String())
             + (s.mode > 0 && ! s.fixed.empty() ? ", " + juce::String ((int) s.fixed.size()) + " notes chosen by hand" : juce::String())
             + (a.empty() && s.mode > 0 ? ". Now press Rec voice: it is applied when you stop." : "."));
    }

    static constexpr double maxTrackAudioSeconds = 30 * 60.0; // shortcut: all files on one track together, in memory; raise if needed

    // A file dropped on the song: added to `track` from `seconds` (track == count: a new track). Returns its region or -1.
    int dropAudio (const juce::File& f, int track, double seconds)
    {
        if (recording) { log ("Stop recording first."); return -1; }
        if (track >= song.count)
        {
            if (song.count >= Song::maxTracks) { log ("All " + juce::String (Song::maxTracks) + " tracks are in use: drop it on a track."); return -1; }
            track = song.count;
        }
        auto& a = song.tracks[(size_t) track]->audio;
        if (a.count >= AudioClip::maxRegions) { log ("Track " + juce::String (track + 1) + " has " + juce::String (AudioClip::maxRegions) + " audio regions already: use another track."); return -1; }
        auto buf = loadAudio (f, track);
        if (buf.getNumSamples() == 0) return -1;
        if (a.buf.getNumSamples() + buf.getNumSamples() > maxTrackAudioSeconds * song.rate) { log ("Track " + juce::String (track + 1) + " is full (30 min of audio): use another track."); return -1; }
        const int k = whileStopped ([&]
        {
            if (track == song.count) ++song.count; // engines exist already: nothing is allocated for the audio thread
            return a.add (buf, std::llround (juce::jmax (0.0, seconds) * song.rate));
        });
        selectTrack (track);
        log ("Track " + juce::String (track + 1) + ": " + f.getFileName() + " at " + juce::String (seconds, 2) + " s (" + juce::String (buf.getNumSamples() / song.rate, 1)
             + " s long). Drag it to move, drag its edges to trim, right-click to split or duplicate, Ctrl+wheel to zoom.");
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
        log ("Track " + juce::String (i + 1) + " deleted (Undo history cleared).");
    }

    void clearTrack (int i)
    {
        if (recording) return;
        if (! pats.empty() && ! patMode) // the notes live in the patterns: clear them in the current one, after asking (no Undo here)
        {
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Clear track",
                                                "Clear the notes of track " + juce::String (i + 1) + " in pattern \"" + pats.now()->name + "\", and its audio?", "Clear", "Cancel", this,
                                                juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this), i] (int ok)
            {
                if (ok != 1 || safe == nullptr || safe->pats.now() == nullptr) return;
                safe->pats.now()->parts[(size_t) i].clear();
                safe->whileStopped ([&] { safe->song.tracks[(size_t) i]->audio.clear(); return 0; });
                safe->patternsChanged();
                safe->log ("Track " + juce::String (i + 1) + " cleared in " + safe->pats.now()->name + " (the audio files are still on disk).");
            }));
            return;
        }
        setClip (i, {}); // undoable
        whileStopped ([&] { song.tracks[(size_t) i]->audio.clear(); return 0; });
        song.tracks[(size_t) i]->name.clear(); // what it was called after is gone
        songView.selTrack = songView.selRegion = -1;
        log ("Track " + juce::String (i + 1) + " cleared (Undo brings back the notes; the audio files are still on disk).");
    }

    // Split / duplicate / delete / untrim a region (SongView::Edit). Returns the region to select afterwards (-1: none).
    int editRegion (int track, int region, int what, double seconds)
    {
        auto& a = song.tracks[(size_t) track]->audio;
        auto& r = a.regions[(size_t) region];
        const auto at = std::llround (seconds * song.rate);
        const juce::String name = "Track " + juce::String (track + 1) + ": ";
        if (what == SongView::untrim) // not structural: only the region's own atomics change
        {
            r.start = juce::jmax<juce::int64> (0, r.start.load() - (r.in.load() - r.lo));
            r.in = r.lo; r.out = r.hi;
            a.refreshFades();
            songView.repaint();
            return region;
        }
        if (what != SongView::deleteIt && a.count >= AudioClip::maxRegions) { log (name + "already " + juce::String (AudioClip::maxRegions) + " audio regions (the most a track holds)."); return region; }
        const int k = whileStopped ([&]
        {
            if (what == SongView::splitHere) return a.split (region, at);
            if (what == SongView::duplicateIt) return a.duplicate (region, r.end()); // right after it: ready to loop
            a.remove (region);
            return -1;
        });
        if (what == SongView::splitHere && k < 0) log (name + "split it inside the region, not at its edge.");
        if (what == SongView::deleteIt) log (name + "audio region deleted (its file is still on disk).");
        return what == SongView::splitHere && k < 0 ? region : k;
    }

    void chooseSaveSong()
    {
        stopAll();
        songsFolder().createDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Save the song", songFile != juce::File() ? songFile : songsFolder().getChildFile ("song.lmsong"), "*.lmsong");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() == juce::File()) return;
            const auto f = fc.getResult().withFileExtension ("lmsong");
            if (writeSong (f)) { songFile = f; log ("Song saved: " + f.getFullPathName()); }
            else log ("ERROR: could not save " + f.getFullPathName());
        });
    }

    void chooseOpenSong()
    {
        songsFolder().createDirectory();
        chooser = std::make_unique<juce::FileChooser> ("Open a song", songsFolder(), "*.lmsong");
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
                 ? "Default saved: New song now starts from these sounds, effects and tracks."
                 : "ERROR: could not save " + defaultSongFile().getFullPathName());
    }

    void chooseNewSong()
    {
        if (song.length() <= 0.0) { newSong(); return; }
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "New song",
                                            "Notes not saved with Save song are lost. Continue?", "New song", "Cancel", this,
                                            juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this)] (int ok)
                                            { if (ok == 1 && safe != nullptr) safe->newSong(); }));
    }

    void newSong()
    {
        SongFile::Loaded l;
        const bool mine = defaultSongFile().existsAsFile() && SongFile::parse (defaultSongFile().loadFileAsString(), l).isEmpty();
        if (! mine)
        {
            if (defaultSongFile().existsAsFile()) log ("default.lmsong is not valid: using the built-in default.");
            l = SongFile::Loaded();
            SongFile::parse (R"({"format":"LocalMIDIStudio.song","version":1,"tracks":[{},{}]})", l);
        }
        applySong (l);
        for (auto& t : song.tracks) t->clip.clear(); // a hand-edited default may contain notes
        if (! mine) loadDefaultKit();
        songFile = juce::File(); // Save song asks for a new name
        songView.repaint();
        log (mine ? "New song from your default." : "New song from the built-in default (use Set default to choose your own).");
    }

    void openSong (const juce::File& f)
    {
        SongFile::Loaded l;
        if (const auto err = SongFile::parse (f.loadFileAsString(), l); err.isNotEmpty()) { log ("Song not opened (" + err + "): the current song is unchanged."); return; }
        applySong (l, f.getParentDirectory());
        songFile = f;
        log ("Song opened: " + f.getFullPathName() + " (" + juce::String ((int) l.tracks.size()) + " tracks)");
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
                {
                    t.audio.append (pool);
                    const int len = pool.getNumSamples();
                    auto smp = [&] (double sec) { return sec < 0.0 ? len : (int) juce::jmin<juce::int64> (len, std::llround (sec * song.rate)); }; // -1: the end
                    for (const auto& r : src->regions) t.audio.addRegion (std::llround (r[0] * song.rate), smp (r[1]), smp (r[2]), smp (r[3]), smp (r[4]));
                }
            // the saved path, else the same instrument (folder + file name) wherever the library is now, else the synth
            juce::File inst (src != nullptr && juce::File::isAbsolutePath (src->instrument) ? src->instrument : juce::String());
            if (src != nullptr && src->instrument.isNotEmpty() && ! inst.existsAsFile())
                for (auto& g : installedFiles)
                    if (g.getFileName() == inst.getFileName() && g.getParentDirectory().getFileName() == inst.getParentDirectory().getFileName()) inst = g;
            if (inst.existsAsFile()) loadInstrumentFile (inst, i);
            else
            {
                if (src != nullptr && src->instrument.isNotEmpty()) log ("Track " + juce::String (i + 1) + ": instrument not found (" + src->instrument + "), using the synth.");
                t.engine.setInstrument (nullptr);
                instrumentFiles[(size_t) i] = juce::File();
            }
        }
        bpmSlider.setValue (l.bpm, juce::dontSendNotification);
        clickToggle.setToggleState (l.metronome, juce::dontSendNotification);
        masterVolume.setValue (l.master); // sends it to the song
        drumVolume.setValue (drums().params.gain.load(), juce::dontSendNotification);
        selectTrack (juce::jmin (l.selected, song.count - 1));
        patternsChanged(); // the clips from the playlist (a hand-edited file may disagree)
        showView (view);   // and PAT if the notes are open
    }

    void exportWav()
    {
        if (patMode) showView (0); // the whole song, not the pattern being edited
        stopAll();
        if (song.length() <= 0.0) { log ("Nothing to export: record a track first."); return; }
        // shortcut: renders on the GUI thread (a few seconds for long songs with big sample sets); move to a thread if needed
        const auto audio = song.mixdown (48000.0);
        takesFolder().createDirectory();
        const auto wavFile = takesFolder().getChildFile ("song-" + juce::Time::getCurrentTime().formatted ("%Y%m%d-%H%M%S") + ".wav");
        log (writeWav (audio, 48000.0, wavFile) ? "Exported the song to " + wavFile.getFullPathName() + " (48 kHz, 24-bit, metronome not included)"
                                                 : "ERROR: could not write " + wavFile.getFullPathName());
    }

    // ---- Open a .mid made elsewhere (e.g. tools/genres.py): channel 10 -> Drums, each other file track -> its own track ----
    void chooseMidiFile()
    {
        chooser = std::make_unique<juce::FileChooser> ("Open a MIDI file", takesFolder(), "*.mid;*.midi");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            const auto file = fc.getResult();
            if (file == juce::File()) return;
            if (song.length() <= 0.0) { openMidiFile (file); return; }
            // recorded tracks live only in memory: ask before replacing them
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Open MIDI file",
                                                "This replaces the notes of every track. Continue?", "Open", "Cancel", this,
                                                juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this), file] (int ok)
                                                { if (ok == 1 && safe != nullptr) safe->openMidiFile (file); }));
        });
    }

    void openMidiFile (const juce::File& file)
    {
        MidiParts mp;
        juce::FileInputStream in (file);
        if (! in.openedOk() || ! readMidiParts (in, mp)) { log ("ERROR: not a MIDI file: " + file.getFullPathName()); return; }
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
            log ("Track " + juce::String (i + 1) + " <- " + (p.name.isEmpty() ? juce::String ("file track") : p.name));
            last = juce::jmax (last, i++);
        }
        song.count = last + 1;
        bpmSlider.setValue (std::round (mp.bpm)); // sends the change to the song (metronome, count-in)
        selectTrack (0);
        songView.repaint();
        log ("Opened " + file.getFileName() + (mp.drums.getNumEvents() > 0 ? " (channel 10 -> Drums)" : "")
             + (dropped > 0 ? ", " + juce::String (dropped) + " file track(s) left out: only " + juce::String (Song::maxTracks) + " tracks" : juce::String())
             + ". Pick a sound for each track, then Play.");
    }

    static juce::File takesFolder()
    {
        return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory).getChildFile ("LocalMIDIStudio");
    }

    // The controller's 16 pads: the kit sound each plays, lit when hit, click to play, right-click to choose the sound.
    // "Learn pads" ties each cell to a real pad (its channel + note: hit them in the order shown; pad 1 is bottom-left).
    // Learnt pads always play the drum track, whatever track is selected. Saved in pads.json.
    struct DrumPads : juce::Component
    {
        DrumPads()
        {
            const int gm[] { 36, 38, 42, 46, 37, 40, 44, 39, 41, 43, 45, 47, 49, 51, 57, 53 }; // kick, snare, hi-hats, toms, cymbals
            for (int i = 0; i < 16; ++i) { channels[(size_t) i] = 10; notes[(size_t) i] = 36 + i; sounds[(size_t) i] = gm[i]; } // until learnt
        }

        int cols() const { return wide ? 8 : 4; }
        juce::Rectangle<float> cell (int i) const
        {
            const int c = cols(), rows = 16 / c;
            const float w = (float) getWidth() / (float) c, h = juce::jmin ((float) getHeight() / (float) rows, w * 1.3f); // a bit taller than wide fills the column
            return { (float) (i % c) * w, (float) (rows - 1 - i / c) * h, w, h };
        }

        void paint (juce::Graphics& g) override
        {
            for (int i = 0; i < 16; ++i)
            {
                const auto r = cell (i).reduced (3.0f);
                const auto base = juce::Colour (0xff2a3138).interpolatedWith (juce::Colour (0xffe8892b), glow[(size_t) i]);
                g.setColour (base);
                g.fillRoundedRectangle (r, 6.0f);
                if (learning == i) { g.setColour (juce::Colour (0xff3fa7d6)); g.drawRoundedRectangle (r, 6.0f, 3.0f); }
                g.setColour (juce::Colours::white);
                g.setFont (juce::Font (14.0f, juce::Font::bold));
                g.drawFittedText (nameOf ? nameOf (sounds[(size_t) i]) : juce::String(), r.reduced (4.0f).toNearestInt().withTrimmedBottom (14),
                                  juce::Justification::centred, 2);
                g.setColour (juce::Colours::lightgrey);
                g.setFont (juce::Font (11.0f));
                g.drawText ("pad " + juce::String (i + 1) + "  ch " + juce::String (channels[(size_t) i]) + " n " + juce::String (notes[(size_t) i]),
                            r.withTrimmedTop (r.getHeight() - 16), juce::Justification::centred);
            }
        }

        int cellAt (juce::Point<float> p) const { for (int i = 0; i < 16; ++i) if (cell (i).contains (p)) return i; return -1; }
        void mouseDown (const juce::MouseEvent& e) override
        {
            const int i = cellAt (e.position);
            if (i < 0) return;
            if (e.mods.isPopupMenu()) { if (onAssign) onAssign (i); return; }
            held = i;
            if (play) play (channels[(size_t) i], notes[(size_t) i], true);
        }
        void mouseUp (const juce::MouseEvent&) override { if (held >= 0 && play) play (channels[(size_t) held], notes[(size_t) held], false); held = -1; }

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
        bool wide = false;
        int learning = -1, held = -1;
        std::function<juce::String (int)> nameOf;
        std::function<void (int, int, bool)> play;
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
            g.setColour (juce::Colour (0xff1b1f24));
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
            g.setColour (juce::Colour (0xfff0a030));
            g.strokePath (wave, juce::PathStrokeType (1.5f));

            const float a = p.attack, d = p.decay, s = p.sustain, rel = p.release, hold = 0.3f * (a + d + rel) + 0.05f;
            const float k = er.getWidth() / (a + d + hold + rel);
            auto at = [&] (float time, float level) { return juce::Point<float> (er.getX() + time * k, er.getBottom() - level * er.getHeight() * 0.9f); };
            juce::Path env;
            env.startNewSubPath (at (0, 0));
            env.lineTo (at (a, 1)); env.lineTo (at (a + d, s)); env.lineTo (at (a + d + hold, s)); env.lineTo (at (a + d + hold + rel, 0));
            g.setColour (juce::Colour (0xff5ec27a));
            g.strokePath (env, juce::PathStrokeType (1.5f));
        }

        std::function<SynthParams&()> params;
        std::vector<double> shown;
    };

    // Step sequencer: a row per pad (its sound), 16 sixteenth notes of one bar; click a square to turn it on or off.
    struct StepGrid : juce::Component
    {
        static constexpr int label = 78;
        juce::Rectangle<float> cell (int r, int s) const
        {
            const float w = (float) (getWidth() - label) / Steps::steps, h = (float) getHeight() / Steps::rows;
            return { (float) label + (float) s * w, (float) r * h, w, h };
        }

        void paint (juce::Graphics& g) override
        {
            g.setFont (juce::Font (12.0f));
            for (int r = 0; r < Steps::rows; ++r)
            {
                g.setColour (juce::Colours::lightgrey);
                g.drawFittedText (nameOf ? nameOf (r) : juce::String(), juce::Rectangle<float> (0, cell (r, 0).getY(), (float) label - 4, cell (r, 0).getHeight()).toNearestInt(),
                                  juce::Justification::centredLeft, 1, 0.8f);
                for (int s = 0; s < Steps::steps; ++s)
                {
                    const auto c = pattern[(size_t) r][(size_t) s] ? juce::Colour (0xffe8892b)
                                 : juce::Colour ((s / 4) % 2 == 0 ? 0xff2a3138 : 0xff343d46); // beats in alternating shades
                    g.setColour (s == playStep ? c.brighter (0.5f) : c);
                    g.fillRoundedRectangle (cell (r, s).reduced (1.5f), 3.0f);
                }
            }
        }

        void mouseDown (const juce::MouseEvent& e) override
        {
            for (int r = 0; r < Steps::rows; ++r)
                for (int s = 0; s < Steps::steps; ++s)
                    if (cell (r, s).contains (e.position))
                    {
                        pattern[(size_t) r][(size_t) s] = ! pattern[(size_t) r][(size_t) s];
                        repaint();
                        if (onChange) onChange();
                        return;
                    }
        }

        Steps::Pattern pattern {};
        int playStep = -1;
        std::function<juce::String (int)> nameOf;
        std::function<void()> onChange;
    };

    // The grid or its bars changed: the drum clip becomes the pattern repeated over the bars.
    void writeSteps()
    {
        auto& clip = song.tracks[(size_t) drumTrack]->clip;
        if (recording) { log ("Stop recording before editing the steps."); refreshSteps(); return; }
        if (! pats.empty() && ! patMode) { log ("In a song with patterns the steps edit the current pattern: open the Notes tab."); refreshSteps(); return; }
        if (clip.getNumEvents() > 0 && ! Steps::same (clip, stepsWritten)) // recorded or opened drums: never replaced silently
        {
            juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Step sequencer",
                                                "The drum track has notes that were recorded or opened. Replace them with this pattern?", "Replace", "Cancel", this,
                                                juce::ModalCallbackFunction::create ([safe = SafePointer<MainComponent> (this)] (int ok)
            {
                if (safe == nullptr) return;
                if (ok != 1) { safe->refreshSteps(); return; }
                safe->stepsWritten = safe->song.tracks[(size_t) drumTrack]->clip; // the grid owns the clip now
                safe->writeSteps();
            }));
            return;
        }
        stepsWritten = Steps::render (steps.pattern, pads.sounds, song.barSeconds(), (int) stepBars.getValue());
        setClip (drumTrack, stepsWritten);
        stepsWritten = clip; // as kept: in a pattern, cut to its length
    }

    void refreshSteps() // the grid shows the drum clip's first bar (a recorded take: rounded to the steps)
    {
        const auto& clip = song.tracks[(size_t) drumTrack]->clip;
        steps.pattern = Steps::read (clip, pads.sounds, song.barSeconds());
        if (clip.getNumEvents() > 0) stepBars.setValue (juce::jlimit (1.0, 64.0, std::ceil (clip.getEndTime() / song.barSeconds())), juce::dontSendNotification);
        steps.repaint();
    }

    bool stepsOwnClip() { const auto& c = song.tracks[(size_t) drumTrack]->clip; return c.getNumEvents() > 0 && Steps::same (c, stepsWritten); }

    static juce::File padsFile() { return settingsFile().getSiblingFile ("pads.json"); }

    void rebuildRouter() // pads' (channel, note) -> their kit sound, read by the audio thread
    {
        router.clear();
        for (int i = 0; i < 16; ++i) router.set (pads.channels[(size_t) i], pads.notes[(size_t) i], pads.sounds[(size_t) i]);
        pads.repaint();
        if (stepsOwnClip()) writeSteps(); else refreshSteps(); // a pad's new sound: its row keeps its steps
    }

    void savePads()
    {
        rebuildRouter();
        auto list = [] (const std::array<int, 16>& a) { juce::Array<juce::var> l; for (int n : a) l.add (n); return l; };
        auto* o = new juce::DynamicObject();
        o->setProperty ("layout", pads.wide ? "2x8" : "4x4");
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
        pads.wide = v["layout"].toString() == "2x8";
        padLayout.setSelectedItemIndex (pads.wide ? 1 : 0, juce::dontSendNotification);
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
        menu.addSectionHeader ("Pad " + juce::String (pad + 1) + " plays:");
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
        kitBox.clear (juce::dontSendNotification);
        keysBox.clear (juce::dontSendNotification);
        keysBox.addItem ("Synth (knobs + presets)", 1);
        for (int i = 0; i < installedFiles.size(); ++i)
        {
            const auto name = installedFiles[i].getParentDirectory().getFileName() + " / " + installedFiles[i].getFileNameWithoutExtension();
            kitBox.addItem (name, 100 + i);
            keysBox.addItem (name, 100 + i);
        }
        kitBox.setTextWhenNothingSelected (installedFiles.isEmpty() ? "no kit installed (Library...)" : "choose a drum kit");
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
        g.setColour (juce::Colour (0xfff0a030));
        g.fillPath (p);
        g.drawVerticalLine ((int) x, (float) rulerH, (float) height);
    }

    static constexpr const char* audioTypes = "wav;mp3;flac;ogg;aif;aiff"; // what readAudioFile opens

    static juce::Colour trackColour (int i)
    {
        static const juce::uint32 palette[] { 0xfff0a030, 0xffe8687a, 0xff5ec27a, 0xff3fa7d6, 0xffb07ee8, 0xffe8c547, 0xff4fc9b0, 0xffd67ad0 };
        return juce::Colour (palette[i % 8]);
    }

    // Tracks as rows: name + instrument, M(ute) / S(olo), their notes over time, the playhead. Click a row to select it:
    // the keys, knobs, presets and Rec then work on that track.
    // Tracks over time. Ctrl+wheel zooms around the mouse, wheel scrolls in time, double-click empty space fits the song.
    // Click the ruler: play from the nearest line there (bars, or beats once zoomed in enough to show them).
    // An audio file dropped on a track (or below the last one, for a new track) is added there as a region: drag it to
    // move it (Shift: snap to 1/16), drag its edges to trim it, right-click it to split, duplicate, delete or untrim.
    struct SongView : juce::Component, juce::FileDragAndDropTarget
    {
        SongView (Song& s, const juce::MidiMessageSequence& t, juce::CriticalSection& l) : song (s), take (t), takeLock (l) {}

        static constexpr int header = 170, rulerH = 20;
        enum Edit { splitHere = 1, duplicateIt, deleteIt, untrim };

        double fitLen() const { return juce::jmax (8.0, song.length() + 1.0, playhead + 1.0); }
        double visible() const { return viewSecs > 0.0 ? viewSecs : drag.track >= 0 ? drag.len : fitLen(); } // fit is frozen while dragging
        float contentW() const { return juce::jmax (1.0f, (float) getWidth() - header); }
        float xOf (double t) const { return (float) header + (float) ((t - viewStart) / visible()) * contentW(); }
        double timeAt (float x) const { return viewStart + (x - (float) header) / contentW() * visible(); }
        bool beatsShown() const { return (double) contentW() / visible() * song.beatSeconds() > 18.0; }
        bool inRuler (juce::Point<float> p) const { return p.x >= (float) header && p.y < (float) rulerH; }
        float rowH() const { return (float) (getHeight() - rulerH) / (float) juce::jmax (1, song.count.load()); }
        float rowY (int i) const { return (float) rulerH + i * rowH(); }
        int rowAt (float y) const { return (int) std::floor ((y - (float) rulerH) / rowH()); }
        juce::Rectangle<float> muteBox (int i) const { return { (float) header - 54, rowY (i) + 4, 22, juce::jmin (22.0f, rowH() - 8) }; }
        juce::Rectangle<float> soloBox (int i) const { return muteBox (i).translated (26, 0); }
        juce::Rectangle<float> regionRect (int i, int k) const
        {
            const auto& r = song.tracks[(size_t) i]->audio.regions[(size_t) k];
            const float x0 = xOf ((double) r.start.load() / song.rate);
            return { x0, rowY (i) + 2, juce::jmax (4.0f, xOf ((double) r.end() / song.rate) - x0), rowH() - 4 };
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1d2126));
            const int n = song.count;
            { // bars (and beats when there is room), numbered in the ruler
                const double bar = song.barSeconds(), beat = song.beatSeconds();
                const bool beats = beatsShown();
                const int every = juce::jmax (1, (int) std::ceil (40.0 / ((double) contentW() / visible() * bar))); // a number at least every 40 px
                for (int b = juce::jmax (0, (int) std::floor (viewStart / bar)); b * bar < viewStart + visible(); ++b)
                    for (int q = 0; q < (beats ? 4 : 1); ++q)
                    {
                        const float x = xOf (b * bar + q * beat);
                        if (x < (float) header) continue;
                        g.setColour (juce::Colour (q == 0 ? 0xff3e4750 : 0xff2a3037));
                        g.drawVerticalLine ((int) x, (float) rulerH, (float) getHeight());
                        if (q == 0 && b % every == 0)
                        {
                            g.setColour (juce::Colours::grey);
                            g.setFont (juce::Font (10.0f));
                            g.drawText (juce::String (b + 1), (int) x + 2, 0, 40, rulerH, juce::Justification::centredLeft);
                        }
                    }
            }
            for (int i = 0; i < n; ++i)
            {
                const auto row = juce::Rectangle<float> (0, rowY (i), (float) getWidth(), rowH());
                auto& t = *song.tracks[(size_t) i];
                const auto colour = trackColour (i);
                if (i == song.selected) { g.setColour (colour.withAlpha (0.14f)); g.fillRect (row); }
                g.setColour (juce::Colour (0xff3a434b));
                g.drawHorizontalLine ((int) row.getBottom() - 1, 0, (float) getWidth());
                {
                    juce::Graphics::ScopedSaveState clip (g);
                    g.reduceClipRegion (row.withTrimmedLeft ((float) header).toNearestInt());
                    for (int k = 0; k < t.audio.count; ++k) // audio regions and their waveforms (the part heard)
                    {
                        const auto r = regionRect (i, k);
                        if (r.getRight() < (float) header || r.getX() > (float) getWidth()) continue;
                        const auto& reg = t.audio.regions[(size_t) k];
                        g.setColour (colour.withAlpha (0.22f));
                        g.fillRoundedRectangle (r, 3.0f);
                        g.setColour (colour.withAlpha (0.8f));
                        const double perPx = (double) (reg.out.load() - reg.in.load()) / juce::jmax (1.0f, r.getWidth()) / AudioClip::peakBlock;
                        for (int px = juce::jmax (0, (int) ((float) header - r.getX())); px < (int) r.getWidth() && r.getX() + px < (float) getWidth(); ++px)
                        {
                            const auto b0 = (size_t) (reg.in.load() / AudioClip::peakBlock + px * perPx), b1 = juce::jmin (t.audio.peaks.size(), b0 + (size_t) juce::jmax (1.0, perPx));
                            float pk = 0;
                            for (auto b = b0; b < b1; ++b) pk = juce::jmax (pk, t.audio.peaks[b]);
                            const float h = juce::jmin (1.0f, pk) * (r.getHeight() - 4) * 0.5f;
                            g.drawVerticalLine ((int) r.getX() + px, r.getCentreY() - h, r.getCentreY() + h + 1);
                        }
                        const bool sel = i == selTrack && k == selRegion;
                        g.setColour (sel ? juce::Colours::white : colour.withAlpha (0.8f));
                        g.drawRoundedRectangle (r, 3.0f, sel ? 2.0f : 1.0f);
                    }
                    // notes: this track's clip, or the take being recorded on it
                    const bool rec = song.recordTrack == i;
                    const juce::ScopedLock sl (takeLock);
                    const auto& seq = rec ? take : t.clip;
                    int lo = 127, hi = 0;
                    for (auto* e : seq) if (e->message.isNoteOn()) { lo = juce::jmin (lo, e->message.getNoteNumber()); hi = juce::jmax (hi, e->message.getNoteNumber()); }
                    const float nh = (row.getHeight() - 6) / (float) juce::jmax (1, hi - lo + 1);
                    for (int k = 0; lo <= hi && k < seq.getNumEvents(); ++k)
                    {
                        const auto& m = seq.getEventPointer (k)->message;
                        if (! m.isNoteOn()) continue;
                        const int off = seq.getIndexOfMatchingKeyUp (k);
                        const double end = off >= 0 ? seq.getEventTime (off) : juce::jmax (m.getTimeStamp(), playhead);
                        g.setColour ((rec ? juce::Colour (0xffd6453f) : colour).withAlpha (0.4f + 0.6f * m.getFloatVelocity()));
                        g.fillRect (juce::Rectangle<float> (xOf (m.getTimeStamp()), row.getY() + 3 + (float) (hi - m.getNoteNumber()) * nh,
                                                            juce::jmax (2.0f, xOf (end) - xOf (m.getTimeStamp())), juce::jmax (1.5f, nh - 1)));
                    }
                }
                g.setColour (juce::Colour (0xff1d2126)); // the header on top of whatever is scrolled under it
                g.fillRect (row.withWidth ((float) header).withTrimmedBottom (1));
                if (i == song.selected) { g.setColour (colour.withAlpha (0.14f)); g.fillRect (row.withWidth ((float) header).withTrimmedBottom (1)); }
                g.setColour (colour);
                g.fillRect (row.withWidth (5.0f).reduced (0, 2)); // track colour stripe
                g.setColour (juce::Colours::white);
                g.setFont (juce::Font (13.0f, juce::Font::bold));
                g.drawText (trackName (i), row.withWidth ((float) header - 60).withTrimmedLeft (12), juce::Justification::centredLeft, true);
                for (auto [box, on, label] : { std::tuple { muteBox (i), t.mute.load(), "M" }, std::tuple { soloBox (i), t.solo.load(), "S" } })
                {
                    g.setColour (on ? juce::Colour (0xffe8892b) : juce::Colour (0xff3a434b));
                    g.fillRoundedRectangle (box, 3.0f);
                    g.setColour (juce::Colours::white);
                    g.drawText (label, box, juce::Justification::centred);
                }
            }
            if (xOf (cue) >= (float) header) paintCue (g, xOf (cue), rulerH, getHeight());
            if (playhead > 0.0 && xOf (playhead) >= (float) header) { g.setColour (juce::Colours::white); g.drawVerticalLine ((int) xOf (playhead), 0, (float) getHeight()); }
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

        void mouseMove (const juce::MouseEvent& e) override
        {
            const auto g = grabAt (rowAt (e.position.y), e.position).second;
            setMouseCursor (inRuler (e.position) ? juce::MouseCursor::PointingHandCursor : g == Grab::move ? juce::MouseCursor::DraggingHandCursor : g == Grab::none ? juce::MouseCursor::NormalCursor : juce::MouseCursor::LeftRightResizeCursor);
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
            else { viewSecs = secs; viewStart = juce::jmax (0.0, viewStart - delta * secs * 0.25); }
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (e.position.x >= (float) header && ! inRuler (e.position) && grabAt (rowAt (e.position.y), e.position).first < 0) { viewSecs = 0.0; viewStart = 0.0; repaint(); }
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
            if (i < 0 || i >= song.count) return;
            auto& t = *song.tracks[(size_t) i];
            if (muteBox (i).contains (e.position)) t.mute = ! t.mute;
            else if (soloBox (i).contains (e.position)) t.solo = ! t.solo;
            else if (song.recordTrack < 0 && song.voiceTrack < 0) // not while recording: the take belongs to one track
            {
                if (onSelect) onSelect (i);
                if (e.position.x < (float) header && e.mods.isPopupMenu()) { if (onTrackMenu) onTrackMenu (i); return; }
                const auto [k, g] = grabAt (i, e.position);
                selTrack = i; selRegion = k;
                if (k >= 0 && e.mods.isPopupMenu())
                {
                    const auto& r = t.audio.regions[(size_t) k];
                    const double at = timeAt (e.position.x);
                    juce::PopupMenu m;
                    m.addItem (splitHere, "Split here");
                    m.addItem (duplicateIt, "Duplicate (Ctrl+D)");
                    m.addItem (deleteIt, "Delete (Del)");
                    m.addItem (untrim, "Untrim (whole file)", r.in.load() > r.lo || r.out.load() < r.hi);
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
        std::function<juce::String (int)> trackName;
        std::function<void (int)> onSelect;
        std::function<void (double)> onSeek; // seconds
        std::function<int (const juce::File&, int, double)> onDropAudio; // file, track (count = a new one), seconds -> new region or -1
        std::function<int (int, int, int, double)> onRegionEdit;         // track, region, Edit, seconds -> region to select (-1 none)
        std::function<void (int)> onTrackMenu;                            // right-click on a track's name
        double playhead = -1.0, cue = 0.0, viewStart = 0.0, viewSecs = 0.0; // viewSecs 0: the whole song fits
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
            g.fillAll (juce::Colour (0xff1d2126));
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
                    g.setFont (juce::Font (10.0f));
                    g.drawText (juce::String (b + 1), (int) x + 2, 0, 40, rulerH, juce::Justification::centredLeft);
                }
            }
            for (int l = 0; l < Patterns::lanes; ++l)
            {
                const float y = (float) rulerH + (float) l * laneH();
                g.setColour (juce::Colour (0xff3a434b));
                g.drawHorizontalLine ((int) (y + laneH()) - 1, 0, (float) getWidth());
                g.setColour (juce::Colours::grey);
                g.setFont (juce::Font (11.0f));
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
                    g.setFont (juce::Font (12.0f, juce::Font::bold));
                    g.drawText (set.patterns[(size_t) b.pattern].name, r.reduced (5, 0), juce::Justification::centredLeft, true);
                }
            }
            if (set.empty())
            {
                g.setColour (juce::Colours::grey);
                g.setFont (juce::Font (14.0f));
                g.drawText ("No patterns yet: Pattern... > New pattern (your notes so far become Pattern 1)", getLocalBounds().withTrimmedLeft (header), juce::Justification::centred);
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
                m.addItem (editIt, "Edit (double-click)");
                m.addItem (duplicateIt, "Duplicate after it (Ctrl+D)");
                m.addItem (deleteIt, "Delete (Del)");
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

        static constexpr int headerH = 30, footH = 20, playW = 38, nameW = 176, addW = 76; // nameW: with the Play button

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
            missing = absent.isEmpty() ? juce::String() : "Not heard in this song: " + absent.joinIntoString (", ");
            refresh();
            info.setText (message, juce::dontSendNotification);
        }

        void refresh()
        {
            chooseButton.setButtonText (busy ? "Cancel" : "Choose a song...");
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
            chooseButton.setBounds (top.removeFromLeft (120)); top.removeFromLeft (6);
            if (earlierButton.isVisible()) { earlierButton.setBounds (top.removeFromLeft (110)); top.removeFromLeft (6); }
            if (openButton.isVisible())
            {
                openButton.setBounds (top.removeFromLeft (150)); top.removeFromLeft (6);
                filesButton.setBounds (top.removeFromLeft (90)); top.removeFromLeft (6);
            }
            if (bar.isVisible()) { bar.setBounds (top.removeFromLeft (200)); top.removeFromLeft (6); }
            info.setBounds (top);
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1d2126));
            if (dragOver) { g.setColour (juce::Colour (0xff3fa7d6)); g.drawRect (getLocalBounds(), 2); }
            g.setFont (juce::Font (13.0f));
            if (elements.empty())
            {
                g.setColour (juce::Colours::grey);
                g.drawFittedText (busy ? "You can keep using the other tabs meanwhile."
                                       : "Drop a song here (WAV, MP3, FLAC, Ogg, AIFF; up to 10 minutes).\n\n"
                                         "You get back each element by itself: bass, guitar, piano, voice, the rest,\n"
                                         "and the drums piece by piece: kick, snare, toms, hi-hat, ride, crash.",
                                  getLocalBounds().withTrimmedTop (headerH), juce::Justification::centred, 6);
                return;
            }
            for (int i = 0; i < (int) elements.size(); ++i)
            {
                const auto& e = elements[(size_t) i];
                const auto colour = trackColour (i); // as its track has in the song opened from here
                auto r = row (i).withTrimmedBottom (1);
                g.setColour (juce::Colour (0xff3a434b));
                g.fillRect (r.withTop (r.getBottom()).withHeight (1));
                g.setColour (colour);
                g.fillRect (r.withWidth (5).reduced (0, 2));
                auto text = r.removeFromLeft ((float) nameW).withTrimmedLeft ((float) playW + 8).withTrimmedRight (10);
                g.setColour (juce::Colours::white);
                g.setFont (juce::Font (13.0f, juce::Font::bold));
                g.drawText (e.name, text, juce::Justification::centredLeft, true);
                g.setColour (juce::Colours::grey);
                g.setFont (juce::Font (11.0f));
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
                g.setColour (on ? juce::Colour (0xff2f7d4a) : juce::Colour (0xff3a434b));
                g.fillRoundedRectangle (button, 3.0f);
                const auto icon = button.withSizeKeepingCentre (10, 10);
                juce::Path shape;
                if (on) shape.addRectangle (icon); else shape.addTriangle (icon.getTopLeft(), icon.getBottomLeft(), { icon.getRight(), icon.getCentreY() });
                g.setColour (juce::Colours::white);
                g.fillPath (shape);
                g.setColour (juce::Colour (0xff3a434b));
                g.fillRoundedRectangle (addBox (i), 3.0f);
                g.setColour (juce::Colours::white);
                g.drawText ("+ Song", addBox (i), juce::Justification::centred);
            }
            g.setColour (juce::Colours::grey);
            g.setFont (juce::Font (11.0f));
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
        juce::TextButton chooseButton, earlierButton { "Already split..." }, openButton { "Open as a new song" }, filesButton { "Show files" };
        juce::ProgressBar bar { part };
        juce::Label info;
    };

    void chooseSplit()
    {
        chooser = std::make_unique<juce::FileChooser> ("Split a song", juce::File::getSpecialLocation (juce::File::userMusicDirectory), "*." + juce::String (audioTypes).replace (";", ";*."));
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
        if (done.isEmpty()) m.addItem ("No song split yet", false, false, nullptr);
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
        const auto text = all.empty() ? "ERROR: " + folder.getFileName() + " can't be read." : folder.getFileName();
        if (all.empty()) log (text);
        splitView.finish (folder, std::move (all), text);
    }

    void startSplit (const juce::File& f)
    {
        if (Separate::installed()) { runSplit (f); return; }
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Split a song",
                                            "The first time, the app has to download what recognises the elements, about 4 GB: programs from pypi.org and pytorch.org, "
                                            "and two models from github.com/nomadkaraoke/python-audio-separator (their authors state no licence: for your own use).\n\n"
                                            "They go in " + Separate::folder().getFullPathName() + "\n\nAfter that it works without internet, and your songs never leave this PC.",
                                            "Download and split", "Cancel", this,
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
        log ("Splitting " + f.getFullPathName() + " into its elements...");
        juce::Thread::launch ([safe = SafePointer<MainComponent> (this), job = splitJob, f, out]
        {
            const auto err = Separate::split (*job, f, out, [safe] (double part, const juce::String& what)
            {
                juce::MessageManager::callAsync ([safe, part, what] { if (safe != nullptr && safe->splitView.busy) safe->splitView.progress (part, what); });
            });
            juce::MessageManager::callAsync ([safe, err, f, out]
            {
                if (safe == nullptr) return;
                const auto text = err.isNotEmpty() ? (err == "cancelled" ? "Cancelled." : "ERROR: " + f.getFileName() + " not split: " + err) : f.getFileName() + " split: " + out.getFullPathName();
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
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Open as a new song", "What you have not saved with Save song is lost. Continue?", "Open", "Cancel", this,
                                            juce::ModalCallbackFunction::create (open));
    }

    void playElement (const Separate::Element& e, double from) // by itself, in place of the song; below 0: stop
    {
        if (recording) { log ("Stop recording first."); return; }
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
        if (preview.buf.getNumSamples() == 0) { previewFile = juce::File(); log (e.file.getFullPathName() + " can't be read."); return; }
        preview.play (std::llround (from * preview.buf.getNumSamples()));
    }

    void addElement (const Separate::Element& e) // to the current song, on a track of its own
    {
        const int track = song.count;
        if (dropAudio (e.file, track, 0.0) < 0) return;
        song.tracks[(size_t) track]->name = e.name;
        showInstrumentName();
        log (e.name + " added to the song as track " + juce::String (track + 1) + ".");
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
            g.fillAll (juce::Colour (0xff1d2126));
            g.saveState();
            g.reduceClipRegion (0, 0, getWidth(), laneTop());
            for (int n = topNote, y = 0; n >= 0 && y < laneTop(); --n, y += rowH)
            {
                const bool black = juce::MidiMessage::isMidiNoteBlack (n);
                g.setColour (black ? juce::Colour (0xff181b1f) : juce::Colour (0xff23282e));
                g.fillRect (keysW, y, getWidth() - keysW, rowH);
                g.setColour (black ? juce::Colour (0xff30363d) : juce::Colour (0xffc8cdd2));
                g.fillRect (0, y, keysW - 2, rowH - 1);
                if (nameOf || n % 12 == 0)
                {
                    g.setColour (black ? juce::Colours::white : juce::Colours::black);
                    g.setFont (juce::Font (10.0f));
                    g.drawText (nameOf ? nameOf (n) : juce::MidiMessage::getMidiNoteName (n, true, true, 3), 2, y, keysW - 6, rowH, juce::Justification::centredLeft, true);
                }
            }
            const int first = (int) std::floor (viewStart / grid);
            for (int s = juce::jmax (0, first); x (s * grid) < (float) getWidth(); ++s) // steps, beats, bars
            {
                g.setColour (juce::Colour (s % perBar == 0 ? 0xff6a7580 : (s * 4) % perBar == 0 ? 0xff3e4750 : 0xff2b3138));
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

            g.setColour (juce::Colour (0xff15181c)); // velocity lane: one bar per note, as tall as its velocity
            g.fillRect (keysW, laneTop(), getWidth() - keysW, laneH);
            g.setColour (juce::Colours::grey);
            g.setFont (juce::Font (10.0f));
            g.drawText ("Velocity", 2, laneTop(), keysW - 4, laneH, juce::Justification::centredLeft, true);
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
        juce::Colour colour { 0xfff0a030 };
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
        static juce::String noteName (int n) { return juce::MidiMessage::getMidiNoteName (n, true, true, 3); } // as in the piano roll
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
                        return "Sung: " + noteName (n) + (cents < 0 ? " " : " +") + juce::String (cents) + " cents   ->   " + noteName (b.note) + (b.fixed ? " (yours)" : "");
                    }
            }
            return {};
        }

        void paint (juce::Graphics& g) override
        {
            g.fillAll (juce::Colour (0xff1d2126));
            const auto& tune = clip().tune;
            const auto& pitch = clip().pitchFound;
            g.saveState();
            g.reduceClipRegion (0, top, getWidth(), getHeight() - top);
            for (int n = topNote; n >= 0 && y (n) < (float) getHeight(); --n) // dark rows: outside the key
            {
                const bool black = juce::MidiMessage::isMidiNoteBlack (n), in = tune.key > 0 ? Autotune::inKey (n, tune.key) : ! black;
                g.setColour (in ? juce::Colour (0xff23282e) : juce::Colour (0xff181b1f));
                g.fillRect ((float) keysW, y (n), (float) (getWidth() - keysW), (float) rowH);
                g.setColour (black ? juce::Colour (0xff30363d) : juce::Colour (0xffc8cdd2));
                g.fillRect (0.0f, y (n), (float) keysW - 2.0f, (float) rowH - 1.0f);
                g.setColour (black ? juce::Colours::white : juce::Colours::black);
                g.setFont (juce::Font (10.0f));
                g.drawText (noteName (n), 4, (int) y (n), keysW - 8, rowH, juce::Justification::centredLeft);
            }
            g.restoreState();

            const double beat = song.beatSeconds();
            const bool beats = beat * pxPerSec > 12.0;
            const int every = juce::jmax (1, (int) std::ceil (40.0 / (song.barSeconds() * pxPerSec))); // a bar number at least every 40 px
            g.setFont (juce::Font (10.0f));
            for (int b = juce::jmax (0, (int) std::floor (viewStart / beat)); x (b * beat) < (float) getWidth(); ++b)
            {
                const float px = x (b * beat);
                if (px < (float) keysW || (b % 4 != 0 && ! beats)) continue;
                g.setColour (juce::Colour (b % 4 == 0 ? 0xff4a545e : 0xff2b3138));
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
                    const auto c = juce::Colour (b.fixed || held ? 0xfff0a030 : 0xff3fa7d6).withMultipliedAlpha (tune.mode > 0 || held ? 1.0f : 0.4f);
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
                g.setFont (juce::Font (11.0f, juce::Font::bold));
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
                g.setFont (juce::Font (15.0f));
                g.drawText (clip().empty() ? "No voice on this track yet: press Rec voice, or drop an audio file on it in Tracks." : "No sung note found in this track's audio.",
                            getLocalBounds().withTrimmedTop (top), juce::Justification::centred);
            }
            g.restoreState();

            g.setColour (juce::Colour (0xff15181c));
            g.fillRect (0, rulerH, getWidth(), infoH);
            g.setFont (juce::Font (12.0f));
            g.setColour (juce::Colours::grey);
            g.drawText (tune.mode == 0 ? "Autotune is off: moving a note turns it on (Strong)" : "Drag a note up or down  |  double-click: automatic  |  right-click: split  |  Ctrl+wheel: zoom  |  blue: found, orange: yours",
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
            m.addItem (2, "Automatic note (double-click)", b.fixed);
            m.addSeparator();
            m.addItem (3, "All notes automatic", ! clip().tune.fixed.empty());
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

    void loadRoll (bool resetView = true) // the piano roll shows the selected track's clip
    {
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
        roll.nameOf = drumsSel ? std::function<juce::String (int)> ([this] (int n) { return pads.nameOf (n); }) : nullptr;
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

    void commitRoll() // piano-roll edits go into the selected track
    {
        if (recording) { log ("Stop recording before editing notes."); loadRoll(); return; }
        const int t = song.selected;
        setClip (t, Notes::write (roll.notes, song.tracks[(size_t) t]->clip));
    }

    void quantizeTrack()
    {
        if (recording) { log ("Stop recording before quantizing."); return; }
        const int t = song.selected;
        auto notes = Notes::read (song.tracks[(size_t) t]->clip);
        if (notes.empty()) { log ("Track " + juce::String (t + 1) + " has no notes to quantize."); return; }
        Notes::quantize (notes, song.barSeconds() / gridBox.getSelectedId());
        setClip (t, Notes::write (notes, song.tracks[(size_t) t]->clip));
        log ("Track " + juce::String (t + 1) + ": " + juce::String ((int) notes.size()) + " notes moved to the nearest " + gridBox.getText() + " (Undo to go back).");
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
        if (wasPlaying && pos >= 0.0) { song.recordTrack = -1; song.startPos = std::llround (pos * currentRate); song.run = true; playing = true; }
        songView.repaint();
        loadRoll (false);
        if (track == drumTrack) refreshSteps();
    }

    void undo (bool redo)
    {
        if (recording) { log ("Stop recording first."); return; }
        Notes::History::Step s;
        const auto current = [this] (int t) { return song.tracks[(size_t) t]->clip; };
        if (! (redo ? history.redo (current, s) : history.undo (current, s))) { log (redo ? "Nothing to redo." : "Nothing to undo."); return; }
        setClip (s.track, s.clip, false);
        log ((redo ? "Redo" : "Undo") + juce::String (" on track ") + juce::String (s.track + 1) + " (" + juce::String ((int) history.undos.size()) + " undo, "
             + juce::String ((int) history.redos.size()) + " redo left).");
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
        double pos = song.position.load();
        stopTransport(); // the audio thread doesn't read clips once stopped
        const double beat = song.beatSeconds(), len = patMode ? pats.now()->bars * song.barSeconds() : 0.0;
        for (int i = 0; i < Song::maxTracks; ++i)
            song.tracks[(size_t) i]->clip = patMode ? Patterns::part (pats, i, beat) : Patterns::compile (pats, i, beat);
        song.loopLen = std::llround (len * currentRate);
        if (len > 0.0) pos = std::fmod (juce::jmax (0.0, pos), len);
        if (wasPlaying && pos >= 0.0) { song.recordTrack = -1; song.startPos = std::llround (pos * currentRate); song.run = true; playing = true; }
        refreshSteps();
        if (patMode) stepBars.setValue (juce::jlimit (1, 64, pats.now()->bars), juce::dontSendNotification); // after refreshSteps, which sets it from the clip
        // drums exactly as the grid would write them: the grid owns them (no "replace?" question on the next step click)
        const auto& drums = song.tracks[(size_t) drumTrack]->clip;
        const auto grid = Steps::render (steps.pattern, pads.sounds, song.barSeconds(), (int) stepBars.getValue());
        if (drums.getNumEvents() > 0 && Steps::same (grid, drums, 1e-6)) stepsWritten = drums;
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
            length.addItem (100 + bars, juce::String (bars) + (bars == 1 ? " bar" : " bars"), any, any && pats.now()->bars == bars);
        m.addItem (1, "New pattern");
        m.addItem (2, "Clone this pattern", any);
        m.addItem (3, "Rename...", any);
        m.addItem (4, "Delete this pattern", pats.patterns.size() > 1);
        m.addSubMenu ("Length", length, any);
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
                safe->log (safe->pats.now()->name + ": " + juce::String (item - 100) + " bar(s).");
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
                if (! Patterns::fromSong (song, first)) { log ("This song is longer than " + juce::String (Patterns::maxBars) + " bars: it can't become a pattern."); return; }
                pats.patterns.push_back (first);
                pats.playlist.push_back ({ 0, 0, 0 });
                log ("Your notes so far are now Pattern 1 (" + juce::String (first.bars) + " bars), placed at bar 1 of the playlist.");
            }
        }
        auto p = clone && pats.now() != nullptr ? *pats.now() : Patterns::Pattern();
        p.name = clone && pats.now() != nullptr ? pats.now()->name + " copy" : "Pattern " + juce::String (pats.patterns.size() + 1);
        pats.patterns.push_back (p);
        selectPattern ((int) pats.patterns.size() - 1);
        patternsChanged();
        refreshPatternBox();
        log (p.name + " created: Notes, Steps and Rec edit it; click in the Playlist to place it.");
    }

    void renamePattern()
    {
        if (pats.now() == nullptr) return;
        auto* w = new juce::AlertWindow ("Rename pattern", "New name:", juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", pats.now()->name);
        w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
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
        juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Delete pattern",
                                            "Delete \"" + pats.now()->name + "\" and its blocks in the playlist?", "Delete", "Cancel", this,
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
            safe->log ("Deleted " + name + ".");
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
        presetBox.addSectionHeading ("Built-in");
        for (size_t i = 0; i < Presets::factory().size(); ++i) presetBox.addItem (Presets::factory()[i].name, (int) i + 1);
        userPresets = presetsFolder().findChildFiles (juce::File::findFiles, false, "*.json");
        userPresets.sort();
        if (! userPresets.isEmpty()) presetBox.addSectionHeading ("Yours");
        for (int i = 0; i < userPresets.size(); ++i) presetBox.addItem (userPresets[i].getFileNameWithoutExtension(), 1000 + i);
    }

    void loadSelectedPreset()
    {
        const int id = presetBox.getSelectedId();
        if (id <= 0) return;
        const auto json = id < 1000 ? Presets::factoryJson (Presets::factory()[(size_t) id - 1]) : userPresets[id - 1000].loadFileAsString();
        juce::String name;
        const auto error = Presets::fromJson (json, sel().params, name);
        if (error.isNotEmpty()) { log ("Preset not loaded: " + error); return; }
        for (auto& r : refreshers) r();
        log ("Preset: " + name);
    }

    void savePreset()
    {
        auto* w = new juce::AlertWindow ("Save preset", "Name for this sound:", juce::MessageBoxIconType::NoIcon);
        w->addTextEditor ("name", "My sound");
        w->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
        w->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
        w->enterModalState (true, juce::ModalCallbackFunction::create ([this, w] (int result)
        {
            const auto name = w->getTextEditorContents ("name").trim();
            if (result != 1 || name.isEmpty()) return;
            presetsFolder().createDirectory();
            const auto file = presetsFolder().getChildFile (juce::File::createLegalFileName (name) + ".json");
            if (! file.replaceWithText (Presets::toJson (sel().params, name))) { log ("ERROR: could not save " + file.getFullPathName()); return; }
            refreshPresetList();
            presetBox.setSelectedId (1000 + userPresets.indexOf (file), juce::dontSendNotification);
            log ("Saved preset " + file.getFullPathName());
        }), true);
    }

    // ---- Sampler: an .sfz sample set or a single audio file, read on a background thread ----
    void chooseInstrument()
    {
        chooser = std::make_unique<juce::FileChooser> ("Load a sampled instrument", takesFolder(), "*.sfz;*.wav;*.flac;*.ogg;*.aif;*.aiff");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc)
        {
            if (fc.getResult() != juce::File()) loadInstrumentFile (fc.getResult());
        });
    }

    void loadInstrumentFile (const juce::File& file, int track = -1) // -1 = the selected track
    {
        if (track < 0) track = song.selected;
        log ("Loading " + file.getFullPathName() + " for track " + juce::String (track + 1) + " ...");
        instrumentLabel.setText ("Loading " + file.getFileName() + "...", juce::dontSendNotification);
        juce::Thread::launch ([safe = SafePointer<MainComponent> (this), file, track]
        {
            juce::String error;
            auto inst = Sfz::load (file, error);
            juce::MessageManager::callAsync ([safe, inst, error, file, track]
            {
                if (safe == nullptr) return;
                if (inst == nullptr) { safe->log ("Instrument not loaded: " + error); safe->showInstrumentName(); return; }
                safe->song.tracks[(size_t) track]->engine.setInstrument (inst);
                safe->instrumentFiles[(size_t) track] = file;
                if (track == drumTrack) safe->kitFile().replaceWithText (file.getFullPathName());
                const auto* s = static_cast<InstrumentSound*> (inst.get());
                safe->showInstrumentName();
                safe->log ("Track " + juce::String (track + 1) + ": " + s->name + " (" + juce::String ((int) s->regions.size()) + " regions)");
            });
        });
    }

    void showInstrumentName() // everything that names the instruments: top label, pickers, pads, track rows
    {
        const auto inst = sel().instrument();
        instrumentLabel.setText ("Track " + trackName (song.selected), juce::dontSendNotification); // e.g. "Track 1 Keys: Synth": what the panel below edits
        keysBox.setTextWhenNothingSelected (inst != nullptr ? static_cast<InstrumentSound*> (inst.get())->name : juce::String ("Synth")); // a file outside the library
        auto idOf = [this] (int track) { const int k = installedFiles.indexOf (instrumentFiles[(size_t) track]);
                                         return song.tracks[(size_t) track]->engine.instrument() == nullptr ? 1 : k >= 0 ? 100 + k : 0; };
        keysBox.setSelectedId (idOf (song.selected), juce::dontSendNotification);
        kitBox.setSelectedId (idOf (drumTrack) == 1 ? 0 : idOf (drumTrack), juce::dontSendNotification);
        pads.repaint(); // the pad names follow the loaded kit
        songView.repaint();
    }

    SynthEngine& sel()   { return song.tracks[(size_t) song.selected.load()]->engine; } // what the keys, knobs and presets act on
    SynthEngine& drums() { return song.tracks[(size_t) drumTrack]->engine; }

    juce::String trackName (int i)
    {
        const auto inst = song.tracks[(size_t) i]->engine.instrument();
        if (const auto& name = song.tracks[(size_t) i]->name; name.isNotEmpty())
            return juce::String (i + 1) + " " + name + (inst != nullptr ? ": " + static_cast<InstrumentSound*> (inst.get())->name : juce::String());
        return juce::String (i + 1) + (i == 0 ? " Keys" : i == drumTrack ? " Drums" : " Track") + ": "
             + (inst != nullptr ? static_cast<InstrumentSound*> (inst.get())->name : juce::String ("Synth"))
             + (! song.tracks[(size_t) i]->audio.empty() ? " + audio" : "");
    }

    void selectTrack (int i)
    {
        const bool changed = i != song.selected.load();
        song.selected = i;
        if (changed) { drumsTab.setToggleState (i == drumTrack, juce::dontSendNotification); updatePanels(); } // the bottom panel follows the track
        for (auto& r : refreshers) r(); // knobs and menus now show this track's sound
        presetBox.setSelectedId (0, juce::dontSendNotification);
        showInstrumentName();
        refreshSteps(); // songs and MIDI files land here after replacing the clips
        loadRoll();
        if (view == 5) voiceView.load (true);
        log ("Selected track" + juce::String (i + 1) + ": the keys, knobs, presets and Rec now work on it (the pads always play the drums).");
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
            byFolder[rel.contains (sep) ? rel.upToFirstOccurrenceOf (sep, false, false) : juce::String ("(top)")]
                .addItem (1 + i, rel.contains (sep) ? rel.fromFirstOccurrenceOf (sep, false, false) : rel);
        }
        juce::PopupMenu menu;
        menu.addSectionHeader ("Installed - " + root.getFullPathName());
        if (files.isEmpty()) menu.addItem (-1, "(nothing yet: download one below)", false);
        for (auto& [name, sub] : byFolder) menu.addSubMenu (name, sub);
        menu.addSectionHeader ("Download (free)");
        const auto& cat = Library::catalog();
        for (size_t j = 0; j < cat.size(); ++j)
        {
            const bool have = root.getChildFile (cat[j].id).isDirectory();
            menu.addItem (10000 + (int) j, juce::String (cat[j].name) + " - " + cat[j].kind + ", " + cat[j].licence + ", ~" + juce::String (cat[j].approxMb) + " MB"
                                              + (have ? "  (installed)" : ""), ! downloading && ! have);
        }
        menu.addSeparator();
        if (downloading) menu.addItem (20002, "Cancel download");
        menu.addItem (20000, "Choose library folder...");
        menu.addItem (20001, "Open library folder");
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (libraryButton), [this, files, root] (int r)
        {
            if (r >= 1 && r <= files.size()) loadInstrumentFile (files[r - 1]);
            else if (r >= 10000 && r < 10000 + (int) Library::catalog().size()) startDownload (Library::catalog()[(size_t) r - 10000], root);
            else if (r == 20002) *downloadCancel = true;
            else if (r == 20001) { root.createDirectory(); root.startAsProcess(); }
            else if (r == 20000)
            {
                chooser = std::make_unique<juce::FileChooser> ("Library folder", root);
                chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [this] (const juce::FileChooser& fc)
                {
                    if (fc.getResult() == juce::File()) return;
                    Library::setFolder (fc.getResult());
                    log ("Library folder: " + fc.getResult().getFullPathName());
                });
            }
        });
    }

    void startDownload (const Library::Item& item, const juce::File& root) // clicking the menu item is the user's go-ahead
    {
        downloading = true;
        downloadCancel = std::make_shared<std::atomic<bool>> (false);
        log ("Downloading " + juce::String (item.name) + " (" + item.licence + ", ~" + juce::String (item.approxMb) + " MB) from " + item.url);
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
                    if (safe) safe->instrumentLabel.setText ("Downloading " + name + " " + juce::String ((int) (n >> 20)) + "/~" + juce::String (mb) + " MB", juce::dontSendNotification);
                });
            }, *cancel);
            juce::MessageManager::callAsync ([safe, err, name, id, root]
            {
                if (safe == nullptr) return;
                safe->downloading = false;
                safe->showInstrumentName();
                safe->log (err.isEmpty() ? name + " installed in " + root.getChildFile (id).getFullPathName() + " - pick it from Library..."
                                         : "Download of " + name + " failed: " + err);
            });
        });
    }

    void enableAllMidiInputs()
    {
        for (auto& d : juce::MidiInput::getAvailableDevices())
            if (! deviceManager.isMidiInputDeviceEnabled (d.identifier))
                deviceManager.setMidiInputDeviceEnabled (d.identifier, true);
    }

    void log (const juce::String& line)
    {
        if (monitor.getTotalNumChars() > 50000) monitor.clear();
        monitor.moveCaretToEnd();
        monitor.insertTextAtCaret (line + "\n");
        lastLog.setText (line, juce::dontSendNotification);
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
        l->setMinimumHorizontalScale (0.6f); // narrow knobs: squeeze "Delay time" rather than cut it to "Delay ..."
        l->attachToComponent (&c, false);
        return l;
    }

    // ---- MIDI Learn: right-click a knob, move a hardware knob; bindings persist in midi-map.json ----
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (! e.mods.isPopupMenu()) return;
        for (auto& [key, k] : knobs_)
            if (k.slider == e.eventComponent)
            {
                juce::PopupMenu menu;
                menu.addItem (1, "MIDI Learn: then move a knob on your keyboard");
                menu.addItem (2, "Forget MIDI mapping", midiMap.forParam (key) != nullptr);
                menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (k.slider), [this, key = key] (int r)
                {
                    if (r == 1) { learnParam = key; log ("MIDI Learn: move a knob or fader on your keyboard for " + knobs_[key].name + "..."); }
                    if (r == 2) { midiMap.forget (key); saveMidiMap(); log ("MIDI mapping removed from " + knobs_[key].name); }
                });
                return;
            }
    }

    void handleController (int channel, int cc, int value) // message thread
    {
        if (learnParam.isNotEmpty() && cc != 64 && cc < 120) // not the sustain pedal (easy to hit by accident) nor channel-mode messages
        {
            midiMap.bind (channel, cc, learnParam);
            log ("MIDI Learn: CC " + juce::String (cc) + " on channel " + juce::String (channel) + " now controls " + knobs_[learnParam].name);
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
        if (! midiMapFile().replaceWithText (midiMap.toJson())) log ("ERROR: could not save " + midiMapFile().getFullPathName());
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
    juce::MidiKeyboardComponent keyboard;
    juce::AudioDeviceSelectorComponent selector;
    juce::ComboBox wave, filterType, lfoTarget, presetBox, osc2WaveBox;
    ShapeView shapeView;
    juce::TextButton savePresetButton { "Save preset" }, loadInstrumentButton { "Load instrument..." };
    juce::Label instrumentLabel;
    juce::TextButton libraryButton { "Library..." };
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
    struct Panel { juce::Rectangle<int> area; juce::String title; juce::Colour colour; };
    std::vector<Panel> panels; // rebuilt by resized, drawn by paint
    static constexpr int barH = 44, footH = 36;
    juce::OwnedArray<juce::Label> labels;
    juce::TextEditor monitor;
    juce::Label status;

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

    juce::TextButton recButton { "Rec" }, playButton { "Play" }, stopButton { "Stop" }, fileButton { "File" }, backButton { "<<" }, forwardButton { ">>" };
    SongView songView { song, take, takeLock };
    juce::Slider bpmSlider { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };
    juce::ToggleButton clickToggle { "Click" };
    juce::Slider masterVolume { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::Label masterLabel { {}, "Master" };
    juce::TextButton addTrackButton { "+ Track" };
    juce::TextButton tracksTab { "Tracks" }, soundTab { "Sound" }, drumsTab { "Drums" }, allControlsButton { "All controls" }, keyboardButton { "Keyboard" };
    juce::File songFile; // where the song was last saved or opened
    juce::Label songHint;
    DrumPads pads;
    juce::ComboBox kitBox, keysBox;
    juce::Label keysLabel;
    juce::Slider drumVolume { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    juce::Label padsLabel;
    juce::ComboBox padLayout;
    juce::TextButton learnPadsButton { "Learn pads" }, stepsButton { "Steps" };
    StepGrid steps;
    juce::Slider stepBars { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };
    juce::MidiMessageSequence stepsWritten; // the last clip the grid wrote: if the drum clip still equals it, the grid owns it
    PianoRoll roll;
    Patterns::Set pats;         // empty: a song without patterns (the clips are edited directly)
    bool patMode = false;       // the clips hold the current pattern from 0 (it loops) instead of the compiled playlist
    int view = 0;               // what the SONG panel shows (showView)
    PlaylistView playlistView { pats };
    juce::TextButton playlistTab { "Playlist" }, patternMenuButton { "Pattern..." };
    juce::ComboBox patternBox;
    juce::TextButton editNotesButton { "Notes" }, quantizeButton { "Quantize" }, undoButton { "Undo" }, redoButton { "Redo" };
    juce::ComboBox gridBox;
    Notes::History history;
    juce::ToggleButton loopToggle { "Loop" };
    juce::TextButton voiceButton { "Rec voice" }, autotuneButton { "Autotune" };
    static constexpr double maxVoiceSeconds = 600.0; // shortcut: a voice take reserves 10 min (~115 MB at 48 kHz) while recording
    std::vector<float> micBuf;                        // audio thread: this block's microphone samples
    std::atomic<bool> hasMic { false };
    juce::Slider loopBars { juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft };
    juce::TextButton settingsButton { "Audio settings" }, logButton { "Log" };
    juce::Label lastLog;
    SplitView splitView;
    Preview preview;        // the element playing in splitView
    juce::File previewFile; // what preview.buf holds, and at which rate
    double previewRate = 0.0;
    juce::TextButton splitTab { "Split" };
    VoiceView voiceView { song };
    juce::TextButton voiceTab { "Voice" };
    std::shared_ptr<Separate::Job> splitJob; // the last one started; shared with its thread
    // shortcut: on hot-plug every input gets re-enabled, even ones the user switched off; track user choices if that annoys
    juce::MidiDeviceListConnection midiListener = juce::MidiDeviceListConnection::make ([this]
    {
        enableAllMidiInputs();
        log ("MIDI device list changed - inputs re-enabled.");
    });

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MainComponent)
};

class App : public juce::JUCEApplication
{
public:
    const juce::String getApplicationName() override    { return "Local MIDI Studio"; }
    const juce::String getApplicationVersion() override { return "0.3.0"; }

    void initialise (const juce::String&) override
    {
        look.setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        look.setColour (juce::ResizableWindow::backgroundColourId, juce::Colour (0xff1b1f24));
        juce::LookAndFeel::setDefaultLookAndFeel (&look);
        window = std::make_unique<Window>();
        window->setUsingNativeTitleBar (true);
        window->setContentOwned (new MainComponent(), true);
        window->setResizable (true, true);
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
    // Dark theme with one orange accent: window, widgets, menus, outline, text, fill, highlighted text/fill, menu text
    juce::LookAndFeel_V4 look { { juce::Colour (0xff1b1f24), juce::Colour (0xff2b3138), juce::Colour (0xff22272d),
                                  juce::Colour (0xff3a414a), juce::Colour (0xffdde2e7), juce::Colour (0xfff0a030),
                                  juce::Colour (0xff15181c), juce::Colour (0xfff0a030), juce::Colour (0xffdde2e7) } };
    std::unique_ptr<juce::DocumentWindow> window;
};

START_JUCE_APPLICATION (App)
