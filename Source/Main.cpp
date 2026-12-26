#include "DeckEngine.h"
#include "Library.h"
using namespace juce;

static String clockText (double s) { return String::formatted ("%02d:%02d", (int) s / 60, (int) s % 60); }

struct JogWheel : Component
{
    DeckEngine* engine = nullptr;
    Colour accent;
    float last = 0;
    float angle (const MouseEvent& e) { return std::atan2 (e.position.x - getWidth() * 0.5f, getHeight() * 0.5f - e.position.y); }
    void mouseDown (const MouseEvent& e) override { last = angle (e); }
    void mouseDrag (const MouseEvent& e) override
    {
        const float now = angle (e), pi = MathConstants<float>::pi;
        float d = now - last; last = now;
        if (d > pi) d -= 2 * pi; else if (d < -pi) d += 2 * pi;
        engine->transport.setPosition (jlimit (0.0, engine->transport.getLengthInSeconds(),
                                               engine->transport.getCurrentPosition() + d / (2 * pi) * 1.8));
    }
    void paint (Graphics& g) override
    {
        auto size = (float) jmin (getWidth(), getHeight()) - 8.0f;
        auto r = getLocalBounds().toFloat().withSizeKeepingCentre (size, size);
        g.setColour (Colour (0xff25272c)); g.fillEllipse (r);
        g.setColour (Colour (0xff55585f)); g.drawEllipse (r, 3.0f);
        auto c = r.getCentre();
        const float a = (float) (engine->transport.getCurrentPosition() / 1.8 * MathConstants<double>::twoPi);
        g.setColour (accent);
        g.drawLine ({ c, c.getPointOnCircumference (size * 0.47f, a) }, 6.0f);
        g.fillEllipse (r.withSizeKeepingCentre (size * 0.22f, size * 0.22f));
    }
};

struct DeckView : Component, FileDragAndDropTarget, ChangeListener
{
    DeckEngine engine;
    AudioFormatManager& formats;
    AudioThumbnailCache cache { 4 };
    AudioThumbnail wave;
    TextButton load { "Load" }, play { "Play/Pause" }, cue { "Cue" };
    Slider pitch, volume;
    Label title, time;
    Slider knob[5];
    Label knobName[5];
    float level = 0;
    Rectangle<int> meter;
    Colour accent { Colours::deepskyblue };
    std::unique_ptr<FileChooser> chooser;
    Rectangle<int> waveArea;
    JogWheel jog;
    std::function<void (File, double)> onLoaded;
    Slider fx[3];
    Label fxName[3];
    TextButton hotPad[4], loopPad[9];
    TextButton sync { "Sync" };
    DeckView* other = nullptr;
    bool isRight = false;

    DeckView (AudioFormatManager& f) : formats (f), wave (512, f, cache)
    {
        for (Component* c : std::initializer_list<Component*> { &load, &play, &cue, &pitch, &volume, &title, &time })
            addAndMakeVisible (c);
        pitch.setRange (-8, 8, 0.01);  pitch.setValue (0);  pitch.setTextValueSuffix (" % pitch");
        pitch.setDoubleClickReturnValue (true, 0);
        volume.setRange (0, 1, 0.001); volume.setValue (0.8); volume.setTextValueSuffix (" vol");
        title.setText ("Drop a track here", dontSendNotification);
        pitch.onValueChange = [this] { engine.output.setResamplingRatio (1.0 + pitch.getValue() / 100.0); };
        play.onClick = [this] { engine.playPause(); };
        cue.onClick  = [this] { engine.pressCue(); };
        load.onClick = [this] {
            chooser = std::make_unique<FileChooser> ("Choose a track", File(), formats.getWildcardForAllFormats());
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles,
                                  [this] (const FileChooser& c) { open (c.getResult()); });
        };
        const char* names[] { "GAIN", "HIGH", "MID", "LOW", "FILTER" };
        for (int i = 0; i < 5; ++i)
        {
            auto& k = knob[i];
            k.setSliderStyle (Slider::RotaryVerticalDrag);
            k.setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
            if (i == 4) k.setRange (-1.0, 1.0, 0.01); else if (i == 0) k.setRange (-12.0, 12.0, 0.1); else k.setRange (-26.0, 6.0, 0.1);
            k.setValue (0.0); k.setDoubleClickReturnValue (true, 0.0);
            knobName[i].setText (names[i], dontSendNotification);
            knobName[i].setJustificationType (Justification::centred);
            addAndMakeVisible (k); addAndMakeVisible (knobName[i]);
        }
        for (int i = 0; i < 4; ++i)
        {
            hotPad[i].setButtonText ("HOT " + String (i + 1));
            hotPad[i].onClick = [this, i] {
                if (ModifierKeys::currentModifiers.isShiftDown()) engine.hot[i] = -1; else engine.hotCue (i);
            };
            addAndMakeVisible (hotPad[i]);
        }
        const char* loops[] { "IN", "OUT", "1/2", "x2", "EXIT", "1", "2", "4", "8" };
        for (int i = 0; i < 9; ++i) { loopPad[i].setButtonText (loops[i]); addAndMakeVisible (loopPad[i]); }
        loopPad[0].onClick = [this] { engine.setIn(); };
        loopPad[1].onClick = [this] { engine.setOut(); };
        loopPad[2].onClick = [this] { engine.scaleLoop (0.5); };
        loopPad[3].onClick = [this] { engine.scaleLoop (2.0); };
        loopPad[4].onClick = [this] { engine.exitLoop(); };
        for (int i = 0; i < 4; ++i) loopPad[5 + i].onClick = [this, i] { engine.beatLoop (1 << i); };
        addAndMakeVisible (sync); sync.onClick = [this] { syncToOther(); };
        const char* fxNames[] { "ECHO", "REVERB", "FLANGER" };
        for (int i = 0; i < 3; ++i)
        {
            fx[i].setRange (0.0, 0.8, 0.01); fx[i].setTextBoxStyle (Slider::NoTextBox, false, 0, 0);
            fx[i].setDoubleClickReturnValue (true, 0.0);
            fxName[i].setText (fxNames[i], dontSendNotification);
            addAndMakeVisible (fx[i]); addAndMakeVisible (fxName[i]);
        }
        jog.engine = &engine; addAndMakeVisible (jog);
        for (auto* v : { &pitch, &volume })
        {
            v->setSliderStyle (Slider::LinearVertical);
            v->setTextBoxStyle (Slider::TextBoxBelow, false, 62, 18);
        }
        pitch.setTextValueSuffix ("%"); volume.setTextValueSuffix ("");
        wave.addChangeListener (this);
    }
    void syncToOther()
    {
        auto& o = other->engine;
        if (engine.beat.bpm <= 0 || o.beat.bpm <= 0) return;
        double ratio = o.beat.bpm * (1.0 + other->pitch.getValue() / 100.0) / engine.beat.bpm;
        if (ratio > 1.5) ratio /= 2; else if (ratio < 0.67) ratio *= 2;
        if (std::abs (ratio - 1.0) > 0.08) { title.setText ("Tempo too different to sync", dontSendNotification); return; }
        pitch.setValue ((ratio - 1.0) * 100.0);
        if (! (o.transport.isPlaying() && engine.transport.isPlaying())) return;
        auto phase = [] (DeckEngine& e) { return (e.transport.getCurrentPosition() - e.beat.first) * e.beat.bpm / 60.0; };
        double d = phase (o) - phase (engine);
        d -= std::round (d);
        engine.transport.setPosition (jmax (0.0, engine.transport.getCurrentPosition() + d * 60.0 / engine.beat.bpm));
    }
    void open (const File& f)
    {
        if (! f.existsAsFile()) return;
        if (! engine.load (formats, f)) { title.setText ("Unsupported file", dontSendNotification); return; }
        title.setText (f.getFileNameWithoutExtension(), dontSendNotification);
        wave.setSource (new FileInputSource (f));
        if (onLoaded) onLoaded (f, engine.beat.bpm);
    }
    void changeListenerCallback (ChangeBroadcaster*) override { repaint(); }
    bool isInterestedInFileDrag (const StringArray&) override { return true; }
    void filesDropped (const StringArray& files, int, int) override { open (File (files[0])); }
    void tick()
    {
        auto p = engine.transport.getCurrentPosition(), len = engine.transport.getLengthInSeconds();
        time.setText (clockText (p) + "  /  -" + clockText (jmax (0.0, len - p))
                      + "    " + String (engine.beat.bpm * (1.0 + pitch.getValue() / 100.0), 1) + " BPM", dontSendNotification);
        engine.strip.echo = (float) fx[0].getValue();
        engine.strip.reverb = (float) fx[1].getValue();
        engine.strip.flanger = (float) fx[2].getValue();
        if (engine.beat.bpm > 0) engine.strip.echoSeconds = (float) (30.0 / engine.beat.bpm);
        engine.strip.gain = Decibels::decibelsToGain ((float) knob[0].getValue());
        engine.strip.set ((float) knob[3].getValue(), (float) knob[2].getValue(), (float) knob[1].getValue(), knob[4].getValue());
        level = jmax (engine.transport.isPlaying() ? engine.strip.peak.load() : 0.0f, level * 0.85f);
        for (int i = 0; i < 4; ++i)
            hotPad[i].setColour (TextButton::buttonColourId, engine.hot[i] < 0 ? Colour (0xff2b2e33) : accent.darker());
        loopPad[1].setColour (TextButton::buttonColourId,
                              engine.reader && engine.reader->loopEnd > 0 ? accent.darker() : Colour (0xff2b2e33));
        repaint (waveArea); repaint (meter); jog.repaint();
    }
    void paint (Graphics& g) override
    {
        g.setColour (Colours::black); g.fillRect (waveArea); g.fillRect (meter);
        g.setColour (level >= 1.0f ? Colours::yellow : accent);
        g.fillRect (meter.withWidth ((int) (meter.getWidth() * jmin (1.0f, level))));
        auto len = wave.getTotalLength();
        if (len <= 0) return;
        g.setColour (accent); wave.drawChannels (g, waveArea, 0, len, 1.0f);
        auto x = [&] (double s) { return waveArea.getX() + (int) (s / len * waveArea.getWidth()); };
        g.setColour (Colours::orange); g.fillRect (x (engine.cue), waveArea.getY(), 2, waveArea.getHeight());
        g.setColour (Colours::white);  g.fillRect (x (engine.transport.getCurrentPosition()), waveArea.getY(), 2, waveArea.getHeight());
    }
    void mouseDown (const MouseEvent& e) override
    {
        if (waveArea.contains (e.getPosition()))
            engine.transport.setPosition ((e.x - waveArea.getX()) / (double) waveArea.getWidth() * engine.transport.getLengthInSeconds());
    }
    void resized() override
    {
        auto r = getLocalBounds().reduced (6);
        auto side = [this, &r] (int w) { return isRight ? r.removeFromLeft (w) : r.removeFromRight (w); };
        auto knobs = side (64);
        const int h = knobs.getHeight() / 5;
        for (int i = 0; i < 5; ++i)
        {
            auto cell = knobs.removeFromTop (h);
            knobName[i].setBounds (cell.removeFromBottom (14)); knob[i].setBounds (cell);
        }
        volume.setBounds (side (60));
        title.setBounds (r.removeFromTop (22)); time.setBounds (r.removeFromTop (20));
        waveArea = r.removeFromTop (48);
        meter = r.removeFromTop (8);
        auto row = r.removeFromBottom (36);
        const int w = row.getWidth() / 4;
        for (auto* b : { &cue, &play, &sync, &load }) b->setBounds (row.removeFromLeft (w).reduced (3));
        auto loopRow = r.removeFromBottom (30), hotRow = r.removeFromBottom (30);
        const int lw = loopRow.getWidth() / 9, hw = hotRow.getWidth() / 4;
        for (auto& p : loopPad) p.setBounds (loopRow.removeFromLeft (lw).reduced (2));
        for (auto& p : hotPad)  p.setBounds (hotRow.removeFromLeft (hw).reduced (2));
        auto fxRow = r.removeFromBottom (24);
        const int fw = fxRow.getWidth() / 3;
        for (int i = 0; i < 3; ++i)
        {
            auto cell = fxRow.removeFromLeft (fw);
            fxName[i].setBounds (cell.removeFromLeft (64)); fx[i].setBounds (cell);
        }
        pitch.setBounds (side (60));
        jog.setBounds (r);
    }
};

struct ScrollingWaves : Component
{
    DeckView* decks[2] {};
    double span = 8.0;
    void mouseWheelMove (const MouseEvent&, const MouseWheelDetails& w) override
    {
        span = jlimit (2.0, 32.0, span * (w.deltaY > 0 ? 0.8 : 1.25));
    }
    void paint (Graphics& g) override
    {
        g.fillAll (Colours::black);
        auto r = getLocalBounds();
        for (int i = 0; i < 2; ++i)
        {
            auto lane = r.removeFromTop (i == 0 ? getHeight() / 2 : r.getHeight()).reduced (0, 3);
            auto& d = *decks[i];
            const double len = d.wave.getTotalLength(), from = d.engine.transport.getCurrentPosition() - span / 2;
            const double s0 = jmax (0.0, from), s1 = jmin (len, from + span);
            if (s1 <= s0) continue;
            const int x0 = (int) ((s0 - from) / span * getWidth()), x1 = (int) ((s1 - from) / span * getWidth());
            if (d.engine.beat.bpm > 0)
            {
                const double step = 60.0 / d.engine.beat.bpm;
                g.setColour (Colour (0xff44474e));
                for (double t = d.engine.beat.first + std::ceil ((s0 - d.engine.beat.first) / step) * step; t < s1; t += step)
                    g.fillRect ((int) ((t - from) / span * getWidth()), lane.getY(), 1, lane.getHeight());
            }
            g.setColour (d.accent);
            d.wave.drawChannels (g, lane.withX (x0).withWidth (x1 - x0), s0, s1, 1.0f);
            g.setColour (Colours::orange);
            g.fillRect ((int) ((d.engine.cue - from) / span * getWidth()), lane.getY(), 2, lane.getHeight());
        }
        g.setColour (Colours::white); g.fillRect (getWidth() / 2, 0, 2, getHeight());
    }
};

// master stage: applies master volume, then records exactly what you hear
struct Recorder : AudioSource
{
    AudioSource& input;
    TimeSliceThread thread { "recorder" };
    CriticalSection lock;
    std::unique_ptr<AudioFormatWriter::ThreadedWriter> writer;
    std::atomic<float> gain { 0.8f };
    double rate = 44100;
    Recorder (AudioSource& in) : input (in) { thread.startThread(); }
    void prepareToPlay (int n, double sr) override { stop(); rate = sr; input.prepareToPlay (n, sr); }
    void releaseResources() override { stop(); input.releaseResources(); }
    void getNextAudioBlock (const AudioSourceChannelInfo& info) override
    {
        input.getNextAudioBlock (info);
        info.buffer->applyGain (info.startSample, info.numSamples, gain);
        const ScopedLock l (lock);
        if (writer != nullptr && info.buffer->getNumChannels() >= 2)
        {
            const float* d[] { info.buffer->getReadPointer (0, info.startSample), info.buffer->getReadPointer (1, info.startSample) };
            writer->write (d, info.numSamples);
        }
    }
    bool start (const File& f)
    {
        std::unique_ptr<FileOutputStream> out (f.createOutputStream());
        if (out == nullptr) return false;
        WavAudioFormat wav;
        auto* w = wav.createWriterFor (out.get(), rate, 2, 16, {}, 0);
        if (w == nullptr) return false;
        out.release();
        const ScopedLock l (lock);
        writer = std::make_unique<AudioFormatWriter::ThreadedWriter> (w, thread, 65536);
        return true;
    }
    void stop() { const ScopedLock l (lock); writer.reset(); }
};

struct Queue : ListBoxModel
{
    Array<File> files;
    ListBox box { "Automix", this };
    int getNumRows() override { return files.size(); }
    void paintListBoxItem (int row, Graphics& g, int w, int h, bool) override
    {
        g.setColour (Colours::white);
        g.drawText (String (row + 1) + ".  " + files[row].getFileNameWithoutExtension(), 6, 0, w - 6, h, Justification::centredLeft);
    }
    void listBoxItemDoubleClicked (int row, const MouseEvent&) override { files.remove (row); box.updateContent(); }
};

struct MainView : Component, Timer, MidiInputCallback, AsyncUpdater, KeyListener
{
    AudioDeviceManager device;
    AudioFormatManager formats;
    MixerAudioSource mixer;
    AudioSourcePlayer player;
    Recorder recorder { mixer };
    Queue queue;
    TextButton addMix { "Add to Automix" }, autoMix { "Automix" }, rec { "Record" };
    DeckView* incoming = nullptr;
    double fadeStart = 0;
    void stepAutomix()
    {
        if (! autoMix.getToggleState()) { incoming = nullptr; return; }
        const bool onA = a->engine.transport.isPlaying(), onB = b->engine.transport.isPlaying();
        if (incoming != nullptr)
        {
            const double t = jlimit (0.0, 1.0, (Time::getMillisecondCounterHiRes() - fadeStart) / 8000.0);
            const bool toRight = incoming == b.get();
            cross.setValue (toRight ? t : 1.0 - t);
            if (t >= 1.0) { incoming->other->engine.transport.stop(); incoming = nullptr; }
            return;
        }
        if (queue.files.isEmpty()) return;
        DeckView* next = nullptr;
        if (! onA && ! onB) { next = a.get(); cross.setValue (0.0); }
        else if (onA != onB)
        {
            auto& t = (onA ? a : b)->engine.transport;
            if (t.getLengthInSeconds() - t.getCurrentPosition() > 10.0) return;
            next = onA ? b.get() : a.get();
        }
        if (next == nullptr) return;
        next->open (queue.files.removeAndReturn (0)); queue.box.updateContent();
        if (next->engine.reader == nullptr) return;
        next->engine.transport.setPosition (0); next->engine.playPause();
        if (onA || onB) { incoming = next; fadeStart = Time::getMillisecondCounterHiRes(); }
    }
    std::unique_ptr<DeckView> a, b;
    Slider cross, master;
    ComboBox target;
    TextButton learn { "MIDI Learn" }, audio { "Audio settings" };
    Label status;
    CriticalSection midiLock;
    Array<MidiMessage> pending;
    std::unique_ptr<PropertiesFile> mapping;
    MidiDeviceListConnection devices;
    bool learning = false;
    ScrollingWaves scroll;
    Library library { formats };
    TextButton saveList { "Save playlist" }, openList { "Open playlist" };
    std::unique_ptr<FileChooser> listChooser;
    TextButton toA { "Load to A" }, toB { "Load to B" };
    const StringArray actions { "Play 1", "Cue 1", "Pitch 1", "Volume 1", "Play 2", "Cue 2", "Pitch 2", "Volume 2", "Crossfader", "Master" };

    MainView()
    {
        formats.registerBasicFormats();
        a = std::make_unique<DeckView> (formats); b = std::make_unique<DeckView> (formats);
        b->accent = Colours::red; b->isRight = true;
        for (auto* d : { a.get(), b.get() })
            for (auto& k : d->knob)
            {
                k.setColour (Slider::rotarySliderFillColourId, d->accent);
                k.setColour (Slider::rotarySliderOutlineColourId, Colour (0xff6a6e76));
            }
        a->other = b.get(); b->other = a.get();
        a->jog.accent = a->accent; b->jog.accent = b->accent;
        scroll.decks[0] = a.get(); scroll.decks[1] = b.get();
        addAndMakeVisible (scroll); addAndMakeVisible (library);
        addAndMakeVisible (saveList); addAndMakeVisible (openList);
        addAndMakeVisible (toA); addAndMakeVisible (toB);
        library.onOpen = [this] (File f) { (a->engine.transport.isPlaying() ? *b : *a).open (f); };
        for (auto* d : { a.get(), b.get() }) d->onLoaded = [this] (File f, double bpm) { library.setBpm (f, bpm); };
        saveList.onClick = [this] {
            listChooser = std::make_unique<FileChooser> ("Save playlist", File::getSpecialLocation (File::userMusicDirectory), "*.m3u");
            listChooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::canSelectFiles
                                      | FileBrowserComponent::warnAboutOverwriting, [this] (const FileChooser& c) {
                if (c.getResult() == File()) return;
                String text;
                for (auto& f : queue.files) text << f.getFullPathName() << newLine;
                c.getResult().withFileExtension ("m3u").replaceWithText (text);
            });
        };
        openList.onClick = [this] {
            listChooser = std::make_unique<FileChooser> ("Open playlist", File::getSpecialLocation (File::userMusicDirectory), "*.m3u");
            listChooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectFiles, [this] (const FileChooser& c) {
                if (! c.getResult().existsAsFile()) return;
                StringArray lines; c.getResult().readLines (lines);
                queue.files.clear();
                for (auto& line : lines)
                    if (File::isAbsolutePath (line) && File (line).existsAsFile()) queue.files.add (File (line));
                queue.box.updateContent();
            });
        };
        addAndMakeVisible (queue.box); addAndMakeVisible (addMix); addAndMakeVisible (autoMix); addAndMakeVisible (rec);
        autoMix.setClickingTogglesState (true);
        autoMix.setColour (TextButton::buttonOnColourId, Colours::green);
        addMix.onClick = [this] {
            auto f = library.selected();
            if (f.existsAsFile()) { queue.files.add (f); queue.box.updateContent(); }
        };
        rec.onClick = [this] {
            if (recorder.writer != nullptr) { recorder.stop(); return; }
            auto f = File::getSpecialLocation (File::userMusicDirectory)
                         .getNonexistentChildFile ("OpenDeck-mix", ".wav");
            status.setText (recorder.start (f) ? "Recording to " + f.getFullPathName() : String ("Cannot record"), dontSendNotification);
        };
        toA.onClick = [this] { a->open (library.selected()); };
        toB.onClick = [this] { b->open (library.selected()); };
        for (Component* c : std::initializer_list<Component*> { a.get(), b.get(), &cross, &master, &target, &learn, &audio, &status })
            addAndMakeVisible (c);
        cross.setRange (0, 1, 0.001); cross.setValue (0.5); cross.setTextValueSuffix (" A-B");
        master.setRange (0, 1, 0.001); master.setValue (0.8); master.setTextValueSuffix (" master");
        target.addItemList (actions, 1); target.setSelectedId (1);
        learn.onClick = [this] { learning = true; status.setText ("Move a control...", dontSendNotification); };
        audio.onClick = [this] {
            auto* s = new AudioDeviceSelectorComponent (device, 0, 0, 2, 2, false, false, true, false);
            s->setSize (500, 400);
            DialogWindow::LaunchOptions o; o.content.setOwned (s); o.dialogTitle = "Audio"; o.launchAsync();
        };
        PropertiesFile::Options o; o.applicationName = "OpenDeck"; o.filenameSuffix = ".settings"; o.osxLibrarySubFolder = "Application Support";
        mapping = std::make_unique<PropertiesFile> (o);
        mixer.addInputSource (&a->engine.strip, false);
        mixer.addInputSource (&b->engine.strip, false);
        player.setSource (&recorder);
        device.initialiseWithDefaultDevices (0, 2);
        device.addAudioCallback (&player);
        device.addMidiInputDeviceCallback ({}, this);
        devices = MidiDeviceListConnection::make ([this] { connectMidi(); });
        connectMidi();
        addKeyListener (this); setWantsKeyboardFocus (true);
        setSize (1280, 840); startTimerHz (30);
    }
    ~MainView() override
    {
        device.removeMidiInputDeviceCallback ({}, this);
        device.removeAudioCallback (&player);
        player.setSource (nullptr);
        mixer.removeAllInputs();
        cancelPendingUpdate();
    }
    void connectMidi()
    {
        String names;
        for (auto& d : MidiInput::getAvailableDevices())
        {
            device.setMidiInputDeviceEnabled (d.identifier, false);
            device.setMidiInputDeviceEnabled (d.identifier, true);
            names << d.name << "  ";
        }
        status.setText (names.isEmpty() ? "No MIDI controller" : "MIDI: " + names, dontSendNotification);
    }
    void handleIncomingMidiMessage (MidiInput*, const MidiMessage& m) override
    {
        { const ScopedLock l (midiLock); pending.add (m); }
        triggerAsyncUpdate();
    }
    void handleAsyncUpdate() override
    {
        Array<MidiMessage> work;
        { const ScopedLock l (midiLock); work.swapWith (pending); }
        for (auto& m : work) handleMidi (m);
    }
    void handleMidi (const MidiMessage& m)
    {
        auto* d = m.getRawData();
        status.setText ("MIDI in: " + String::toHexString (d, m.getRawDataSize()), dontSendNotification);
        if (! (m.isController() || m.isNoteOnOrOff())) return;
        int type = m.isController() ? 0xB0 : 0x90;
        auto key = String (type) + "-" + String (m.getChannel()) + "-" + String ((int) d[1]);
        if (learning)
        {
            if (m.isNoteOff()) return;
            mapping->setValue (key, target.getText()); mapping->saveIfNeeded();
            learning = false;
            status.setText ("Mapped " + key + " to " + target.getText(), dontSendNotification);
            return;
        }
        apply (mapping->getValue (key), d[2] / 127.0, ! m.isNoteOff() && d[2] > 0);
    }
    void apply (const String& action, double v, bool pressed)
    {
        auto& deck = action.endsWith ("2") ? *b : *a;
        if (action.startsWith ("Play"))        { if (pressed) deck.engine.playPause(); }
        else if (action.startsWith ("Cue"))    { if (pressed) deck.engine.pressCue(); }
        else if (action.startsWith ("Pitch"))  deck.pitch.setValue (v * 16.0 - 8.0);
        else if (action.startsWith ("Volume")) deck.volume.setValue (v);
        else if (action == "Crossfader")       cross.setValue (v);
        else if (action == "Master")           master.setValue (v);
    }
    bool keyPressed (const KeyPress& k, Component*) override
    {
        switch (CharacterFunctions::toUpperCase ((juce_wchar) k.getKeyCode()))
        {
            case 'Q': a->engine.playPause(); return true;
            case 'W': a->engine.pressCue();  return true;
            case 'O': b->engine.playPause(); return true;
            case 'P': b->engine.pressCue();  return true;
            default:  return false;
        }
    }
    void timerCallback() override
    {
        // equal-power crossfade; transport ramps gain changes, so no clicks
        auto angle = cross.getValue() * MathConstants<double>::halfPi;
        a->engine.transport.setGain ((float) (a->volume.getValue() * std::cos (angle)));
        b->engine.transport.setGain ((float) (b->volume.getValue() * std::sin (angle)));
        recorder.gain = (float) master.getValue();
        rec.setButtonText (recorder.writer != nullptr ? "Stop recording" : "Record");
        stepAutomix();
        a->tick(); b->tick(); scroll.repaint();
    }
    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (36);
        audio.setBounds (top.removeFromLeft (120).reduced (4));
        target.setBounds (top.removeFromLeft (130).reduced (4));
        learn.setBounds (top.removeFromLeft (110).reduced (4));
        status.setBounds (top);
        scroll.setBounds (r.removeFromTop (130));
        auto decks = r.removeFromTop (394);
        a->setBounds (decks.removeFromLeft (getWidth() / 2)); b->setBounds (decks);
        auto mix = r.removeFromTop (36);
        toA.setBounds (mix.removeFromLeft (100).reduced (4));
        toB.setBounds (mix.removeFromRight (100).reduced (4));
        master.setBounds (mix.removeFromRight (260).reduced (4));
        cross.setBounds (mix.withSizeKeepingCentre (360, 36));
        auto right = r.removeFromRight (getWidth() / 3).reduced (6);
        auto buttons = right.removeFromTop (30);
        const int w = buttons.getWidth() / 3;
        for (auto* c : { &addMix, &autoMix, &rec }) c->setBounds (buttons.removeFromLeft (w).reduced (2));
        auto lists = right.removeFromBottom (30);
        saveList.setBounds (lists.removeFromLeft (lists.getWidth() / 2).reduced (2)); openList.setBounds (lists.reduced (2));
        queue.box.setBounds (right);
        library.setBounds (r.reduced (6));
    }
};

struct App : JUCEApplication
{
    struct Window : DocumentWindow
    {
        Window() : DocumentWindow ("OpenDeck", Colour (0xff1b1d22), allButtons)
        {
            setUsingNativeTitleBar (true); setContentOwned (new MainView(), true);
            setResizable (true, false); centreWithSize (getWidth(), getHeight()); setVisible (true);
        }
        void closeButtonPressed() override { JUCEApplication::quit(); }
    };
    std::unique_ptr<Window> window;
    const String getApplicationName() override    { return "OpenDeck"; }
    const String getApplicationVersion() override { return "0.1.0"; }
    void initialise (const String&) override { window = std::make_unique<Window>(); }
    void shutdown() override { window = nullptr; }
};
START_JUCE_APPLICATION (App)
