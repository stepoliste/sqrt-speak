#include "PluginEditor.h"
#include <cmath>

namespace
{
constexpr int titleBarHeight = 20;
constexpr int topBarBottom = 62;
constexpr int margin = 10;
constexpr int gap = 8;
const char* const productTitle = "SQRT SPEAK";

// 4x4 Bayer matrix for one-bit shading
constexpr float bayer[4][4] = { { 0.0f / 16, 8.0f / 16, 2.0f / 16, 10.0f / 16 },
                                { 12.0f / 16, 4.0f / 16, 14.0f / 16, 6.0f / 16 },
                                { 3.0f / 16, 11.0f / 16, 1.0f / 16, 9.0f / 16 },
                                { 15.0f / 16, 7.0f / 16, 13.0f / 16, 5.0f / 16 } };

// magnitude in dB of gain / A(e^jw) for rows of a linear frequency axis 0..nyquist
void envelope (const speak::Display& d, int rows, std::vector<float>& outDb)
{
    double a[speak::kMaxOrder + 1] {}, tmp[speak::kMaxOrder + 1] {};
    a[0] = 1.0;
    for (int i = 1; i <= d.order; ++i)
    {
        for (int j = 1; j < i; ++j) tmp[j] = a[j] + d.k[i] * a[i - j];
        for (int j = 1; j < i; ++j) a[j] = tmp[j];
        a[i] = d.k[i];
    }
    outDb.resize ((size_t) rows);
    for (int r = 0; r < rows; ++r)
    {
        const double w = juce::MathConstants<double>::pi * (r + 0.5) / rows;
        double re = 0.0, im = 0.0;
        for (int j = 0; j <= d.order; ++j)
        {
            re += a[j] * std::cos (w * j);
            im -= a[j] * std::sin (w * j);
        }
        const double mag = (double) d.gain / std::sqrt (re * re + im * im + 1e-12);
        outDb[(size_t) r] = (float) (20.0 * std::log10 (mag + 1e-9));
    }
}
} // namespace

// ---- FormantView ----------------------------------------------------------------------

juce::Rectangle<int> FormantView::specArea() const
{
    auto r = getLocalBounds().withTrimmedTop (infoHeight);
    return r.removeFromLeft (r.getWidth() * 3 / 4).reduced (1);
}

juce::Rectangle<int> FormantView::profileArea() const
{
    auto r = getLocalBounds().withTrimmedTop (infoHeight);
    r.removeFromLeft (r.getWidth() * 3 / 4);
    return r.withTrimmedLeft (8).reduced (1);
}

void FormantView::resized()
{
    const auto a = specArea();
    spec = juce::Image (juce::Image::RGB, juce::jmax (1, a.getWidth()), juce::jmax (1, a.getHeight()), true);
    spec.clear (spec.getBounds(), retro::paper);
}

void FormantView::pushColumn (const speak::Display& d)
{
    if (! spec.isValid()) return;
    const int w = spec.getWidth(), h = spec.getHeight();
    constexpr int step = 2;   // pixels per tick: about 23 s across at 30 ticks a second
    spec.moveImageSection (0, 0, step, 0, w - step, h);

    std::vector<float> db;
    const bool silent = d.gain <= 0.0f;
    if (! silent)
    {
        envelope (d, h, db);
        float mx = -200.0f;
        for (float v : db) mx = juce::jmax (mx, v);
        peakDb = juce::jmax (mx, peakDb - 0.3f);   // slowly falling reference
    }
    static int frameParity = 0;
    ++frameParity;
    profile.assign ((size_t) h, 0.0f);
    for (int y = 0; y < h; ++y)
    {
        const int row = h - 1 - y;   // bottom = 0 Hz
        float v = 0.0f;
        if (! silent) v = juce::jlimit (0.0f, 1.0f, (db[(size_t) row] - (peakDb - 48.0f)) / 48.0f);
        profile[(size_t) row] = v;
        for (int x = w - step; x < w; ++x)
        {
            const bool black = v > bayer[y & 3][(x + frameParity * step) & 3];
            spec.setPixelAt (x, y, black ? retro::ink : retro::paper);
        }
    }
}

void FormantView::tick()
{
    speak::Display d;
    if (! proc.readDisplay (d)) return;
    if (std::abs (proc.codecRate() - shownRate) > 1.0)
    {
        shownRate = proc.codecRate();
        if (spec.isValid()) spec.clear (spec.getBounds(), retro::paper);
    }
    haveFrame = d.frameCount > 0;
    last = d;
    pushColumn (d);

    juce::String s;
    if (d.gain <= 0.0f)
        s = "SILENT";
    else
    {
        s << (d.voiced ? "VOICED" : "UNVOICED");
        s << "   IN " << (d.inputHz > 0.0f ? juce::String (juce::roundToInt (d.inputHz)) + " Hz" : juce::String ("-"));
        s << "   OUT " << juce::roundToInt (d.pitchHz) << " Hz "
          << juce::MidiMessage::getMidiNoteName (juce::roundToInt (69.0 + 12.0 * std::log2 (juce::jmax (1.0f, d.pitchHz) / 440.0)), true, true, 4);
    }
    s << "   LEVEL " << juce::roundToInt (juce::Decibels::gainToDecibels (d.level, -90.0f)) << " dB";
    info = s;
    repaint();
}

void FormantView::paint (juce::Graphics& g)
{
    using namespace retro;
    g.fillAll (paper);
    g.setColour (ink);
    g.setFont (font (11.0f));
    g.drawText (info, 0, 0, getWidth() - 160, infoHeight - 2, juce::Justification::centredLeft, true);
    const juce::String axis = "0 - " + juce::String (shownRate / 2000.0, shownRate > 10000.0 ? 1 : 0) + " kHz";
    g.drawText (axis, getWidth() - 160, 0, 160, infoHeight - 2, juce::Justification::centredRight, false);

    const auto sa = specArea();
    g.drawImageAt (spec, sa.getX(), sa.getY());
    g.drawRect (sa.expanded (1), 1);

    // current envelope as a profile, same frequency axis
    const auto pa = profileArea();
    g.drawRect (pa.expanded (1), 1);
    if (! profile.empty() && last.gain > 0.0f)
    {
        const int h = (int) profile.size();
        juce::Path p;
        for (int y = 0; y < pa.getHeight(); ++y)
        {
            const int row = juce::jlimit (0, h - 1, (pa.getHeight() - 1 - y) * h / juce::jmax (1, pa.getHeight()));
            const float x = (float) pa.getX() + profile[(size_t) row] * (float) (pa.getWidth() - 1);
            if (y == 0) p.startNewSubPath (x, (float) (pa.getY() + y));
            else p.lineTo (x, (float) (pa.getY() + y));
        }
        g.strokePath (p, juce::PathStrokeType (1.5f));
    }

    // freeze loop: one box per slot, the playing one filled
    if (last.frozen)
    {
        auto band = pa.withHeight (14).translated (0, 2).reduced (3, 0);
        g.setColour (ink);
        g.fillRect (band.removeFromLeft (52));
        g.setColour (paper);
        g.setFont (font (10.0f));
        g.drawText ("FROZEN", band.translated (-52, 0).withWidth (52), juce::Justification::centred, false);
        g.setColour (ink);
        const int slots = juce::jmax (1, last.freezeSlots);
        band.removeFromLeft (4);
        if (slots <= 16)
        {
            const float bw = (float) band.getWidth() / (float) slots;
            for (int s = 0; s < slots; ++s)
            {
                auto box = juce::Rectangle<float> ((float) band.getX() + s * bw + 1, (float) band.getY() + 2, bw - 2, 10.0f);
                if (s == last.freezeSlot) g.fillRect (box);
                else g.drawRect (box, 1.0f);
            }
        }
        else
        {
            g.drawRect (band.withTrimmedTop (2).withHeight (10), 1);
            g.fillRect (band.withTrimmedTop (2).withHeight (10).withWidth (band.getWidth() * (last.freezeSlot + 1) / slots));
        }
    }
}

// ---- editor ---------------------------------------------------------------------------

template <typename T, typename... Args>
T& SqrtSpeakEditor::make (Args&&... args)
{
    auto c = std::make_unique<T> (std::forward<Args> (args)...);
    auto& ref = *c;
    content.addAndMakeVisible (ref);
    owned.push_back (std::move (c));
    return ref;
}

juce::RangedAudioParameter& SqrtSpeakEditor::param (const char* id) { return *proc.apvts.getParameter (id); }
ValueBox& SqrtSpeakEditor::knob (const char* id, const char* label) { return make<ValueBox> (param (id), label); }
ChoiceBox& SqrtSpeakEditor::choice (const char* id, const char* label) { return make<ChoiceBox> (param (id), label); }

SqrtSpeakEditor::SqrtSpeakEditor (SqrtSpeakProcessor& p) : AudioProcessorEditor (p), proc (p)
{
    setLookAndFeel (&lookAndFeel);
    addAndMakeVisible (content);
    content.setBounds (0, 0, designWidth, designHeight);

    programBox = &make<ChoiceBox> ("PROGRAM", proc.getProgramName (proc.getCurrentProgram()), SqrtSpeakProcessor::programNames(),
                                   [this] (int i) { proc.setCurrentProgram (i); });

    talkPanel = &make<Panel> ("Talk");
    view = &make<FormantView> (proc);

    auto& voicePanel = make<Panel> ("Voice");
    auto& model = choice ("model", "MODEL");
    model.setTooltip ("Speak&Spell: the TMC0281 chip of the 1979 Speak & Spell, emulated bit for bit (real ROM tables, chirp, 8-bit output). LPC-10: 8 kHz, unquantised. Hi-Fi: 22 kHz, 24 poles, a clean vocoder.");
    auto& wave = choice ("wave", "WAVE");
    wave.setTooltip ("Voiced excitation: Chirp (the TI chip's buzzy chirp), Pulse (flat impulse train), Saw (classic vocoder carrier)");
    auto& noise = knob ("noise", "NOISE");
    noise.setTooltip ("0 = natural (noise only on consonants). Up = breath, 100% whispers. Down = consonants buzz too.");

    auto& pitchPanel = make<Panel> ("Pitch");
    auto& source = choice ("source", "SOURCE");
    source.setTooltip ("Track: the oscillator follows the pitch of the input. MIDI: notes you play set the pitch (chords too).");
    auto& pitch = knob ("pitch", "PITCH");
    pitch.setTooltip ("Transpose in semitones");
    auto& tracking = knob ("tracking", "TRACKING");
    tracking.setTooltip ("How much of the input's intonation is kept. 0 = monotone robot (C3 + PITCH in Track mode, the note in MIDI mode).");
    auto& detune = knob ("detune", "DETUNE");
    detune.setTooltip ("A second oscillator per voice, detuned up and down by half this amount");
    bendBox = &knob ("bend", "BEND");
    bendBox->setTooltip ("Pitch wheel range (MIDI mode)");

    auto& framePanel = make<Panel> ("Frames");
    rateBox = &knob ("rate", "RATE");
    rateBox->setTooltip ("How often the voice is analysed, in frames per second. The chip used 40. Low = steppy and robotic.");
    auto& sync = choice ("sync", "SYNC");
    sync.setTooltip ("Lock the frames to the song tempo instead of RATE");
    auto& smooth = knob ("smooth", "SMOOTH");
    smooth.setTooltip ("0 = each frame jumps (sample & hold). 100% = glides over the whole frame.");
    auto& gate = knob ("gate", "GATE");
    gate.setTooltip ("Frames quieter than this are silent");

    freezePanel = &make<Panel> ("Freeze");
    auto& freeze = make<RetroButton> ("FREEZE", true);
    freeze.bindToggle (param ("freeze"));
    freeze.setTooltip ("Freezes the formants (the vowel). Pitch and volume keep following.");
    auto& flen = choice ("flen", "LENGTH");
    flen.setTooltip ("Hold: one frame. Otherwise the last 1/16 to 2 bars of formants loop in time with the song.");

    auto& outPanel = make<Panel> ("Output");
    auto& mix = knob ("mix", "MIX");
    auto& out = knob ("out", "OUTPUT");

    row1 = { { &voicePanel, { { &model, 1.35f, true }, { &wave, 1.1f, true }, { &noise } } },
             { &pitchPanel, { { &source, 1.1f, true }, { &pitch }, { &tracking }, { &detune }, { bendBox } } } };
    row2 = { { &framePanel, { { rateBox }, { &sync, 1.1f, true }, { &smooth }, { &gate } } },
             { freezePanel, { { &freeze, 1.2f }, { &flen, 1.1f, true } } },
             { &outPanel, { { &mix }, { &out } } } };

    talkPanel->toBack();
    for (auto& c : owned)
        if (dynamic_cast<Panel*> (c.get()) != nullptr) c->toBack();

    tooltips = std::make_unique<juce::TooltipWindow> (&content, 700);

    setResizable (true, true);
    setResizeLimits (designWidth * 6 / 10, designHeight * 6 / 10, designWidth * 2, designHeight * 2);
    if (auto* c = getConstrainer()) c->setFixedAspectRatio ((double) designWidth / (double) designHeight);
    setSize (designWidth, designHeight);

    // layout at design size
    programBox->setBounds (margin, titleBarHeight + 5, 210, ChoiceBox::preferredHeight);
    talkPanel->setBounds (margin, topBarBottom + 6, designWidth - 2 * margin, 196);
    view->setBounds (talkPanel->getBounds().withTrimmedTop (Panel::headerHeight + 3).reduced (8, 4));
    layoutRow (row1, talkPanel->getBottom() + 8, 98);
    layoutRow (row2, talkPanel->getBottom() + 8 + 98 + 8, 98);

    timerCallback();
    startTimerHz (30);
}

SqrtSpeakEditor::~SqrtSpeakEditor()
{
    stopTimer();
    tooltips.reset();
    setLookAndFeel (nullptr);
}

void SqrtSpeakEditor::paint (juce::Graphics& g) { g.fillAll (retro::paper); }

void SqrtSpeakEditor::resized()
{
    content.setTransform (juce::AffineTransform::scale ((float) getWidth() / (float) designWidth));
}

void SqrtSpeakEditor::layoutRow (std::vector<PanelRow>& row, int y, int height)
{
    constexpr int pad = 7;
    float totalUnits = 0.0f;
    for (auto& pr : row)
        for (auto& item : pr.items) totalUnits += item.units;

    const int panels = (int) row.size();
    const float unit = (float) (designWidth - 2 * margin - gap * (panels - 1) - 2 * pad * panels) / totalUnits;

    float x = (float) margin;
    for (int i = 0; i < panels; ++i)
    {
        auto& pr = row[(size_t) i];
        float units = 0.0f;
        for (auto& item : pr.items) units += item.units;
        int w = juce::roundToInt (units * unit) + 2 * pad;
        if (i == panels - 1) w = designWidth - margin - juce::roundToInt (x);
        pr.panel->setBounds (juce::roundToInt (x), y, w, height);

        const int top = y + Panel::headerHeight + 2;
        const int inner = height - Panel::headerHeight - 2 - 4;
        float cx = x + (float) pad;
        for (auto& item : pr.items)
        {
            const int iw = juce::roundToInt (item.units * unit);
            const int ix = juce::roundToInt (cx);
            if (dynamic_cast<RetroButton*> (item.comp) != nullptr)
                item.comp->setBounds (ix + 4, top + (inner - 30) / 2 + 4, iw - 12, 30);
            else if (item.choice)
                item.comp->setBounds (ix + 2, top + (inner - ChoiceBox::preferredHeight) / 2, iw - 6, ChoiceBox::preferredHeight);
            else
                item.comp->setBounds (ix, top + (inner - ValueBox::preferredHeight) / 2, iw, ValueBox::preferredHeight);
            cx += (float) iw;
        }
        x += (float) w + (float) gap;
    }
}

void SqrtSpeakEditor::timerCallback()
{
    view->tick();

    const bool midi = proc.paramValue ("source") > 0.5f;
    const bool synced = proc.paramValue ("sync") > 0.5f;
    rateBox->setAlpha (synced ? 0.4f : 1.0f);
    bendBox->setAlpha (midi ? 1.0f : 0.4f);
    freezePanel->setInverted (proc.paramValue ("freeze") > 0.5f);

    if (proc.getCurrentProgram() != shownProgram)
    {
        shownProgram = proc.getCurrentProgram();
        programBox->setPlaceholder (proc.getProgramName (shownProgram));
    }

    juce::String s;
    const int model = (int) proc.paramValue ("model");
    s << (model == 0 ? "TMC0281 chip (Speak & Spell 1979), 8 kHz, 10 poles" : model == 1 ? "LPC-10-style codec, 8 kHz, 10 poles" : "Hi-Fi codec, 22 kHz, 24 poles");
    if (midi) s << (proc.midiNotesHeld() ? "   MIDI: playing" : "   MIDI: play notes to hear vowels");
    if (s != status)
    {
        status = s;
        content.repaint (0, titleBarHeight, designWidth, topBarBottom - titleBarHeight);
    }
}

void SqrtSpeakEditor::Content::paint (juce::Graphics& g)
{
    using namespace retro;
    const auto all = getLocalBounds();
    g.fillAll (paper);
    g.setColour (ink);
    g.drawRect (all, 1);

    auto title = all.withHeight (titleBarHeight);
    stripes (g, title.reduced (3, 4).withTrimmedTop (1));
    g.fillRect (0, titleBarHeight, all.getWidth(), 1);
    g.setFont (font (12.0f));
    const int tw = juce::GlyphArrangement::getStringWidthInt (font (12.0f), productTitle) + 20;
    auto titleBox = juce::Rectangle<int> (tw, titleBarHeight - 2).withCentre ({ all.getCentreX(), titleBarHeight / 2 });
    g.setColour (paper);
    g.fillRect (titleBox);
    g.setColour (ink);
    g.drawText (productTitle, titleBox, juce::Justification::centred, false);

    g.fillRect (0, topBarBottom, all.getWidth(), 1);
    g.setFont (font (12.0f));
    const auto info = juce::Rectangle<int> (240, titleBarHeight + 18, all.getWidth() - 250 - margin, 18);
    g.drawText (owner.status, info, juce::Justification::centredLeft, true);
    g.drawText ("@square_____root", info, juce::Justification::centredRight, false);
}
