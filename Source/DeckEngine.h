#pragma once
#include <juce_audio_utils/juce_audio_utils.h>
#include "Bpm.h"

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

// whole track in memory, so seeking and looping are instant and sample-accurate
struct TrackSource : juce::PositionableAudioSource
{
    juce::AudioBuffer<float> data;
    std::atomic<juce::int64> pos { 0 }, loopStart { 0 }, loopEnd { 0 };
    void prepareToPlay (int, double) override {}
    void releaseResources() override {}
    void setNextReadPosition (juce::int64 p) override { pos = p; }
    juce::int64 getNextReadPosition() const override { return pos; }
    juce::int64 getTotalLength() const override { return data.getNumSamples(); }
    bool isLooping() const override { return false; }
    void getNextAudioBlock (const juce::AudioSourceChannelInfo& info) override
    {
        info.clearActiveBufferRegion();
        juce::int64 p = pos, a = loopStart, b = loopEnd;
        for (int done = 0; done < info.numSamples;)
        {
            const bool looping = b > a && p < b;
            const auto limit = looping ? b : getTotalLength();
            const int n = (int) juce::jmin ((juce::int64) (info.numSamples - done), limit - p);
            if (n <= 0) { p += info.numSamples - done; break; }
            for (int ch = 0; ch < juce::jmin (2, info.buffer->getNumChannels()); ++ch)
                info.buffer->copyFrom (ch, info.startSample + done, data, ch, (int) p, n);
            done += n; p += n;
            if (looping && p >= b) p = a;
        }
        pos = p;
    }
};

struct DeckEngine
{
    juce::AudioTransportSource transport;
    juce::ResamplingAudioSource output { &transport, false, 2 };
    std::unique_ptr<TrackSource> reader;
    double hot[4] { -1, -1, -1, -1 };
    double rate = 44100, loopIn = -1;
    Beat beat;
    ChannelStrip strip { output };
    double cue = 0;

    ~DeckEngine() { transport.setSource (nullptr); }

    bool load (juce::AudioFormatManager& formats, const juce::File& file)
    {
        std::unique_ptr<juce::AudioFormatReader> r (formats.createReaderFor (file));
        if (r == nullptr || r->lengthInSamples > (juce::int64) (r->sampleRate * 1800)) return false;
        auto next = std::make_unique<TrackSource>();
        next->data.setSize (2, (int) r->lengthInSamples);
        r->read (&next->data, 0, (int) r->lengthInSamples, 0, true, true);
        rate = r->sampleRate;
        beat = detectBeat (next->data.getReadPointer (0), (long) r->lengthInSamples, rate);
        transport.stop();
        transport.setSource (next.get(), 0, nullptr, rate);
        reader = std::move (next);
        cue = 0; loopIn = -1;
        for (auto& h : hot) h = -1;
        return true;
    }
    void hotCue (int i)
    {
        if (! reader) return;
        if (hot[i] < 0) hot[i] = transport.getCurrentPosition();
        else { exitLoop(); transport.setPosition (hot[i]); }
    }
    void setIn()  { if (reader) { exitLoop(); loopIn = transport.getCurrentPosition(); } }
    void setOut()
    {
        const double now = transport.getCurrentPosition();
        if (reader && loopIn >= 0 && now > loopIn + 0.02)
        {
            reader->loopStart = (juce::int64) (loopIn * rate);
            reader->loopEnd = (juce::int64) (now * rate);
            transport.setPosition (loopIn);
        }
    }
    void scaleLoop (double factor)
    {
        if (! reader || reader->loopEnd <= reader->loopStart) return;
        const juce::int64 a = reader->loopStart, len = (juce::int64) ((reader->loopEnd - a) * factor);
        if (len < (juce::int64) (rate * 0.02) || a + len > reader->getTotalLength()) return;
        reader->loopEnd = a + len;
        if (reader->pos >= a + len) reader->pos = a;
    }
    void beatLoop (int beats)
    {
        if (! reader || beat.bpm <= 0) return;
        const double p = 60.0 / beat.bpm, now = transport.getCurrentPosition();
        const double start = juce::jmax (0.0, beat.first + std::floor ((now - beat.first) / p) * p);
        if (start + beats * p > transport.getLengthInSeconds()) return;
        reader->loopStart = (juce::int64) (start * rate);
        reader->loopEnd = (juce::int64) ((start + beats * p) * rate);
    }
    void exitLoop() { if (reader) reader->loopEnd = 0; }
    void playPause() { if (transport.isPlaying()) transport.stop(); else if (reader) transport.start(); }
    void pressCue()
    {
        if (transport.isPlaying()) { transport.stop(); transport.setPosition (cue); }
        else cue = transport.getCurrentPosition();
    }
};
