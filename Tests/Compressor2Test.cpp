// Messprogramm für FH Compressor 2 - läuft im Release-CI, Release nur wenn alles grün ist.
#include "Compressor2Dsp.h"
#include "PbTest.h"
#include <functional>

using Settings = Compressor2Dsp::Settings;

namespace
{
    constexpr double sr = 48000.0;

    /** Erzeugt einen Sinus mit durchgehender Phase und schickt ihn in kleinen Blöcken durch den DSP. */
    struct Runner
    {
        Compressor2Dsp dsp;
        juce::int64 n = 0;
        double hz = 1000.0, rateHz = sr;

        explicit Runner (double rate = sr) : rateHz (rate) { dsp.prepare (rate, 512, 2); }

        /** amp: Spitze; gr: Absenkung nach jedem Block; Rückgabe: Spitze des letzten Blocks. */
        float run (const Settings& s, float amp, double seconds, std::vector<float>* gr = nullptr, int block = 1,
                   int channels = 2, float ampRight = -1.0f)
        {
            const int total = (int) (seconds * rateHz);
            juce::AudioBuffer<float> b (channels, block);
            float lastPeak = 0.0f;
            for (int done = 0; done < total; done += block)
            {
                for (int i = 0; i < block; ++i, ++n)
                {
                    const float v = (float) std::sin (juce::MathConstants<double>::twoPi * hz * (double) n / rateHz);
                    b.setSample (0, i, amp * v);
                    if (channels > 1)
                        b.setSample (1, i, (ampRight < 0.0f ? amp : ampRight) * v);
                }
                dsp.process (b, s);
                lastPeak = pbtest::peak (b);
                if (gr != nullptr)
                    gr->push_back (dsp.getReductionDb());
            }
            return lastPeak;
        }
    };

    float dbToAmp (float db) { return juce::Decibels::decibelsToGain (db); }

    /** Zeit in ms, bis die Absenkung 'level' erstmals erreicht (steigend) bzw. unterschreitet (fallend). */
    float timeTo (const std::vector<float>& gr, float level, bool rising)
    {
        for (size_t i = 0; i < gr.size(); ++i)
            if (rising ? gr[i] >= level : gr[i] <= level)
                return (float) ((double) (i + 1) * 1000.0 / sr);
        return 1.0e9f;
    }

    Settings base()
    {
        Settings s;
        s.thresholdDb = -30.0f;
        s.ratio = 4.0f;
        s.kneeDb = 0.0f;
        s.attackMs = 1.0f;
        s.releaseMs = 50.0f;
        return s;
    }
}

int main()
{
    pbtest::Report r ("FH Compressor 2");

    //--- Grundsätzliches -------------------------------------------------------------
    {
        Compressor2Dsp dsp;
        dsp.prepare (sr, 512, 2);
        Settings s;
        s.autoGain = true;
        s.character = c2::tube;
        auto x = pbtest::silence (0.5, sr);
        dsp.process (x, s);
        r.check (pbtest::peak (x) < 1.0e-6f, "Stille bleibt still (Auto-Gain und Character an)");
    }
    {
        // unter dem Knie, Makeup 0, Mix 100 %, Character aus: Ausgang bitgenau der Eingang
        Compressor2Dsp dsp;
        dsp.prepare (sr, 512, 2);
        Settings s;
        s.thresholdDb = -6.0f;
        s.kneeDb = 6.0f;
        s.autoGain = true;
        auto x = pbtest::sine (440.0, 0.5, sr, dbToAmp (-20.0f));
        auto ref = x;
        dsp.process (x, s);
        float diff = 0.0f;
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < x.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (x.getSample (ch, i) - ref.getSample (ch, i)));
        r.check (diff == 0.0f, "unter dem Knie: Ausgang bitgenau gleich dem Eingang");
    }

    //--- Kennlinie: Ratio, Knie, Range - in allen Stilen ------------------------------
    {
        struct Case { float ratio, knee, range; };
        const Case cases[] = { { 4.0f, 0.0f, 60.0f }, { 2.0f, 12.0f, 60.0f }, { 10.0f, 6.0f, 60.0f }, { 20.0f, 0.0f, 6.0f } };
        for (int style = 0; style < c2::numStyles; ++style)
        {
            float worst = 0.0f, worstOut = 0.0f;
            for (const auto& c : cases)
            {
                for (float level = -48.0f; level <= 0.0f; level += 4.0f)
                {
                    Runner run;
                    auto s = base();
                    s.style = style;
                    s.ratio = c.ratio;
                    s.kneeDb = c.knee;
                    s.rangeDb = c.range;
                    s.releaseMs = 20.0f;
                    const float outPeak = run.run (s, dbToAmp (level), 0.8, nullptr, 480);
                    const float expected = Compressor2Dsp::staticReductionDb (level, s);
                    worst = juce::jmax (worst, std::abs (run.dsp.getReductionDb() - expected));
                    worstOut = juce::jmax (worstOut, std::abs (pbtest::toDb (outPeak) - (level - expected)));
                }
            }
            r.check (worst < 0.3f && worstOut < 0.35f,
                     "Kennlinie " + c2::styleNames()[style] + ": Absenkung = Ratio/Knie/Range (größte Abweichung "
                         + pbtest::fmt (worst) + " dB, Ausgangspegel " + pbtest::fmt (worstOut) + " dB)");
        }

        // unabhängig von der Formel nachgerechnet: harte Kennlinie, 10 dB über der Schwelle bei 4:1 = 7,5 dB Absenkung
        Runner run;
        auto s = base();
        run.run (s, dbToAmp (-20.0f), 0.5, nullptr, 480);
        r.check (pbtest::near (run.dsp.getReductionDb(), 7.5f, 0.15f),
                 "4:1, 10 dB über Threshold: 7,5 dB Absenkung (gemessen " + pbtest::fmt (run.dsp.getReductionDb()) + ")");

        // weiches Knie: genau auf der Schwelle bei 12 dB Knie und 4:1 -> 0,75 * 12 / 8 = 1,125 dB
        Runner run2;
        s.kneeDb = 12.0f;
        run2.run (s, dbToAmp (-30.0f), 0.5, nullptr, 480);
        r.check (pbtest::near (run2.dsp.getReductionDb(), 1.125f, 0.12f),
                 "Knie 12 dB: auf der Schwelle 1,125 dB Absenkung (gemessen " + pbtest::fmt (run2.dsp.getReductionDb(), 3) + ")");
    }

    //--- Attack und Release (Clean) -----------------------------------------------------
    {
        const float attacks[] = { 1.0f, 10.0f, 50.0f };
        for (float a : attacks)
        {
            Runner run;
            auto s = base();
            s.attackMs = a;
            run.run (s, dbToAmp (-40.0f), 0.3);
            std::vector<float> gr;
            run.run (s, dbToAmp (-10.0f), 0.6, &gr);   // Ziel 15 dB
            const float t = timeTo (gr, 15.0f * 0.632f, true);
            r.check (pbtest::near (t, a, 0.06f * a + 0.3f),
                     "Attack " + pbtest::fmt (a, 0) + " ms: 63 % nach " + pbtest::fmt (t) + " ms");
        }

        const float releases[] = { 20.0f, 100.0f, 500.0f };
        for (float rel : releases)
        {
            Runner run;
            auto s = base();
            s.releaseMs = rel;
            run.run (s, dbToAmp (-10.0f), 0.5);
            const float start = run.dsp.getReductionDb();
            std::vector<float> gr;
            run.run (s, dbToAmp (-40.0f), 3.0, &gr);
            const float t = timeTo (gr, start * 0.368f, false);
            const float expected = (float) Compressor2Dsp::peakWindowMs + rel;   // Spitzenfenster läuft erst leer
            r.check (pbtest::near (t, expected, 0.04f * rel + 0.5f),
                     "Release " + pbtest::fmt (rel, 0) + " ms: 63 % nach " + pbtest::fmt (t) + " ms (erwartet "
                         + pbtest::fmt (expected, 1) + " = 5 ms Fenster + Release)");
        }

        // Hold hält die Absenkung vor dem Release
        Runner run;
        auto s = base();
        s.releaseMs = 100.0f;
        s.holdMs = 50.0f;
        run.run (s, dbToAmp (-10.0f), 0.5);
        const float start = run.dsp.getReductionDb();
        std::vector<float> gr;
        run.run (s, dbToAmp (-40.0f), 2.0, &gr);
        const float t = timeTo (gr, start * 0.368f, false);
        r.check (pbtest::near (t, 155.0f, 4.5f), "Hold 50 ms + Release 100 ms: 63 % nach " + pbtest::fmt (t) + " ms (erwartet 155)");
        r.check (gr[(size_t) (0.050 * sr)] > start - 0.05f, "Hold: nach 50 ms noch volle Absenkung");
    }

    //--- Auto-Release: nach langer Absenkung langsamer als nach kurzer Spitze ----------
    {
        const auto releaseAfter = [] (double burstSeconds)
        {
            Runner run;
            auto s = base();
            s.releaseMs = 100.0f;
            s.autoRelease = true;
            run.run (s, dbToAmp (-40.0f), 0.2);
            run.run (s, dbToAmp (-10.0f), burstSeconds);
            const float start = run.dsp.getReductionDb();
            std::vector<float> gr;
            run.run (s, dbToAmp (-40.0f), 3.0, &gr);
            return timeTo (gr, start * 0.368f, false);
        };
        const float shortRel = releaseAfter (0.03), longRel = releaseAfter (2.0);
        r.check (longRel > 2.0f * shortRel, "Auto-Release: nach 30 ms Spitze " + pbtest::fmt (shortRel, 0) + " ms, nach 2 s "
                                               + pbtest::fmt (longRel, 0) + " ms");
    }

    //--- Stile unterscheiden sich im Zeitverhalten -------------------------------------
    {
        const auto grAfter = [] (int style, double ms)
        {
            Runner run;
            auto s = base();
            s.style = style;
            s.attackMs = 10.0f;
            run.run (s, dbToAmp (-40.0f), 0.2);
            run.run (s, dbToAmp (-10.0f), ms * 0.001);
            return run.dsp.getReductionDb();
        };
        const float punch = grAfter (c2::punch, 5.0), clean = grAfter (c2::clean, 5.0);
        r.check (punch < clean * 0.7f, "Punch: lässt den Anschlag länger durch (nach 5 ms " + pbtest::fmt (punch, 1)
                                          + " dB statt " + pbtest::fmt (clean, 1) + " dB)");

        const auto releaseOf = [] (int style)
        {
            Runner run;
            auto s = base();
            s.style = style;
            s.releaseMs = 100.0f;
            run.run (s, dbToAmp (-10.0f), 0.5);
            std::vector<float> gr;
            run.run (s, dbToAmp (-40.0f), 3.0, &gr);
            return std::make_pair (timeTo (gr, 3.0f, false), timeTo (gr, 1.0f, false));
        };
        const auto cleanRel = releaseOf (c2::clean), opto = releaseOf (c2::opto), pump = releaseOf (c2::pumping);
        r.check (opto.second > 1.5f * cleanRel.second, "Opto: lange Ausklingphase (auf 1 dB nach " + pbtest::fmt (opto.second, 0)
                                                          + " ms, Clean " + pbtest::fmt (cleanRel.second, 0) + " ms)");
        r.check (pump.first < 0.75f * cleanRel.first && pump.second < cleanRel.second,
                 "Pumping: federt aus tiefer Absenkung schneller zurück (3 dB nach " + pbtest::fmt (pump.first, 0) + " ms, 1 dB nach "
                     + pbtest::fmt (pump.second, 0) + " ms; Clean " + pbtest::fmt (cleanRel.first, 0) + " / "
                     + pbtest::fmt (cleanRel.second, 0) + " ms)");
    }

    //--- Auto-Gain hält den Pegel ------------------------------------------------------
    {
        const float levels[] = { -20.0f, -10.0f, 0.0f };
        for (float level : levels)
        {
            Runner run;
            auto s = base();
            s.autoGain = true;
            s.kneeDb = 6.0f;
            const float out = run.run (s, dbToAmp (level), 10.0, nullptr, 480);
            const float gr = run.dsp.getReductionDb();
            r.check (pbtest::near (pbtest::toDb (out), level, 0.15f) && gr > 5.0f,
                     "Auto-Gain bei " + pbtest::fmt (level, 0) + " dBFS: Ausgang " + pbtest::fmt (pbtest::toDb (out)) + " dBFS bei "
                         + pbtest::fmt (gr, 1) + " dB Absenkung");
        }

        // Makeup kommt obendrauf
        Runner run;
        auto s = base();
        s.makeupDb = 3.0f;
        const float out = run.run (s, dbToAmp (-20.0f), 0.5, nullptr, 480);
        r.check (pbtest::near (pbtest::toDb (out), -20.0f - 7.5f + 3.0f, 0.15f), "Makeup +3 dB: Ausgang " + pbtest::fmt (pbtest::toDb (out)));
    }

    //--- Lookahead und Latenz ----------------------------------------------------------
    {
        const float aheads[] = { 0.0f, 1.0f, 5.0f, 20.0f };
        for (float ms : aheads)
        {
            Compressor2Dsp dsp;
            dsp.prepare (sr, 4096, 2);
            Settings s;
            s.lookaheadMs = ms;
            s.thresholdDb = 0.0f;
            auto x = pbtest::impulse (4096, 10);
            x.applyGain (0.5f);
            dsp.process (x, s);
            const int expected = (int) std::lround (ms * 0.001 * sr);
            const int at = pbtest::indexOfPeak (x) - 10;
            r.check (dsp.getLatencySamples() == expected && at == expected && pbtest::near (pbtest::peak (x), 0.5f, 1.0e-6f),
                     "Lookahead " + pbtest::fmt (ms, 0) + " ms: Latenz gemeldet " + juce::String (dsp.getLatencySamples())
                         + ", Impuls bei " + juce::String (at) + " Samples (erwartet " + juce::String (expected) + ")");
        }

        // Lookahead fängt den Anschlag: Überschwinger nach einem Sprung deutlich kleiner
        const auto overshoot = [] (float aheadMs)
        {
            Runner run;
            auto s = base();
            s.ratio = 20.0f;
            s.attackMs = 0.5f;
            s.lookaheadMs = aheadMs;
            run.run (s, dbToAmp (-40.0f), 0.2, nullptr, 48);
            float m = 0.0f;
            for (int k = 0; k < 20; ++k)
                m = juce::jmax (m, run.run (s, dbToAmp (-6.0f), 0.001, nullptr, 48));
            return pbtest::toDb (m);
        };
        const float without = overshoot (0.0f), with = overshoot (5.0f);
        r.check (with < without - 6.0f, "Lookahead 5 ms: Spitze nach Sprung " + pbtest::fmt (with, 1) + " dBFS statt "
                                            + pbtest::fmt (without, 1) + " dBFS");
    }

    //--- Range ---------------------------------------------------------------------------
    {
        Runner run;
        auto s = base();
        s.ratio = 100.0f;
        s.rangeDb = 6.0f;
        run.run (s, dbToAmp (0.0f), 0.5, nullptr, 480);
        r.check (pbtest::near (run.dsp.getReductionDb(), 6.0f, 0.05f), "Range 6 dB begrenzt die Absenkung (gemessen "
                                                                         + pbtest::fmt (run.dsp.getReductionDb()) + ")");
    }

    //--- Stereo-Link ---------------------------------------------------------------------
    {
        for (float link : { 1.0f, 0.0f, 0.5f })
        {
            Runner run;
            auto s = base();
            s.link = link;
            run.run (s, dbToAmp (-10.0f), 0.5, nullptr, 480, 2, dbToAmp (-50.0f));
            const float left = run.dsp.getReductionDb (0), right = run.dsp.getReductionDb (1);
            const bool ok = link == 1.0f ? pbtest::near (right, left, 0.01f)
                          : link == 0.0f ? (right < 0.01f && left > 14.0f)
                                         : (right > 3.0f && right < left - 3.0f);
            r.check (ok, "Stereo-Link " + pbtest::fmt (link * 100.0f, 0) + " %: links " + pbtest::fmt (left, 1) + " dB, rechts "
                             + pbtest::fmt (right, 1) + " dB");
        }
    }

    //--- Externer Sidechain --------------------------------------------------------------
    {
        Compressor2Dsp dsp;
        dsp.prepare (sr, 512, 2);
        auto s = base();
        s.scSource = c2::external;
        auto mainSig = pbtest::sine (440.0, 0.5, sr, dbToAmp (-40.0f));
        auto key = pbtest::sine (100.0, 0.5, sr, dbToAmp (-10.0f));
        dsp.process (mainSig, &key, s);
        const float ducked = dsp.getReductionDb();
        r.check (pbtest::near (ducked, 15.0f, 0.3f) && pbtest::near (pbtest::peakDb (mainSig, mainSig.getNumSamples() - 4800), -55.0f, 0.4f),
                 "externer Sidechain: lauter Schlüssel senkt das leise Signal um " + pbtest::fmt (ducked, 1) + " dB");

        Compressor2Dsp internal;
        internal.prepare (sr, 512, 2);
        s.scSource = c2::internal;
        auto again = pbtest::sine (440.0, 0.5, sr, dbToAmp (-40.0f));
        internal.process (again, &key, s);
        r.check (internal.getReductionDb() < 0.001f, "interner Sidechain: Schlüssel wird nicht beachtet");

        // Mono-Hauptsignal, Stereo-Sidechain
        Compressor2Dsp mono;
        mono.prepare (sr, 512, 1);
        s.scSource = c2::external;
        auto m1 = pbtest::sine (440.0, 0.5, sr, dbToAmp (-40.0f), 1);
        mono.process (m1, &key, s);
        r.check (pbtest::near (mono.getReductionDb(), 15.0f, 0.3f) && pbtest::allFinite (m1), "Mono-Bus mit Stereo-Sidechain");

        // SC-Gain hebt den Schlüssel an
        Compressor2Dsp boosted;
        boosted.prepare (sr, 512, 2);
        s.scGainDb = 10.0f;
        auto m2 = pbtest::sine (440.0, 0.5, sr, dbToAmp (-40.0f));
        boosted.process (m2, &key, s);
        r.check (pbtest::near (boosted.getReductionDb(), 22.5f, 0.4f), "SC-Gain +10 dB: Absenkung " + pbtest::fmt (boosted.getReductionDb(), 1) + " dB");

        // SC hören: Ausgang = Schlüssel
        Compressor2Dsp listen;
        listen.prepare (sr, 512, 2);
        s.scGainDb = 0.0f;
        s.scListen = true;
        auto m3 = pbtest::sine (440.0, 0.5, sr, dbToAmp (-40.0f));
        listen.process (m3, &key, s);
        r.check (pbtest::near (pbtest::peakDb (m3, m3.getNumSamples() - 4800), -10.0f, 0.1f), "SC hören: Ausgang ist das Erkennungssignal");

        // externer Sidechain gewählt, aber kein Bus vorhanden: intern weiter
        Compressor2Dsp fallback;
        fallback.prepare (sr, 512, 2);
        s.scListen = false;
        auto m4 = pbtest::sine (440.0, 0.5, sr, dbToAmp (-10.0f));
        fallback.process (m4, nullptr, s);
        r.check (pbtest::near (fallback.getReductionDb(), 15.0f, 0.3f), "Extern ohne Sidechain-Bus: arbeitet intern weiter");
    }

    //--- Sidechain-EQ --------------------------------------------------------------------
    {
        sceq::Settings e;
        e.hpOn = true;
        e.hpHz = 1000.0f;
        r.check (pbtest::near (sceq::responseDb (e, 1000.0, sr), -3.01f, 0.05f) && sceq::responseDb (e, 100.0, sr) < -38.0f,
                 "SC-EQ Hochpass 1 kHz: -3 dB bei 1 kHz, " + pbtest::fmt (sceq::responseDb (e, 100.0, sr), 1) + " dB bei 100 Hz");
        e = {};
        e.bellOn = true;
        e.bellHz = 3000.0f;
        e.bellDb = 9.0f;
        r.check (pbtest::near (sceq::responseDb (e, 3000.0, sr), 9.0f, 0.05f) && pbtest::near (sceq::responseDb (e, 50.0, sr), 0.0f, 0.1f),
                 "SC-EQ Glocke +9 dB bei 3 kHz");

        // Wirkung im Kompressor: tiefer Ton, Hochpass 1 kHz -> kaum Absenkung; Glocke +9 dB bei 1 kHz -> mehr
        const auto grWith = [] (sceq::Settings eqs, double hz)
        {
            Runner run;
            run.hz = hz;
            auto s = base();
            s.eq = eqs;
            run.run (s, dbToAmp (-10.0f), 0.8, nullptr, 480);
            return run.dsp.getReductionDb();
        };
        sceq::Settings hp;
        hp.hpOn = true;
        hp.hpHz = 1000.0f;
        const float plain = grWith ({}, 100.0), filtered = grWith (hp, 100.0);
        r.check (filtered < 1.0f && plain > 14.0f, "Hochpass im Sidechain: 100-Hz-Ton senkt nur " + pbtest::fmt (filtered, 2)
                                                      + " dB statt " + pbtest::fmt (plain, 1) + " dB");
        sceq::Settings bell;
        bell.bellOn = true;
        bell.bellHz = 1000.0f;
        bell.bellDb = 9.0f;
        const float boosted = grWith (bell, 1000.0);
        r.check (pbtest::near (boosted, 15.0f + 9.0f * 0.75f, 0.3f), "Glocke +9 dB im Sidechain: Absenkung " + pbtest::fmt (boosted, 2)
                                                                       + " dB (erwartet 21,75)");
    }

    //--- Dry/Wet und Character ----------------------------------------------------------
    {
        for (float ahead : { 0.0f, 5.0f })
        {
            Compressor2Dsp dsp;
            dsp.prepare (sr, 48000, 2);
            auto s = base();
            s.mix = 0.0f;
            s.lookaheadMs = ahead;
            s.character = c2::tape;
            auto x = pbtest::noise (0.5, sr, 0.9f);
            auto ref = x;
            dsp.process (x, s);
            const int lat = dsp.getLatencySamples();
            float diff = 0.0f;
            for (int i = lat; i < x.getNumSamples(); ++i)
                diff = juce::jmax (diff, std::abs (x.getSample (0, i) - ref.getSample (0, i - lat)));
            r.check (diff < 1.0e-6f, "Dry/Wet 0 %: unverändertes (um die Latenz verzögertes) Signal, Lookahead " + pbtest::fmt (ahead, 0) + " ms");
        }

        // Character: leise Signale bleiben im Pegel, laute werden gefärbt
        for (int type = c2::tube; type <= c2::transistor; ++type)
        {
            Runner quiet, loud;
            auto s = base();
            s.thresholdDb = 0.0f;
            s.character = type;
            s.drive = 0.6f;
            const float q = pbtest::toDb (quiet.run (s, dbToAmp (-40.0f), 0.5, nullptr, 480));
            const float l = pbtest::toDb (loud.run (s, dbToAmp (-1.0f), 0.5, nullptr, 480));
            r.check (pbtest::near (q, -40.0f, 0.1f) && l < -1.3f,
                     "Character " + c2::characterNames()[type] + ": -40 dBFS -> " + pbtest::fmt (q) + ", -1 dBFS -> " + pbtest::fmt (l));
        }
    }

    //--- Keine Knackser bei Parameteränderungen -----------------------------------------
    {
        Compressor2Dsp dsp;
        dsp.prepare (sr, 480, 2);
        auto s = base();
        s.kneeDb = 6.0f;
        auto x = pbtest::sine (200.0, 2.0, sr, dbToAmp (-12.0f));
        for (int start = 0, block = 0; start < x.getNumSamples(); start += 480, ++block)
        {
            // jeder 10. Block springt: Threshold, Ratio, Makeup, Mix, Character, Link
            if (block % 10 == 5)
            {
                s.thresholdDb = s.thresholdDb < -20.0f ? -6.0f : -40.0f;
                s.ratio = s.ratio < 5.0f ? 20.0f : 2.0f;
                s.makeupDb = s.makeupDb > 0.0f ? 0.0f : 6.0f;
                s.mix = s.mix > 0.5f ? 0.3f : 1.0f;
                s.character = (s.character + 1) % 4;
                s.link = 1.0f - s.link;
            }
            juce::AudioBuffer<float> view (x.getArrayOfWritePointers(), 2, start, 480);
            dsp.process (view, s);
        }
        const float worst = pbtest::maxStep (x);
        // ein -12-dBFS-Sinus bei 200 Hz ändert sich pro Sample höchstens um 2*pi*200/48000*0,25 = 0,0066 (+6 dB: 0,013)
        r.check (worst < 0.02f, "Sprünge von Threshold/Ratio/Makeup/Mix/Character/Link: größter Schritt " + pbtest::fmt (worst, 4));
    }

    //--- Keine NaN / Inf -------------------------------------------------------------------
    {
        bool ok = true;
        for (double rate : { 44100.0, 48000.0, 96000.0 })
            for (int style = 0; style < c2::numStyles; ++style)
            {
                Compressor2Dsp dsp;
                dsp.prepare (rate, (int) rate, 2);
                Settings s;
                s.style = style;
                s.thresholdDb = -60.0f;
                s.ratio = 100.0f;
                s.kneeDb = 48.0f;
                s.attackMs = 0.005f;
                s.releaseMs = 5.0f;
                s.autoRelease = true;
                s.holdMs = 500.0f;
                s.lookaheadMs = 20.0f;
                s.character = style % 4;
                s.drive = 1.0f;
                s.makeupDb = 24.0f;
                s.autoGain = true;
                s.scGainDb = 24.0f;
                s.eq.hpOn = s.eq.lpOn = s.eq.bellOn = true;
                s.eq.hpHz = 20000.0f;
                s.eq.lpHz = 20.0f;
                s.eq.bellHz = 20000.0f;
                s.eq.bellDb = 24.0f;
                s.eq.bellQ = 10.0f;
                auto n = pbtest::noise (1.0, rate, 4.0f);
                dsp.process (n, s);
                auto quiet = pbtest::silence (1.0, rate);
                quiet.setSample (0, 100, 1.0e-30f);
                dsp.process (quiet, s);
                ok = ok && pbtest::allFinite (n) && pbtest::allFinite (quiet);
            }
        r.check (ok, "keine NaN/Inf: alle Stile, Extremwerte, 44,1/48/96 kHz");
    }

    return r.finish();
}
