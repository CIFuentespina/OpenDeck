#pragma once
#include <algorithm>
#include <cmath>
#include <vector>

struct Beat { double bpm = 0, first = 0; };   // first = time of a beat, in seconds

inline Beat detectBeat (const float* x, long n, double rate)
{
    const int hop = 512;
    const long frames = std::min (n / hop, (long) (rate * 120 / hop));
    if (frames < (long) (rate * 8 / hop)) return {};
    std::vector<double> on ((size_t) frames, 0.0);
    double prev = 0;
    for (long f = 0; f < frames; ++f)
    {
        double e = 0;
        for (int i = 0; i < hop; ++i) e += x[f * hop + i] * x[f * hop + i];
        const double v = std::log (1.0 + 100.0 * e);
        on[(size_t) f] = std::max (0.0, v - prev);
        prev = v;
    }
    auto at = [&] (double t) { const long i = (long) t; return i + 1 < frames ? on[(size_t) i] + (t - i) * (on[(size_t) i + 1] - on[(size_t) i]) : 0.0; };
    const double fps = rate / hop;
    double best = 0, bpm = 0, phase = 0;
    // comb filter: try each tempo and phase, keep the one that lands on the most onsets
    for (double t = 70.0; t <= 180.0; t += 0.05)
    {
        const double period = fps * 60.0 / t;
        const double weight = std::exp (-0.5 * std::pow (std::log2 (t / 125.0), 2.0));
        for (double p = 0; p < period; p += 1.0)
        {
            double sum = 0; int count = 0;
            for (double k = p; k < frames - 1; k += period, ++count) sum += at (k);
            const double score = weight * sum / std::max (1, count);
            if (score > best) { best = score; bpm = t; phase = p; }
        }
    }
    return { bpm, phase / fps };
}
