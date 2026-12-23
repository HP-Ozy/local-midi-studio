#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <atomic>

// Listens to one audio file on top of whatever the song does (the Play buttons of the Split tab).
// The audio thread never waits: play() and stop() wait for it, and only then touch the buffer.
struct Preview
{
    // ---- message thread ----
    void prepare (double sampleRate) // audio stopped
    {
        run = want = false;
        step = (float) (1.0 / (0.005 * sampleRate)); // 5 ms fades: no click
    }

    void play (juce::int64 from)
    {
        stop();
        pos = juce::jlimit ((juce::int64) 0, (juce::int64) buf.getNumSamples(), from);
        gain = 0.0f;
        want = true;
        run = true;
    }

    void stop() // bounded: with no audio device nobody answers, and nobody reads the buffer either
    {
        want = false;
        for (int i = 0; i < 50 && run.load(); ++i) juce::Thread::sleep (2); // the fade
        run = false;
        for (int i = 0; i < 150 && reading.load(); ++i) juce::Thread::sleep (2);
    }

    bool playing() const { return run.load() && want.load(); }
    double part() const { return buf.getNumSamples() > 0 ? (double) pos.load() / buf.getNumSamples() : 0.0; } // where it is, 0..1

    // ---- audio thread: adds to `out` ----
    void render (juce::AudioBuffer<float>& out, int start, int n, float volume)
    {
        reading = true; // before looking at run: stop() clears run, then waits for this
        if (run.load())
        {
            const float target = want.load() ? volume : 0.0f;
            const int channels = buf.getNumChannels();
            auto p = pos.load();
            for (int i = 0; i < n && p < buf.getNumSamples(); ++i, ++p)
            {
                gain += juce::jlimit (-step, step, target - gain);
                for (int c = 0; c < out.getNumChannels(); ++c)
                    out.addSample (c, start + i, gain * buf.getSample (juce::jmin (c, channels - 1), (int) p));
            }
            pos = p;
            if (p >= buf.getNumSamples() || (! want.load() && gain <= 0.0f)) run = false;
        }
        reading = false;
    }

    juce::AudioBuffer<float> buf { 1, 0 }; // at the device's rate; change it only after stop()

private:
    std::atomic<bool> run { false }, want { false }, reading { false };
    std::atomic<juce::int64> pos { 0 };
    float gain = 0.0f, step = 0.005f;
};
