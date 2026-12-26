#include "DeckEngine.h"
using namespace juce;

static String clockText (double s) { return String::formatted ("%02d:%02d", (int) s / 60, (int) s % 60); }

struct DeckView : Component, FileDragAndDropTarget, ChangeListener
{
    DeckEngine engine;
    AudioFormatManager& formats;
    AudioThumbnailCache cache { 4 };
    AudioThumbnail wave;
    TextButton load { "Load" }, play { "Play/Pause" }, cue { "Cue" };
    Slider pitch, volume;
    Label title, time;
    std::unique_ptr<FileChooser> chooser;
    Rectangle<int> waveArea;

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
        wave.addChangeListener (this);
    }
    void open (const File& f)
    {
        if (! f.existsAsFile()) return;
        if (! engine.load (formats, f)) { title.setText ("Unsupported file", dontSendNotification); return; }
        title.setText (f.getFileNameWithoutExtension(), dontSendNotification);
        wave.setSource (new FileInputSource (f));
    }
    void changeListenerCallback (ChangeBroadcaster*) override { repaint(); }
    bool isInterestedInFileDrag (const StringArray&) override { return true; }
    void filesDropped (const StringArray& files, int, int) override { open (File (files[0])); }
    void tick()
    {
        auto p = engine.transport.getCurrentPosition(), len = engine.transport.getLengthInSeconds();
        time.setText (clockText (p) + "  /  -" + clockText (jmax (0.0, len - p)), dontSendNotification);
        repaint (waveArea);
    }
    void paint (Graphics& g) override
    {
        g.setColour (Colours::black); g.fillRect (waveArea);
        auto len = wave.getTotalLength();
        if (len <= 0) return;
        g.setColour (Colours::deepskyblue); wave.drawChannels (g, waveArea, 0, len, 1.0f);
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
        auto r = getLocalBounds().reduced (8);
        title.setBounds (r.removeFromTop (24)); time.setBounds (r.removeFromTop (24));
        waveArea = r.removeFromTop (100);
        auto row = r.removeFromTop (40);
        for (auto* b : { &load, &play, &cue }) b->setBounds (row.removeFromLeft (getWidth() / 3 - 6).reduced (3));
        pitch.setBounds (r.removeFromTop (40)); volume.setBounds (r.removeFromTop (40));
    }
};

struct MainView : Component, Timer, MidiInputCallback, AsyncUpdater, KeyListener
{
    AudioDeviceManager device;
    AudioFormatManager formats;
    MixerAudioSource mixer;
    AudioSourcePlayer player;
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
    const StringArray actions { "Play 1", "Cue 1", "Pitch 1", "Volume 1", "Play 2", "Cue 2", "Pitch 2", "Volume 2", "Crossfader", "Master" };

    MainView()
    {
        formats.registerBasicFormats();
        a = std::make_unique<DeckView> (formats); b = std::make_unique<DeckView> (formats);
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
        mixer.addInputSource (&a->engine.output, false);
        mixer.addInputSource (&b->engine.output, false);
        player.setSource (&mixer);
        device.initialiseWithDefaultDevices (0, 2);
        device.addAudioCallback (&player);
        device.addMidiInputDeviceCallback ({}, this);
        devices = MidiDeviceListConnection::make ([this] { connectMidi(); });
        connectMidi();
        addKeyListener (this); setWantsKeyboardFocus (true);
        setSize (900, 420); startTimerHz (30);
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
        player.setGain ((float) master.getValue());
        a->tick(); b->tick();
    }
    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (36);
        audio.setBounds (top.removeFromLeft (120).reduced (4));
        target.setBounds (top.removeFromLeft (130).reduced (4));
        learn.setBounds (top.removeFromLeft (110).reduced (4));
        status.setBounds (top);
        auto bottom = r.removeFromBottom (80);
        cross.setBounds (bottom.removeFromTop (40).reduced (150, 4));
        master.setBounds (bottom.reduced (250, 4));
        a->setBounds (r.removeFromLeft (r.getWidth() / 2)); b->setBounds (r);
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
