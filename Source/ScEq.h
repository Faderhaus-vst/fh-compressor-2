#pragma once

// Sidechain-EQ von FH Compressor 2: formt nur das Erkennungssignal, nie den Ton selbst.
// Drei Bänder: Hochpass (12 dB/Okt.), Tiefpass (12 dB/Okt.), Glocke. Biquads nach RBJ, Transposed Direct Form II.
// Die Anzeige rechnet mit denselben Koeffizienten (responseDb), damit die Kurve genau das zeigt, was wirkt.

#include <juce_core/juce_core.h>
#include <cmath>
#include <complex>

namespace sceq
{
    constexpr float minHz = 20.0f, maxHz = 20000.0f, maxDb = 24.0f;

    struct Settings
    {
        bool hpOn = false;   float hpHz = 80.0f;
        bool lpOn = false;   float lpHz = 12000.0f;
        bool bellOn = false; float bellHz = 1000.0f, bellDb = 0.0f, bellQ = 1.0f;
    };

    struct Coeffs { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };

    inline double clampHz (double hz, double sr) { return juce::jlimit (10.0, 0.45 * sr, hz); }

    inline Coeffs highpass (double hz, double sr, double q = 0.70710678)
    {
        const double w = juce::MathConstants<double>::twoPi * clampHz (hz, sr) / sr;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * q), a0 = 1.0 + alpha;
        return { (1.0 + cw) * 0.5 / a0, -(1.0 + cw) / a0, (1.0 + cw) * 0.5 / a0, -2.0 * cw / a0, (1.0 - alpha) / a0 };
    }

    inline Coeffs lowpass (double hz, double sr, double q = 0.70710678)
    {
        const double w = juce::MathConstants<double>::twoPi * clampHz (hz, sr) / sr;
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * q), a0 = 1.0 + alpha;
        return { (1.0 - cw) * 0.5 / a0, (1.0 - cw) / a0, (1.0 - cw) * 0.5 / a0, -2.0 * cw / a0, (1.0 - alpha) / a0 };
    }

    inline Coeffs peak (double hz, double db, double q, double sr)
    {
        const double w = juce::MathConstants<double>::twoPi * clampHz (hz, sr) / sr;
        const double A = std::pow (10.0, db / 40.0);
        const double cw = std::cos (w), alpha = std::sin (w) / (2.0 * juce::jmax (0.05, q)), a0 = 1.0 + alpha / A;
        return { (1.0 + alpha * A) / a0, -2.0 * cw / a0, (1.0 - alpha * A) / a0, -2.0 * cw / a0, (1.0 - alpha / A) / a0 };
    }

    inline double magnitude (const Coeffs& c, double hz, double sr)
    {
        const std::complex<double> z1 = std::polar (1.0, -juce::MathConstants<double>::twoPi * hz / sr);
        const auto z2 = z1 * z1;
        return std::abs ((c.b0 + c.b1 * z1 + c.b2 * z2) / (1.0 + c.a1 * z1 + c.a2 * z2));
    }

    /** Gesamter Frequenzgang des Sidechain-EQ in dB (für Anzeige und Test). */
    inline float responseDb (const Settings& s, double hz, double sr)
    {
        double m = 1.0;
        if (s.hpOn)   m *= magnitude (highpass (s.hpHz, sr), hz, sr);
        if (s.lpOn)   m *= magnitude (lowpass (s.lpHz, sr), hz, sr);
        if (s.bellOn) m *= magnitude (peak (s.bellHz, s.bellDb, s.bellQ, sr), hz, sr);
        return (float) (20.0 * std::log10 (juce::jmax (1.0e-9, m)));
    }

    /** Ein Biquad für bis zu zwei Kanäle. */
    struct Biquad
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float s1[2] {}, s2[2] {};

        void set (const Coeffs& c) noexcept
        {
            b0 = (float) c.b0; b1 = (float) c.b1; b2 = (float) c.b2; a1 = (float) c.a1; a2 = (float) c.a2;
        }

        void reset() noexcept { s1[0] = s1[1] = s2[0] = s2[1] = 0.0f; }

        float process (float x, int ch) noexcept
        {
            const float y = b0 * x + s1[ch];
            s1[ch] = b1 * x - a1 * y + s2[ch];
            s2[ch] = b2 * x - a2 * y;
            return y;
        }
    };
}
