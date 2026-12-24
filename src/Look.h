#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

// The look of the window: colours, fonts, how buttons / sliders / menus are drawn, and the small controls built on them.
inline juce::String operator""_u (const char* s, std::size_t n) { return juce::String::fromUTF8 (s, (int) n); } // text with accents

namespace Ui
{
inline const juce::Colour ground { 0xff17181b }, panel { 0xff24262b }, control { 0xff34373e }, lane { 0xff1f2125 }, selected { 0xff3a3d45 },
                          barLine { 0xff474b54 }, beatLine { 0xff2a2d32 }, text { 0xfff3f3f1 }, dim { 0xffb0b3ba }, blue { 0xff1f5f86 }, sky { 0xff5bb3ea },
                          red { 0xffc92b39 }, redOn { 0xfff04755 }, amber { 0xfff2b04e }, pink { 0xfff07f9a }, green { 0xff6fd68f }, segment { 0xff4a4e58 };

inline juce::Colour tint (juce::Colour c) { return c.withMultipliedBrightness (0.31f); } // clips, regions and pads: the track's colour, dark

enum Weight { regular, semibold, bold };
inline juce::Font font (float px, Weight w = regular) // px as in the design (CSS): JUCE heights include ascent and descent
{
    return juce::Font (w == semibold ? "Segoe UI Semibold" : "Segoe UI", px * 1.33f, w == bold ? juce::Font::bold : juce::Font::plain);
}
inline int widthOf (const juce::String& s, const juce::Font& f) { return (int) std::ceil (f.getStringWidthFloat (s)) + 1; }

inline juce::String noteName (int n, bool octave = true) // Do3 = MIDI 60, the C the computer keys start from
{
    static const char* names[] { "Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si" };
    return juce::String (names[n % 12]) + (octave ? juce::String (n / 12 - 2) : juce::String());
}

// A kit sound's name (sample file or General MIDI, English) in Italian: "hihat Closed" -> "Hi-hat", "lo Tom" -> "Tom basso".
inline juce::String drumName (const juce::String& english)
{
    static const std::map<juce::String, juce::String> nouns { { "kick", "Cassa" }, { "snare", "Rullante" }, { "hihat", "Hi-hat" }, { "hi-hat", "Hi-hat" }, { "clap", "Clap" }, { "tom", "Tom" }, { "cowbell", "Campanaccio" } },
                                                      others { { "closed", "" }, { "open", "aperto" }, { "foot", "pedale" }, { "pedal", "pedale" }, { "lo", "basso" }, { "low", "basso" }, { "hi", "alto" }, { "high", "alto" },
                                                               { "off", "senza cordiera" }, { "choke", "fermato" }, { "bell", "campana" }, { "hand", "" }, { "acoustic", "acustico" }, { "electric", "elettrico" } };
    const auto whole = english.toLowerCase();
    if (whole == "bass drum") return "Cassa";
    if (whole == "acoustic bass drum") return "Cassa 2";
    if (whole == "side stick") return "Bordo";
    juce::StringArray first, last;
    for (auto& w : juce::StringArray::fromTokens (english, " ", {}))
    {
        const auto key = w.toLowerCase().trimCharactersAtEnd ("0123456789");
        const auto number = w.substring (key.length());
        if (auto it = nouns.find (key); it != nouns.end()) first.add (it->second + (number.isEmpty() ? "" : " " + number));
        else if (auto o = others.find (key); o != others.end()) last.add (o->second);
        else first.add (w);
    }
    first.addArray (last);
    first.removeEmptyStrings();
    const auto name = first.joinIntoString (" ");
    return name.substring (0, 1).toUpperCase() + name.substring (1);
}

inline juce::Path icon (const juce::String& name, juce::Rectangle<float> r) // filled shapes, except undo / redo / check / keys / drum (stroked by drawIcon)
{
    juce::Path p;
    const float x = r.getX(), y = r.getY(), w = r.getWidth(), h = r.getHeight();
    auto tri = [&] (float x0, float x1) { p.addTriangle (x0, y, x0, y + h, x1, y + h / 2); };
    if (name == "play") tri (x + w * 0.12f, x + w);
    if (name == "pause") { p.addRectangle (x + w * 0.1f, y, w * 0.3f, h); p.addRectangle (x + w * 0.6f, y, w * 0.3f, h); }
    if (name == "stop") p.addRoundedRectangle (r.reduced (w * 0.12f), 1.5f);
    if (name == "forward") { tri (x, x + w / 2); tri (x + w / 2, x + w); }
    if (name == "back") { tri (x + w / 2, x); tri (x + w, x + w / 2); }
    if (name == "dot") p.addEllipse (r);
    if (name == "check") { p.startNewSubPath (x + w * 0.12f, y + h * 0.55f); p.lineTo (x + w * 0.4f, y + h * 0.82f); p.lineTo (x + w * 0.88f, y + h * 0.2f); }
    if (name == "undo" || name == "redo")
    {
        p.startNewSubPath (x + w * 0.35f, y + h * 0.1f); p.lineTo (x + w * 0.08f, y + h * 0.36f); p.lineTo (x + w * 0.35f, y + h * 0.62f);
        p.startNewSubPath (x + w * 0.08f, y + h * 0.36f); p.lineTo (x + w * 0.62f, y + h * 0.36f);
        p.cubicTo (x + w, y + h * 0.36f, x + w, y + h * 0.9f, x + w * 0.62f, y + h * 0.9f); p.lineTo (x + w * 0.45f, y + h * 0.9f);
        if (name == "redo") p.applyTransform (juce::AffineTransform (-1, 0, 2 * x + w, 0, 1, 0));
    }
    if (name == "keys") { p.addRectangle (r.reduced (w * 0.08f)); for (float f : { 0.36f, 0.64f }) { p.startNewSubPath (x + w * f, y + h * 0.08f); p.lineTo (x + w * f, y + h * 0.92f); } }
    if (name == "drum")
    {
        p.addEllipse (x, y + h * 0.14f, w, h * 0.36f);
        p.startNewSubPath (x, y + h * 0.32f); p.lineTo (x, y + h * 0.7f);
        p.cubicTo (x, y + h * 0.94f, x + w, y + h * 0.94f, x + w, y + h * 0.7f); p.lineTo (x + w, y + h * 0.32f);
    }
    return p;
}
inline void drawIcon (juce::Graphics& g, const juce::String& name, juce::Rectangle<float> r, float stroke = 1.8f)
{
    const bool line = name == "undo" || name == "redo" || name == "check" || name == "keys" || name == "drum";
    if (line) g.strokePath (icon (name, r), juce::PathStrokeType (stroke)); else g.fillPath (icon (name, r));
}

// A button's look: "kind" (tab, pill, record, segment, icon, link, plain, white, red; none = grey) and "icon".
inline void style (juce::Button& b, const char* kind, const char* iconName = "")
{
    b.getProperties().set ("kind", kind);
    b.getProperties().set ("icon", iconName);
    b.setWantsKeyboardFocus (false);
}

struct Look : juce::LookAndFeel_V4
{
    Look() : LookAndFeel_V4 ({ ground, control, panel, juce::Colour (0xff474b54), text, sky, text, blue, text })
    {
        setDefaultSansSerifTypefaceName ("Segoe UI");
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::Slider::trackColourId, text);
        setColour (juce::Slider::thumbColourId, text);
        setColour (juce::ResizableWindow::backgroundColourId, ground);
        setColour (juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
        setColour (juce::TooltipWindow::backgroundColourId, control);
        setColour (juce::TooltipWindow::outlineColourId, barLine);
        setColour (juce::TextEditor::backgroundColourId, lane);
        setColour (juce::ProgressBar::foregroundColourId, sky);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int) override { return font (15.0f, semibold); }
    juce::Font getComboBoxFont (juce::ComboBox&) override { return font (15.0f); }
    juce::Font getPopupMenuFont() override { return font (14.5f); }
    juce::Font getAlertWindowTitleFont() override { return font (17.0f, semibold); }
    juce::Font getAlertWindowMessageFont() override { return font (14.5f); }
    juce::Font getAlertWindowFont() override { return font (14.5f); }

    static juce::String kindOf (const juce::Component& c) { return c.getProperties()["kind"].toString(); }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&, bool over, bool down) override
    {
        const auto kind = kindOf (b);
        const auto r = b.getLocalBounds().toFloat();
        const bool on = b.getToggleState();
        auto c = kind == "tab" || kind == "segment" || kind == "icon" || kind == "link" || kind == "plain" ? juce::Colours::transparentBlack
               : kind == "pill" ? text : kind == "white" ? juce::Colours::white : kind == "red" ? juce::Colour (0xffd5323f)
               : kind == "record" ? (on ? redOn : red) : kind == "dark" ? panel : control;
        if (on && kind == "segment") c = segment; else if (on && kind != "record") c = blue;
        if (over || down)
        {
            if (kind == "link" || kind == "plain") {}
            else if (c.isTransparent()) c = juce::Colours::white.withAlpha (down ? 0.12f : 0.07f);
            else c = c.getPerceivedBrightness() > 0.8f ? c.darker (down ? 0.2f : 0.08f) : c.brighter (down ? 0.25f : 0.12f);
        }
        g.setColour (c.withMultipliedAlpha (b.isEnabled() ? 1.0f : 0.55f));
        const bool round = kind == "pill" || kind == "record" || kind == "segment" || kind == "red";
        g.fillRoundedRectangle (r, round ? r.getHeight() / 2 : 8.0f);
    }

    void drawButtonText (juce::Graphics& g, juce::TextButton& b, bool, bool) override
    {
        const auto kind = kindOf (b), name = b.getProperties()["icon"].toString();
        auto r = b.getLocalBounds().toFloat();
        const bool muted = (kind == "segment") && ! b.getToggleState();
        const auto c = (kind == "pill" || kind == "white" ? ground : muted ? dim : text).withAlpha (b.isEnabled() ? 1.0f : 0.4f);
        g.setColour (c);
        const auto f = font (kind == "pill" || kind == "red" ? 16.0f : 15.0f, semibold);
        if (b.getButtonText().isEmpty()) { const float s = name == "undo" || name == "redo" ? 17.0f : 15.0f; drawIcon (g, name, r.withSizeKeepingCentre (s, name == "back" || name == "forward" ? 12.0f : s)); return; }
        const float w = (float) widthOf (b.getButtonText(), f);
        if (name.isNotEmpty())
        {
            const float s = 13.0f, gap = 11.0f;
            auto box = r.withSizeKeepingCentre (s + gap + w, r.getHeight());
            drawIcon (g, name, box.removeFromLeft (s).withSizeKeepingCentre (name == "dot" ? 11.0f : s, name == "dot" ? 11.0f : s));
            r = box.withTrimmedLeft (gap).expanded (2, 0);
        }
        g.setFont (f);
        g.drawFittedText (b.getButtonText(), r.toNearestInt(), juce::Justification::centred, 1, 0.75f);
        if (kind == "link") g.fillRect (r.getCentreX() - w / 2, r.getCentreY() + 10.0f, w, 1.0f);
    }

    void drawToggleButton (juce::Graphics& g, juce::ToggleButton& b, bool over, bool) override
    {
        const auto r = b.getLocalBounds().toFloat();
        const auto box = juce::Rectangle<float> (0, r.getCentreY() - 10, 20, 20);
        g.setColour (b.getToggleState() ? sky : over ? juce::Colours::white : text);
        g.fillRoundedRectangle (box, 3.0f);
        if (b.getToggleState()) { g.setColour (ground); drawIcon (g, "check", box.reduced (3), 3.0f); }
        g.setColour (text);
        g.setFont (font (15.0f));
        g.drawText (b.getButtonText(), r.withTrimmedLeft (29), juce::Justification::centredLeft, false);
    }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) override
    {
        g.setColour (box.isMouseOver (true) ? control.brighter (0.1f) : control);
        g.fillRoundedRectangle (0, 0, (float) w, (float) h, 8.0f);
        juce::Path p;
        const float x = (float) w - 15.0f, y = (float) h / 2;
        p.startNewSubPath (x - 4.5f, y - 2.5f); p.lineTo (x, y + 2.5f); p.lineTo (x + 4.5f, y - 2.5f);
        g.setColour (text);
        g.strokePath (p, juce::PathStrokeType (2.0f));
    }
    void drawComboBoxTextWhenNothingSelected (juce::Graphics& g, juce::ComboBox& box, juce::Label& l) override
    {
        g.setColour (text);
        g.setFont (getComboBoxFont (box));
        g.drawFittedText (box.getTextWhenNothingSelected(), l.getBorderSize().subtractedFrom (l.getLocalBounds()), l.getJustificationType(), 1, 0.8f);
    }
    void positionComboBoxText (juce::ComboBox& box, juce::Label& l) override
    {
        l.setBounds (box.getHeight() > 36 ? 12 : 4, 1, box.getWidth() - (box.getHeight() > 36 ? 36 : 28), box.getHeight() - 2);
        l.setFont (getComboBoxFont (box));
    }

    int getSliderThumbRadius (juce::Slider& s) override { return s.isHorizontal() ? 8 : LookAndFeel_V4::getSliderThumbRadius (s); }
    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float lo, float hi, juce::Slider::SliderStyle st, juce::Slider& s) override
    {
        if (st != juce::Slider::LinearHorizontal) { LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, lo, hi, st, s); return; }
        const float cy = (float) y + (float) h / 2;
        const juce::Rectangle<float> track ((float) x - 7, cy - 4, (float) w + 14, 8);
        g.setColour (juce::Colour (0xff3b3b3b));
        g.fillRoundedRectangle (track, 4.0f);
        g.setColour (juce::Colour (0xff7a7d84));
        g.drawRoundedRectangle (track, 4.0f, 1.0f);
        g.setColour (s.findColour (juce::Slider::trackColourId));
        g.fillRoundedRectangle (track.withRight (pos), 4.0f);
        g.setColour (s.findColour (juce::Slider::thumbColourId));
        g.fillEllipse (pos - 8, cy - 8, 16, 16);
    }
};

// [-] 120 [+]: hold a button to keep going, click the number to type it.
struct Stepper : juce::Component
{
    Stepper (int from, int to, const juce::String& what) : lo (from), hi (to)
    {
        for (auto* b : { &minus, &plus }) { style (*b, "dark"); b->setRepeatSpeed (400, 60); addAndMakeVisible (b); }
        minus.setButtonText ("\xe2\x88\x92"_u);
        minus.setTitle (what + ": meno");
        plus.setTitle (what + ": " + "pi\xc3\xb9"_u);
        minus.onClick = [this] { setValue (value - 1); };
        plus.onClick = [this] { setValue (value + 1); };
        number.setJustificationType (juce::Justification::centred);
        number.setFont (font (15.0f, bold));
        number.setEditable (true);
        number.setTitle (what);
        number.onTextChange = [this] { const auto t = number.getText(); if (t.containsOnly ("0123456789") && t.isNotEmpty()) setValue (t.getIntValue()); show(); };
        addAndMakeVisible (number);
        show();
    }
    void setValue (int v, juce::NotificationType n = juce::sendNotification)
    {
        v = juce::jlimit (lo, hi, v);
        if (v == value) return;
        value = v;
        show();
        if (n != juce::dontSendNotification && onValueChange) onValueChange();
    }
    int getValue() const { return value; }
    void setTooltip (const juce::String& t) { for (auto* c : { (juce::SettableTooltipClient*) &minus, (juce::SettableTooltipClient*) &plus, (juce::SettableTooltipClient*) &number }) c->setTooltip (t); }
    void show() { number.setText (juce::String (value), juce::dontSendNotification); }
    void resized() override
    {
        auto r = getLocalBounds();
        minus.setBounds (r.removeFromLeft (44));
        plus.setBounds (r.removeFromRight (44));
        number.setBounds (r);
    }
    int lo, hi, value = -1;
    juce::TextButton minus, plus { "+" };
    juce::Label number;
    std::function<void()> onValueChange;
};

// One of the seven main controls: name and value above the slider, what it does below. Follows the full knob `source`.
struct SoundSlider : juce::Component
{
    SoundSlider (const juce::String& n, const juce::String& h, juce::Slider& s, std::function<juce::String (double)> f) : name (n), hint (h), source (s), format (std::move (f))
    {
        slider.setSliderStyle (juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        slider.setNormalisableRange ({ s.getMinimum(), s.getMaximum(), s.getInterval(), s.getSkewFactor() });
        slider.setTitle (n);
        slider.setWantsKeyboardFocus (false);
        slider.onValueChange = [this] { source.setValue (slider.getValue()); repaint(); };
        addAndMakeVisible (slider);
    }
    void follow() // the knob may have moved: another track, a preset, MIDI Learn
    {
        if (slider.getValue() == source.getValue()) return;
        slider.setValue (source.getValue(), juce::dontSendNotification);
        repaint();
    }
    void setAccent (juce::Colour c) { slider.setColour (juce::Slider::trackColourId, c); slider.setColour (juce::Slider::thumbColourId, c); }
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds();
        const auto top = r.removeFromTop (24);
        g.setColour (text);
        g.setFont (font (15.0f));
        g.drawText (name, top, juce::Justification::centredLeft, true);
        g.setFont (font (15.0f, bold));
        g.drawText (format (slider.getValue()), top, juce::Justification::centredRight, false);
        g.setColour (dim);
        g.setFont (font (13.0f));
        g.drawText (hint, r.removeFromBottom (20), juce::Justification::centredLeft, true);
    }
    void resized() override { slider.setBounds (getLocalBounds().withTrimmedTop (24).withHeight (28).expanded (1, 0)); }
    juce::String name, hint;
    juce::Slider& source;
    std::function<juce::String (double)> format;
    juce::Slider slider;
};

// The on-screen piano: three octaves filling the width, Italian names, keys lit in the track's colour.
struct Piano : juce::MidiKeyboardComponent
{
    explicit Piano (juce::MidiKeyboardState& s) : MidiKeyboardComponent (s, horizontalKeyboard)
    {
        setScrollButtonsVisible (false);
        setColour (whiteNoteColourId, panel); // behind the keys
        setColour (shadowColourId, juce::Colours::transparentBlack);
        setColour (keySeparatorLineColourId, juce::Colours::transparentBlack);
        setBlackNoteWidthProportion (0.6f);
        setBlackNoteLengthProportion (0.6f);
        setFirst (60);
    }
    int first() const { return getRangeStart(); }
    void setFirst (int note) // always a C
    {
        setAvailableRange (note, note + 35);
        setLowestVisibleKey (note);
        setKeyPressBaseOctave (note / 12); // the computer keys A..K play from the first key shown
        resized();
    }
    void resized() override { setKeyWidth ((float) getWidth() / 21.0f); MidiKeyboardComponent::resized(); }
    void drawWhiteNote (int n, juce::Graphics& g, juce::Rectangle<float> r, bool down, bool over, juce::Colour, juce::Colour) override
    {
        juce::Path p;
        p.addRoundedRectangle (r.getX() + 1, r.getY(), r.getWidth() - 2, r.getHeight(), 7.0f, 7.0f, false, false, true, true);
        g.setColour (down ? accent : over ? juce::Colours::white : text);
        g.fillPath (p);
        g.setColour (juce::Colour (0xff3a3d45));
        g.setFont (font (13.0f, n % 12 == 0 ? bold : regular));
        g.drawText (noteName (n), r.removeFromBottom (32), juce::Justification::centred, false);
    }
    void drawBlackNote (int, juce::Graphics& g, juce::Rectangle<float> r, bool down, bool over, juce::Colour) override
    {
        juce::Path p;
        p.addRoundedRectangle (r.getX(), r.getY(), r.getWidth(), r.getHeight(), 6.0f, 6.0f, false, false, true, true);
        g.setColour (down ? accent : over ? control : ground);
        g.fillPath (p);
    }
    juce::Colour accent = amber;
};
} // namespace Ui
