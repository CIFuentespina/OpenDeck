#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

struct ChannelStrip : juce::AudioSource
{
    juce::AudioSource& input;
    juce::IIRFilter filters[2][4];
    std::atomic<double> rate { 44100.0 };
    std::atomic<float> gain { 1.0f }, peak { 0.0f };
    float lastGain = 1.0f;

    ChannelStrip (juce::AudioSource& in) : input (in) {}
    void prepareToPlay (int n, double sr) override { rate = sr; input.prepareToPlay (n, sr); }
    void releaseResources() override { input.releaseResources(); }

    // EQ in dB (-26..+6), sweep -1 (low-pass) .. 0 (off) .. +1 (high-pass)
    void set (float lo, float mid, float hi, double sweep)
    {
        using C = juce::IIRCoefficients;
        const double sr = rate;
        auto g = [] (float db) { return juce::Decibels::decibelsToGain (db); };
        C c[4] { C::makeLowShelf (sr, 250.0, 0.707, g (lo)),
                 C::makePeakFilter (sr, 1000.0, 0.707, g (mid)),
                 C::makeHighShelf (sr, 4000.0, 0.707, g (hi)), {} };
        if (sweep < -0.02)      c[3] = C::makeLowPass  (sr, 20000.0 * std::pow (0.01, -sweep));
        else if (sweep > 0.02)  c[3] = C::makeHighPass (sr, 20.0 * std::pow (250.0, sweep));
        for (auto& channel : filters)
            for (int i = 0; i < 4; ++i)
                if (i == 3 && std::abs (sweep) <= 0.02) channel[i].makeInactive();
                else channel[i].setCoefficients (c[i]);
    }
    void getNextAudioBlock (const juce::AudioSourceChannelInfo& info) override
    {
        input.getNextAudioBlock (info);
        auto& b = *info.buffer;
        const float now = gain;
        b.applyGainRamp (info.startSample, info.numSamples, lastGain, now);
        lastGain = now;
        for (int ch = 0; ch < juce::jmin (2, b.getNumChannels()); ++ch)
            for (auto& f : filters[ch])
                f.processSamples (b.getWritePointer (ch, info.startSample), info.numSamples);
        peak = b.getMagnitude (info.startSample, info.numSamples);
    }
};

struct DeckEngine
{
    juce::AudioTransportSource transport;
    juce::ResamplingAudioSource output { &transport, false, 2 };
    std::unique_ptr<juce::AudioFormatReaderSource> reader;
    ChannelStrip strip { output };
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
