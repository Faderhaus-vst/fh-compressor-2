#pragma once

#include "DynCore.h"
#include "ScEq.h"
#include <array>
#include <vector>

namespace c2
{
    enum Style { clean, opto, vocal, punch, bus, pumping, numStyles };
    inline juce::StringArray styleNames() { return { "Clean", "Opto", "Vocal", "Punch", "Bus", "Pumping" }; }

    enum Character { charOff, tube, tape, transistor };
    inline juce::StringArray characterNames()
    {
        return { "choice.character.off", "choice.character.tube", "choice.character.tape", "choice.character.transistor" };
    }

    enum ScSource { internal, external };
    inline juce::StringArray scSourceNames() { return { "choice.sc.internal", "choice.sc.external" }; }

    constexpr float maxLookaheadMs = 20.0f;

    /** Gleitendes Maximum mit fester Kapazität und änderbarem Fenster (kein Speicher im Audio-Thread). */
    class WindowMax
    {
    public:
        void prepare (int capacity)
        {
            value.assign ((size_t) capacity + 2, 0.0f);
            index.assign ((size_t) capacity + 2, 0);
            reset();
        }

        void reset() noexcept { head = size = 0; n = 0; }

        float push (float x, int window) noexcept
        {
            const int cap = (int) value.size();
            window = juce::jlimit (1, cap - 1, window);
            while (size > 0 && value[(size_t) ((head + size - 1) % cap)] <= x)
                --size;
            const int pos = (head + size) % cap;
            value[(size_t) pos] = x;
            index[(size_t) pos] = n;
            ++size;
            while (index[(size_t) head] <= n - window)
            {
                head = (head + 1) % cap;
                --size;
            }
            ++n;
            return value[(size_t) head];
        }

    private:
        int head = 0, size = 0;
        juce::int64 n = 0;
        std::vector<float> value;
        std::vector<juce::int64> index;
    };

    /** Gleitender quadratischer Mittelwert, auf Sinus geeicht (Sinus mit Spitze 1 ergibt 1). */
    class WindowRms
    {
    public:
        void prepare (int windowSamples)
        {
            buffer.assign ((size_t) juce::jmax (1, windowSamples), 0.0f);
            reset();
        }

        void reset() noexcept
        {
            std::fill (buffer.begin(), buffer.end(), 0.0f);
            sum = 0.0;
            pos = 0;
        }

        float push (float x) noexcept
        {
            const float sq = x * x;
            sum += (double) sq - (double) buffer[(size_t) pos];
            buffer[(size_t) pos] = sq;
            if (++pos == (int) buffer.size())
            {
                pos = 0;
                sum = 0.0;   // gegen Rundungsdrift: einmal pro Fenster neu summieren
                for (auto v : buffer)
                    sum += v;
            }
            return (float) std::sqrt (juce::jmax (0.0, 2.0 * sum / (double) buffer.size()));
        }

    private:
        std::vector<float> buffer;
        double sum = 0.0;
        int pos = 0;
    };
}

/**
    DSP von FH Compressor 2: großer Kompressor mit Stilen, Lookahead, Sidechain-EQ und externem Sidechain.

    Pro Sample und Kanal:
      1. Erkennung  = Sidechain (intern: Eingang, extern: zweiter Bus) * SC-Gain, durch den Sidechain-EQ
      2. Pegel      = je nach Stil Spitze (gleitendes Maximum, 5 ms bzw. Lookahead) oder RMS (auf Sinus geeicht,
                      ein Sinus wird bei jedem Stil mit seiner Spitze erkannt), Stereo-Link mischt mit dem lauteren Kanal
      3. Soll       = Kennlinie (Threshold, Ratio, weiches Knie), begrenzt auf Range
      4. Hüllkurve  = Attack/Release (63 % des Weges nach der Zeit), Hold hält vor dem Release, Auto-Release
                      verlängert das Release nach langer Absenkung; die Stile ändern Erkennung und Zeitverhalten,
                      nie die statische Kennlinie
      5. Ausgang    = verzögertes Signal (Lookahead) * 10^((Makeup + Auto-Gain - Absenkung)/20), Character-Färbung,
                      Dry/Wet gegen das ebenso verzögerte trockene Signal

    Auto-Gain gleicht die mittlere Absenkung der letzten ~1,5 s aus (hält den Pegel; nur bei internem Sidechain).
    Latenz = Lookahead (0 bei Standard-Einstellung).
*/
class Compressor2Dsp
{
public:
    struct Settings
    {
        int style = c2::clean;
        float thresholdDb = -18.0f;
        float ratio = 4.0f;
        float kneeDb = 6.0f;
        float rangeDb = 60.0f;
        float attackMs = 10.0f;
        float releaseMs = 150.0f;
        bool autoRelease = false;
        float holdMs = 0.0f;
        float lookaheadMs = 0.0f;
        int character = c2::charOff;
        float drive = 0.5f;          // 0..1
        float makeupDb = 0.0f;
        bool autoGain = false;
        float mix = 1.0f;            // 0..1
        float link = 1.0f;           // 0..1
        int scSource = c2::internal;
        float scGainDb = 0.0f;
        bool scListen = false;
        sceq::Settings eq;
    };

    struct Meter
    {
        std::atomic<float> input { 0.0f }, output { 0.0f }, reduction { 0.0f }, detector { 0.0f };
    };

    static constexpr double peakWindowMs = 5.0, rmsShortMs = 10.0, rmsLongMs = 20.0, autoGainMs = 1500.0;

    /** Statische Kennlinie (Absenkung in dB, >= 0), wie sie der eingeschwungene Kompressor erreicht. */
    static float staticReductionDb (float levelDb, const Settings& s) noexcept
    {
        return juce::jmin (juce::jmax (0.0f, s.rangeDb), dyn::compressDb (levelDb, s.thresholdDb, s.ratio, s.kneeDb));
    }

    static int lookaheadSamples (float ms, double sampleRate) noexcept
    {
        return (int) std::lround (juce::jlimit (0.0f, c2::maxLookaheadMs, ms) * 0.001 * sampleRate);
    }

    void prepare (double sampleRate, int maxBlockSize, int numChannels);
    void reset();

    /** main: 1 oder 2 Kanäle, an Ort und Stelle. sidechain: externer Bus (darf nullptr oder leer sein). */
    void process (juce::AudioBuffer<float>& main, const juce::AudioBuffer<float>* sidechain, const Settings&);
    void process (juce::AudioBuffer<float>& main, const Settings& s) { process (main, nullptr, s); }

    int getLatencySamples() const noexcept { return latency; }
    float getReductionDb (int ch = 0) const noexcept { return state[(size_t) juce::jlimit (0, 1, ch)].out; }
    float getAutoGainDb() const noexcept { return autoGainDb; }
    int getPeakWindowSamples() const noexcept { return peakWindow; }

    Meter meter;

private:
    struct Channel
    {
        c2::WindowMax peak;
        c2::WindowRms rmsShort, rmsLong;
        std::vector<float> delay;
        float env = 0.0f, env2 = 0.0f, out = 0.0f, slow = 0.0f, dcIn = 0.0f, dcOut = 0.0f;
        int hold = 0;
    };

    static float saturate (int type, float x, float d) noexcept;
    void updateEq (const sceq::Settings&);

    double sampleRate = 44100.0;
    int latency = 0, peakWindow = 1, delayPos = 0, delaySize = 1;
    bool first = true;
    std::array<Channel, 2> state;
    std::array<sceq::Biquad, 3> eq;   // Hochpass, Tiefpass, Glocke
    sceq::Settings eqNow;
    bool eqValid = false;
    float autoGainDb = 0.0f;
    int currentCharacter = c2::charOff, previousCharacter = c2::charOff;
    juce::SmoothedValue<float> threshold, ratio, knee, range, makeup, mix, link, drive, scGain, autoAmount, charFade, listen;
};
