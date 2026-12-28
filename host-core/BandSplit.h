// SPDX-License-Identifier: GPL-3.0-or-later (see LICENSE-EXCEPTIONS.md)
// Splits a stereo signal into bass, mids and highs. Linkwitz-Riley filters of 4th order: the three bands add up to the
// input at the same level, only the phase is turned around the two crossover frequencies. These may be moved while
// running: the filters follow in small steps.
#pragma once

#include <algorithm>
#include <cmath>

namespace rack {

enum Band { kFull, kBass, kMids, kHighs, kBands };
constexpr float kCrossLow = 200.0f, kCrossHigh = 2500.0f;                       // Hz, where they start
constexpr float kLowMin = 40.0f, kLowMax = 1000.0f, kHighMin = 400.0f, kHighMax = 16000.0f;
constexpr float kCrossGap = 1.5f;   // the upper one always stays at least this far above the lower one
inline float upperCross(float low, float high) { return std::max(high, low * kCrossGap); }

class BandSplit
{
public:
    void setRate(double rate) { rate_ = rate; tune(low_, high_); }
    void reset(float low, float high)       // Hz. Starts at these at once.
    {
        tune(low, high);
        for (Channel& c : channels_)
        {
            for (int i = 0; i < 2; ++i) { c.low[i].reset(); c.above[i].reset(); c.mid[i].reset(); c.high[i].reset(); }
            c.align.reset();
        }
    }
    // band: what the effect gets; rest: the other two bands.
    void process(int wanted, float low, float high, float** in, float** band, float** rest, int frames)
    {
        for (int start = 0; start < frames; start += kStep)
        {
            const int n = std::min(kStep, frames - start);
            if (low != low_ || high != high_)
            {
                const double most = std::exp2(n / (0.05 * rate_));      // an octave in 50 ms
                tune(toward(low_, low, most), toward(high_, high, most));
            }
            float* i[2] = {in[0] + start, in[1] + start};
            float* b[2] = {band[0] + start, band[1] + start};
            float* r[2] = {rest[0] + start, rest[1] + start};
            split(wanted, i, b, r, n);
        }
    }

private:
    static constexpr int kStep = 16;
    static float toward(float now, float goal, double most)
    {
        return goal > now ? std::min(goal, (float)(now * most)) : std::max(goal, (float)(now / most));
    }
    void tune(float low, float high)
    {
        low_ = low;
        high_ = high;
        const double top = std::min((double)high, 0.45 * rate_);
        Filter f[5] = {Filter::make(Filter::kLow, low, rate_), Filter::make(Filter::kHigh, low, rate_), Filter::make(Filter::kLow, top, rate_),
                       Filter::make(Filter::kHigh, top, rate_), Filter::make(Filter::kAllpass, top, rate_)};
        for (Channel& c : channels_)
        {
            for (int i = 0; i < 2; ++i) { c.low[i].tune(f[0]); c.above[i].tune(f[1]); c.mid[i].tune(f[2]); c.high[i].tune(f[3]); }
            c.align.tune(f[4]);
        }
    }
    void split(int wanted, float** in, float** band, float** rest, int frames)
    {
        for (int ch = 0; ch < 2; ++ch)
        {
            Channel& c = channels_[ch];
            for (int i = 0; i < frames; ++i)
            {
                const double x = in[ch][i];
                const double above = c.above[1].run(c.above[0].run(x));
                const double part[3] = {c.align.run(c.low[1].run(c.low[0].run(x))),     // bass, turned like the split above it
                                        c.mid[1].run(c.mid[0].run(above)), c.high[1].run(c.high[0].run(above))};
                const double mine = part[wanted - kBass];
                band[ch][i] = (float)mine;
                rest[ch][i] = (float)(part[0] + part[1] + part[2] - mine);
            }
        }
    }

    struct Filter
    {
        enum Kind { kLow, kHigh, kAllpass };
        static Filter make(Kind kind, double hz, double rate)
        {
            const double w = 2.0 * 3.14159265358979323846 * hz / rate, cosine = std::cos(w), alpha = std::sin(w) / std::sqrt(2.0), norm = 1.0 + alpha;
            Filter f;
            f.a1 = -2.0 * cosine / norm;
            f.a2 = (1.0 - alpha) / norm;
            if (kind == kAllpass) { f.b0 = f.a2; f.b1 = f.a1; f.b2 = 1.0; return f; }
            const double edge = kind == kLow ? 1.0 - cosine : 1.0 + cosine;
            f.b0 = f.b2 = edge / 2.0 / norm;
            f.b1 = (kind == kLow ? edge : -edge) / norm;
            return f;
        }
        double run(double x)
        {
            const double y = b0 * x + s1;
            s1 = b1 * x - a1 * y + s2;
            s2 = b2 * x - a2 * y;
            return y;
        }
        void reset() { s1 = s2 = 0.0; }
        void tune(const Filter& f) { b0 = f.b0; b1 = f.b1; b2 = f.b2; a1 = f.a1; a2 = f.a2; }   // keeps running
        double b0 = 0, b1 = 0, b2 = 0, a1 = 0, a2 = 0, s1 = 0, s2 = 0;
    };
    struct Channel { Filter low[2], above[2], mid[2], high[2], align; };
    Channel channels_[2];
    double rate_ = 44100.0;
    float low_ = kCrossLow, high_ = kCrossHigh;
};

} // namespace rack
