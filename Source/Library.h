#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
using namespace juce;

struct Song { String path, title, artist; double seconds = 0, bpm = 0; };

struct Library : Component, TableListBoxModel
{
    AudioFormatManager& formats;
    std::vector<Song> songs;
    std::vector<int> shown;
    TextEditor search;
    TextButton add { "Add folder" }, remove { "Remove" };
    TableListBox table { "Library", this };
    std::unique_ptr<FileChooser> chooser;
    std::function<void (File)> onOpen;
    int sortColumn = 1; bool forwards = true;
    File store = File::getSpecialLocation (File::userApplicationDataDirectory).getChildFile ("OpenDeck/library.xml");

    Library (AudioFormatManager& f) : formats (f)
    {
        auto& h = table.getHeader();
        h.addColumn ("Title", 1, 340); h.addColumn ("Artist", 2, 200); h.addColumn ("Length", 3, 70); h.addColumn ("BPM", 4, 70);
        search.setTextToShowWhenEmpty ("Search title or artist", Colours::grey);
        search.onTextChange = [this] { refresh(); };
        add.onClick = [this] {
            chooser = std::make_unique<FileChooser> ("Choose a music folder", File::getSpecialLocation (File::userMusicDirectory));
            chooser->launchAsync (FileBrowserComponent::openMode | FileBrowserComponent::canSelectDirectories,
                                  [this] (const FileChooser& c) { scan (c.getResult()); });
        };
        remove.onClick = [this] {
            const int row = table.getSelectedRow();
            if (isPositiveAndBelow (row, (int) shown.size())) { songs.erase (songs.begin() + shown[(size_t) row]); refresh(); save(); }
        };
        for (Component* c : std::initializer_list<Component*> { &search, &add, &remove, &table }) addAndMakeVisible (c);
        if (auto xml = parseXML (store))
            for (auto* e : xml->getChildIterator())
                songs.push_back ({ e->getStringAttribute ("path"), e->getStringAttribute ("title"), e->getStringAttribute ("artist"),
                                   e->getDoubleAttribute ("seconds"), e->getDoubleAttribute ("bpm") });
        refresh();
    }
    void save()
    {
        XmlElement xml ("library");
        for (auto& s : songs)
        {
            auto* e = xml.createNewChildElement ("song");
            e->setAttribute ("path", s.path); e->setAttribute ("title", s.title); e->setAttribute ("artist", s.artist);
            e->setAttribute ("seconds", s.seconds); e->setAttribute ("bpm", s.bpm);
        }
        store.getParentDirectory().createDirectory();
        xml.writeTo (store);
    }
    void scan (const File& folder)
    {
        if (! folder.isDirectory()) return;
        for (auto& f : folder.findChildFiles (File::findFiles, true, "*.mp3;*.wav;*.flac;*.aif;*.aiff;*.ogg"))
        {
            const auto path = f.getFullPathName();
            if (std::any_of (songs.begin(), songs.end(), [&] (const Song& s) { return s.path == path; })) continue;
            std::unique_ptr<AudioFormatReader> r (formats.createReaderFor (f));
            if (r == nullptr) continue;
            const auto name = f.getFileNameWithoutExtension();
            const bool split = name.contains (" - ");    // "Artist - Title"
            songs.push_back ({ path, split ? name.fromFirstOccurrenceOf (" - ", false, false) : name,
                               split ? name.upToFirstOccurrenceOf (" - ", false, false) : String(),
                               r->lengthInSamples / r->sampleRate, 0 });
        }
        refresh(); save();
    }
    void refresh()
    {
        shown.clear();
        const auto q = search.getText();
        for (int i = 0; i < (int) songs.size(); ++i)
            if ((songs[(size_t) i].title + " " + songs[(size_t) i].artist).containsIgnoreCase (q)) shown.push_back (i);
        std::stable_sort (shown.begin(), shown.end(), [this] (int x, int y) {
            const Song& a = songs[(size_t) (forwards ? x : y)];
            const Song& b = songs[(size_t) (forwards ? y : x)];
            if (sortColumn == 2) return a.artist.compareNatural (b.artist) < 0;
            if (sortColumn == 3) return a.seconds < b.seconds;
            if (sortColumn == 4) return a.bpm < b.bpm;
            return a.title.compareNatural (b.title) < 0;
        });
        table.updateContent(); table.repaint();
    }
    void setBpm (const File& f, double bpm)
    {
        for (auto& s : songs)
            if (s.path == f.getFullPathName()) { s.bpm = bpm; save(); table.repaint(); }
    }
    File selected()
    {
        const int row = table.getSelectedRow();
        return isPositiveAndBelow (row, (int) shown.size()) ? File (songs[(size_t) shown[(size_t) row]].path) : File();
    }
    int getNumRows() override { return (int) shown.size(); }
    void paintRowBackground (Graphics& g, int, int, int, bool sel) override { g.fillAll (sel ? Colour (0xff3a5f7a) : Colour (0xff202228)); }
    void paintCell (Graphics& g, int row, int col, int w, int h, bool) override
    {
        if (! isPositiveAndBelow (row, (int) shown.size())) return;
        const auto& s = songs[(size_t) shown[(size_t) row]];
        const String text = col == 1 ? s.title : col == 2 ? s.artist
                          : col == 3 ? String::formatted ("%02d:%02d", (int) s.seconds / 60, (int) s.seconds % 60)
                                     : (s.bpm > 0 ? String (s.bpm, 1) : String ("-"));
        g.setColour (Colours::white); g.drawText (text, 6, 0, w - 8, h, Justification::centredLeft);
    }
    void sortOrderChanged (int column, bool isForwards) override { sortColumn = column; forwards = isForwards; refresh(); }
    void cellDoubleClicked (int, int, const MouseEvent&) override { if (onOpen) onOpen (selected()); }
    void resized() override
    {
        auto r = getLocalBounds();
        auto top = r.removeFromTop (30);
        add.setBounds (top.removeFromLeft (110).reduced (2)); remove.setBounds (top.removeFromRight (90).reduced (2));
        search.setBounds (top.reduced (2));
        table.setBounds (r);
    }
};
