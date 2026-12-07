#include "Compressor2Dsp.h"

namespace
{
    bool sameEq (const sceq::Settings& a, const sceq::Settings& b) noexcept
    {
        return a.hpOn == b.hpOn && a.hpHz == b.hpHz && a.lpOn == b.lpOn && a.lpHz == b.lpHz && a.bellOn == b.bellOn
            && a.bellHz == b.bellHz && a.bellDb == b.bellDb && a.bellQ == b.bellQ;
    }
}

void Compressor2Dsp::prepare (double sr, int, int)
{
    sampleRate = sr;
    const int maxLookahead = lookaheadSamples (c2::maxLookaheadMs, sr);
    delaySize = maxLookahead + 1;

    for (auto& ch : state)
    {
        ch.peak.prepare (juce::jmax ((int) std::lround (peakWindowMs * 0.001 * sr), maxLookahead + 1) + 1);
        ch.rmsShort.prepare ((int) std::lround (rmsShortMs * 0.001 * sr));
        ch.rmsLong.prepare ((int) std::lround (rmsLongMs * 0.001 * sr));
        ch.delay.assign ((size_t) delaySize, 0.0f);
    }

    for (auto* v : { &threshold, &ratio, &knee, &range, &makeup, &mix, &link, &drive, &scGain, &autoAmount, &listen })
        v->reset (sr, 0.05);
    charFade.reset (sr, 0.03);
    reset();
}

void Compressor2Dsp::reset()
{
    for (auto& ch : state)
    {
        ch.peak.reset();
        ch.rmsShort.reset();
        ch.rmsLong.reset();
        std::fill (ch.delay.begin(), ch.delay.end(), 0.0f);
        ch.env = ch.env2 = ch.out = ch.slow = ch.dcIn = ch.dcOut = 0.0f;
        ch.hold = 0;
    }
    for (auto& b : eq)
        b.reset();
    delayPos = 0;
    autoGainDb = 0.0f;
    first = true;
    eqValid = false;
}

void Compressor2Dsp::updateEq (const sceq::Settings& s)
{
    if (eqValid && sameEq (s, eqNow))
        return;
    eqNow = s;
    eqValid = true;
    eq[0].set (sceq::highpass (s.hpHz, sampleRate));
    eq[1].set (sceq::lowpass (s.lpHz, sampleRate));
    eq[2].set (sceq::peak (s.bellHz, s.bellDb, s.bellQ, sampleRate));
}

float Compressor2Dsp::saturate (int type, float x, float d) noexcept
{
    switch (type)
    {
        case c2::tube:
        {
            // asymmetrisch (gerade Obertöne), Steigung 1 um null - kleine Pegel bleiben unverändert
            constexpr float b = 0.3f;
            const float tb = std::tanh (b);
            return (std::tanh (d * x + b) - tb) / (d * (1.0f - tb * tb));
        }
        case c2::tape:
            return std::tanh (d * x) / d;
        case c2::transistor:
        {
            const float a = d * std::abs (x);
            const float a2 = a * a;
            return x / std::sqrt (std::sqrt (1.0f + a2 * a2));   // härteres Knie als tanh
        }
        default:
            return x;
    }
}

void Compressor2Dsp::process (juce::AudioBuffer<float>& buffer, const juce::AudioBuffer<float>* sidechain, const Settings& s)
{
    const int numChannels = juce::jmin (2, buffer.getNumChannels());
    const int n = buffer.getNumSamples();
    if (numChannels <= 0 || n <= 0)
        return;

    const bool useExternal = s.scSource == c2::external && sidechain != nullptr && sidechain->getNumChannels() > 0
                             && sidechain->getNumSamples() >= n;
    const int scChannels = useExternal ? sidechain->getNumChannels() : 0;

    const float targets[] = { s.thresholdDb, juce::jmax (1.0f, s.ratio), juce::jmax (0.0f, s.kneeDb), juce::jmax (0.0f, s.rangeDb),
                              s.makeupDb, juce::jlimit (0.0f, 1.0f, s.mix), juce::jlimit (0.0f, 1.0f, s.link),
                              0.25f + 2.75f * juce::square (juce::jlimit (0.0f, 1.0f, s.drive)), s.scGainDb,
                              (s.autoGain && ! useExternal) ? 1.0f : 0.0f, s.scListen ? 1.0f : 0.0f };
    juce::SmoothedValue<float>* values[] = { &threshold, &ratio, &knee, &range, &makeup, &mix, &link, &drive, &scGain,
                                             &autoAmount, &listen };
    for (int k = 0; k < (int) std::size (values); ++k)
    {
        if (first)
            values[k]->setCurrentAndTargetValue (targets[k]);
        values[k]->setTargetValue (targets[k]);
    }

    if (first)
    {
        currentCharacter = previousCharacter = s.character;
        charFade.setCurrentAndTargetValue (1.0f);
    }
    else if (s.character != currentCharacter)
    {
        previousCharacter = currentCharacter;
        currentCharacter = s.character;
        charFade.setCurrentAndTargetValue (0.0f);
        charFade.setTargetValue (1.0f);
    }
    first = false;

    updateEq (s.eq);

    latency = lookaheadSamples (s.lookaheadMs, sampleRate);
    peakWindow = juce::jmax ((int) std::lround (peakWindowMs * 0.001 * sampleRate), latency + 1);

    const int style = juce::jlimit (0, (int) c2::numStyles - 1, s.style);
    const float attackMs = juce::jmax (0.005f, s.attackMs);
    const float attackCoef = dyn::coefficient (style == c2::punch ? attackMs * 0.5f : attackMs, sampleRate);
    const float releaseCoef = dyn::coefficient (s.releaseMs, sampleRate);
    const bool variableRelease = s.autoRelease || style == c2::opto;
    const float slowCoef = dyn::coefficient (300.0, sampleRate);
    const float smoothCoef = dyn::coefficient (2.0, sampleRate);
    const float autoCoef = dyn::coefficient (autoGainMs, sampleRate);
    const int holdSamples = (int) std::lround (juce::jmax (0.0f, s.holdMs) * 0.001 * sampleRate);
    const float dcCoef = 1.0f - (float) (juce::MathConstants<double>::twoPi * 10.0 / sampleRate);

    float inMax = 0.0f, outMax = 0.0f, grMax = 0.0f, detMax = 0.0f;

    for (int i = 0; i < n; ++i)
    {
        const float t = threshold.getNextValue();
        const float ra = ratio.getNextValue();
        const float kn = knee.getNextValue();
        const float rg = range.getNextValue();
        const float mk = makeup.getNextValue();
        const float mx = mix.getNextValue();
        const float ln = link.getNextValue();
        const float dr = drive.getNextValue();
        const float scg = dyn::fromDb (scGain.getNextValue());
        const float au = autoAmount.getNextValue();
        const float lis = listen.getNextValue();
        const float cf = charFade.getNextValue();

        // 1+2: Erkennung je Kanal
        float detect[2] {}, scSignal[2] {};
        for (int c = 0; c < numChannels; ++c)
        {
            float x = useExternal ? sidechain->getSample (juce::jmin (c, scChannels - 1), i) : buffer.getSample (c, i);
            x *= scg;
            if (eqNow.hpOn)   x = eq[0].process (x, c);
            if (eqNow.lpOn)   x = eq[1].process (x, c);
            if (eqNow.bellOn) x = eq[2].process (x, c);
            scSignal[c] = x;

            auto& ch = state[(size_t) c];
            const float p = ch.peak.push (std::abs (x), peakWindow);
            const float rs = ch.rmsShort.push (x);
            const float rl = ch.rmsLong.push (x);
            switch (style)
            {
                case c2::opto:  detect[c] = rl; break;
                case c2::vocal: detect[c] = rs; break;
                case c2::bus:   detect[c] = 0.5f * (p + rs); break;
                default:        detect[c] = p; break;
            }
        }
        const float linked = numChannels > 1 ? juce::jmax (detect[0], detect[1]) : detect[0];

        float meanEnv = 0.0f;
        for (int c = 0; c < numChannels; ++c)
        {
            auto& ch = state[(size_t) c];
            const float level = detect[c] + ln * (linked - detect[c]);
            detMax = juce::jmax (detMax, level);

            // 3: Sollwert aus der Kennlinie
            const float target = level > 1.0e-9f ? juce::jmin (rg, dyn::compressDb (dyn::toDb (level), t, ra, kn)) : 0.0f;

            // 4: Hüllkurve
            ch.slow = ch.env + slowCoef * (ch.slow - ch.env);
            float rc = releaseCoef;
            if (variableRelease)
            {
                float ms = s.releaseMs;
                if (s.autoRelease)
                    ms *= 0.5f + 2.5f * juce::jlimit (0.0f, 1.0f, ch.slow / juce::jmax (ch.env, 0.5f));
                if (style == c2::opto)
                    ms *= 1.0f + 2.0f * std::exp (-ch.env * 0.25f);
                rc = dyn::coefficient (ms, sampleRate);
            }

            if (target >= ch.env)
            {
                ch.hold = holdSamples;
                ch.env = target + attackCoef * (ch.env - target);
            }
            else if (ch.hold > 0)
            {
                --ch.hold;
            }
            else if (style == c2::pumping)
            {
                // Release im linearen Verstärkungsbereich: aus tiefer Absenkung federt es schnell zurück - hörbares Pumpen
                const float gl = dyn::fromDb (-ch.env), gt = dyn::fromDb (-target);
                ch.env = -dyn::toDb (gt + rc * (gl - gt));
            }
            else
            {
                ch.env = target + rc * (ch.env - target);
            }
            if (ch.env < 1.0e-5f)
                ch.env = 0.0f;

            if (style == c2::punch)
                ch.env2 = ch.env > ch.env2 ? ch.env + attackCoef * (ch.env2 - ch.env) : ch.env;   // zweite Attack-Stufe
            else if (style == c2::vocal)
                ch.env2 = ch.env + smoothCoef * (ch.env2 - ch.env);                              // weicher
            else
                ch.env2 = ch.env;

            ch.out = ch.env2;
            meanEnv += ch.out;
            grMax = juce::jmax (grMax, ch.out);
        }
        meanEnv /= (float) numChannels;
        autoGainDb = meanEnv + autoCoef * (autoGainDb - meanEnv);

        // 5: Ausgang
        const int readPos = (delayPos - latency + delaySize) % delaySize;
        float o = 0.0f;
        for (int c = 0; c < numChannels; ++c)
        {
            auto& ch = state[(size_t) c];
            auto* data = buffer.getWritePointer (c);
            inMax = juce::jmax (inMax, std::abs (data[i]));

            ch.delay[(size_t) delayPos] = data[i];
            const float x = ch.delay[(size_t) readPos];

            float wet = x * dyn::fromDb (mk + au * autoGainDb - ch.out);

            if (currentCharacter != c2::charOff || previousCharacter != c2::charOff)
            {
                const float now = saturate (currentCharacter, wet, dr);
                const float before = cf < 1.0f ? saturate (previousCharacter, wet, dr) : now;
                const float diff = before + cf * (now - before) - wet;
                ch.dcOut = diff - ch.dcIn + dcCoef * ch.dcOut;   // Gleichanteil der Färbung entfernen
                ch.dcIn = diff;
                wet += ch.dcOut;
            }

            float y = x + mx * (wet - x);
            if (lis > 0.0f)
                y += lis * (scSignal[c] - y);

            data[i] = y;
            o = juce::jmax (o, std::abs (y));
        }
        outMax = juce::jmax (outMax, o);
        delayPos = (delayPos + 1) % delaySize;
    }

    if (! charFade.isSmoothing())
        previousCharacter = currentCharacter;   // Überblendung fertig

    dyn::Meter::raise (meter.input, inMax);
    dyn::Meter::raise (meter.output, outMax);
    dyn::Meter::raise (meter.reduction, grMax);
    dyn::Meter::raise (meter.detector, detMax);
}
