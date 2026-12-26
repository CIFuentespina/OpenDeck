#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

struct DeckEngine
{
    juce::AudioTransportSource transport;
    juce::ResamplingAudioSource output { &transport, false, 2 };
    std::unique_ptr<juce::AudioFormatReaderSource> reader;
    juce::TimeSliceThread readAhead { "read-ahead" };
    double cue = 0;

    DeckEngine()  { readAhead.startThread(); }
    ~DeckEngine() { transport.setSource (nullptr); }

    bool load (juce::AudioFormatManager& formats, const juce::File& file)
    {
        auto* r = formats.createReaderFor (file);
        if (r == nullptr) return false;
        auto next = std::make_unique<juce::AudioFormatReaderSource> (r, true);
        transport.stop();
        transport.setSource (next.get(), 32768, &readAhead, r->sampleRate);
        reader = std::move (next);
        cue = 0;
        return true;
    }
    void playPause() { if (transport.isPlaying()) transport.stop(); else if (reader) transport.start(); }
    void pressCue()
    {
        if (transport.isPlaying()) { transport.stop(); transport.setPosition (cue); }
        else cue = transport.getCurrentPosition();
    }
};
