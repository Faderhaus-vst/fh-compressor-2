#include "PbPlugin.h"
#include "Compressor2Dsp.h"
#include "ProEditor.h"

using namespace juce;

/**
    FH Compressor 2: großer Kompressor mit Stilen, Lookahead, Character, Auto-Gain, Stereo-Link,
    ziehbarem Sidechain-EQ und externem Sidechain-Eingang (zweiter Eingangsbus).
    Latenz = Lookahead (Standard 0).
*/
class Compressor2Processor : public pb::Processor
{
public:
    Compressor2Processor() : pb::Processor (createLayout())
    {
        // Der Kit-Rahmen legt nur Ein- und Ausgang an; der Sidechain-Bus kommt hier dazu.
        addingSidechain = true;
        addBus (true);
        addingSidechain = false;
    }

    static pb::Layout createLayout()
    {
        pb::Layout layout;
        layout.add (pb::choiceParam ("style", "param.style", c2::styleNames(), c2::clean));
        layout.add (pb::dbParam ("threshold", "param.threshold", -60.0f, 0.0f, -18.0f));
        layout.add (pb::floatParam ("ratio", "param.ratio", 1.0f, 100.0f, 4.0f, ":1", 4.0f, 1));
        layout.add (pb::dbParam ("knee", "param.knee", 0.0f, 48.0f, 6.0f));
        layout.add (pb::dbParam ("range", "param.range", 0.0f, 60.0f, 60.0f));
        layout.add (pb::msParam ("attack", "param.attack", 0.01f, 250.0f, 10.0f));
        layout.add (pb::msParam ("release", "param.release", 5.0f, 2500.0f, 150.0f));
        layout.add (pb::boolParam ("autoRelease", "param.autoRelease", false));
        layout.add (pb::msParam ("hold", "param.hold", 0.0f, 500.0f, 0.0f));
        layout.add (pb::floatParam ("lookahead", "param.lookahead", 0.0f, c2::maxLookaheadMs, 0.0f, "ms", 5.0f, 1));
        layout.add (pb::choiceParam ("character", "param.character", c2::characterNames(), c2::charOff));
        layout.add (pb::percentParam ("drive", "param.drive", 0.5f));
        layout.add (pb::dbParam ("makeup", "param.makeup", -24.0f, 24.0f, 0.0f));
        layout.add (pb::boolParam ("autoGain", "param.autoGain", true));
        layout.add (pb::percentParam ("mix", "param.mix", 1.0f));
        layout.add (pb::percentParam ("link", "param.link", 1.0f));
        layout.add (pb::choiceParam ("scSource", "param.scSource", c2::scSourceNames(), c2::internal));
        layout.add (pb::dbParam ("scGain", "param.scGain", -24.0f, 24.0f, 0.0f));
        layout.add (pb::boolParam ("scListen", "param.scListen", false));
        layout.add (pb::boolParam ("scHpOn", "param.scHpOn", false));
        layout.add (pb::hzParam ("scHpFreq", "param.scHpFreq", 20.0f, 2000.0f, 80.0f));
        layout.add (pb::boolParam ("scLpOn", "param.scLpOn", false));
        layout.add (pb::hzParam ("scLpFreq", "param.scLpFreq", 1000.0f, 20000.0f, 12000.0f));
        layout.add (pb::boolParam ("scBellOn", "param.scBellOn", false));
        layout.add (pb::hzParam ("scBellFreq", "param.scBellFreq", sceq::minHz, sceq::maxHz, 1000.0f));
        layout.add (pb::dbParam ("scBellGain", "param.scBellGain", -sceq::maxDb, sceq::maxDb, 6.0f));
        layout.add (pb::floatParam ("scBellQ", "param.scBellQ", 0.2f, 10.0f, 1.0f, {}, 1.0f, 2));
        return layout;
    }

    StringArray getEditorParameters() const override { return {}; }   // eigener Editor (createEditor)

    // Werks-Presets: je Kategorie von zurückhaltend bis extrem. Nur Abweichungen vom Standard
    // (Clean, Threshold -18, Ratio 4, Knee 6, Range 60, Attack 10, Release 150, Character aus, Auto-Gain an).
    // Stil: 0 Clean, 1 Opto, 2 Vocal, 3 Punch, 4 Bus, 5 Pumping. Character: 0 aus, 1 Röhre, 2 Band, 3 Transistor.
    std::vector<pb::Preset> getFactoryPresets() const override
    {
        return {
            { "Drums", "Snare mit Körper", { { "threshold", -22 }, { "ratio", 3 }, { "attack", 2 }, { "release", 80 } } },
            { "Drums", "Kick mit Punch",         { { "style", 3 }, { "threshold", -24 }, { "knee", 0 }, { "range", 8 }, { "attack", 25 }, { "release", 60 },
                                                   { "character", 3 }, { "drive", 30 } } },
            { "Drums", "Drumbus kleben",         { { "style", 4 }, { "threshold", -16 }, { "ratio", 2 }, { "knee", 12 }, { "attack", 30 }, { "release", 200 },
                                                   { "autoRelease", 1 }, { "character", 2 }, { "drive", 30 } } },
            { "Drums", "Raum zerquetschen",      { { "style", 3 }, { "threshold", -30 }, { "ratio", 10 }, { "knee", 24 }, { "range", 18 }, { "attack", 1 },
                                                   { "release", 100 }, { "autoRelease", 1 }, { "character", 2 }, { "drive", 60 }, { "makeup", 4 } } },
            { "Drums", "Parallel zerstört", { { "threshold", -40 }, { "ratio", 20 }, { "knee", 0 }, { "attack", 0.5f }, { "release", 60 },
                                                   { "character", 3 }, { "drive", 80 }, { "mix", 35 } } },

            { "Bass", "Bass gleichmäßig", { { "style", 1 }, { "threshold", -22 }, { "ratio", 3 }, { "knee", 12 }, { "attack", 15 }, { "release", 200 },
                                                   { "autoRelease", 1 } } },
            { "Bass", "Bass mit Punch",          { { "style", 3 }, { "threshold", -20 }, { "knee", 4 }, { "attack", 30 }, { "release", 80 } } },
            { "Bass", "808 im Zaum",             { { "threshold", -14 }, { "ratio", 8 }, { "attack", 3 }, { "release", 300 }, { "hold", 10 }, { "lookahead", 2 } } },

            { "Gesang", "Gesang sanft reiten",   { { "style", 2 }, { "threshold", -20 }, { "ratio", 2 }, { "knee", 18 }, { "attack", 5 }, { "autoRelease", 1 } } },
            { "Gesang", "Gesang nach vorn",      { { "style", 2 }, { "threshold", -26 }, { "knee", 18 }, { "attack", 1 }, { "release", 80 }, { "lookahead", 2 } } },
            { "Gesang", "Sprache Broadcast",     { { "threshold", -28 }, { "ratio", 6 }, { "knee", 9 }, { "attack", 3 }, { "release", 100 }, { "lookahead", 2 },
                                                   { "scHpOn", 1 }, { "scHpFreq", 120 }, { "makeup", 3 } } },

            { "Gitarre", "Akustik ruhig",           { { "style", 1 }, { "threshold", -20 }, { "ratio", 2.5f }, { "knee", 12 }, { "attack", 15 }, { "release", 200 },
                                                   { "autoRelease", 1 } } },
            { "Keys", "Keys flach",              { { "threshold", -24 }, { "knee", 12 }, { "attack", 8 }, { "release", 250 } } },

            { "Bus", "Master transparent",       { { "threshold", -10 }, { "ratio", 1.5f }, { "knee", 24 }, { "attack", 30 }, { "release", 400 }, { "autoRelease", 1 },
                                                   { "lookahead", 5 }, { "scHpOn", 1 }, { "scHpFreq", 60 } } },
            { "Bus", "Mixbus kleben",            { { "style", 4 }, { "threshold", -14 }, { "ratio", 2 }, { "knee", 24 }, { "attack", 30 }, { "release", 300 },
                                                   { "autoRelease", 1 }, { "scHpOn", 1 }, { "scHpFreq", 90 } } },

            { "Kreativ", "Pumpen",               { { "style", 5 }, { "threshold", -30 }, { "ratio", 8 }, { "attack", 1 }, { "release", 250 }, { "makeup", 4 } } },
            { "Kreativ", "Radio-Kompressor",     { { "threshold", -36 }, { "ratio", 20 }, { "knee", 0 }, { "attack", 0.5f }, { "release", 50 },
                                                   { "character", 3 }, { "drive", 80 }, { "scHpOn", 1 }, { "scHpFreq", 300 }, { "makeup", 8 } } },
        };
    }
    // Akzent der Profi-Linie (palette.json): FH Compressor 2
    Colour getPluginColour() const override { return pb::pro::accentFor ("Compressor 2").dark; }

    // Editor der FH Profi-Linie (Source/ProEditor.h). Editor-Bild ohne Host (PB_DEMO): echter DSP-Lauf als Verlauf.
    AudioProcessorEditor* createEditor() override
    {
        const bool demo = SystemStats::getEnvironmentVariable ("PB_DEMO", {}).isNotEmpty();
        return new c2ui::Editor (*this, [this] { return takeFrame (dsp.meter); }, demo ? demoFrames() : std::vector<c2ui::Frame> {});
    }

    //--- Sidechain-Bus ---------------------------------------------------------------
    bool canAddBus (bool isInput) const override { return isInput && addingSidechain; }
    bool canRemoveBus (bool) const override { return false; }

    bool isBusesLayoutSupported (const BusesLayout& layouts) const override
    {
        const auto& out = layouts.getMainOutputChannelSet();
        if (! ((out == AudioChannelSet::mono() || out == AudioChannelSet::stereo()) && layouts.getMainInputChannelSet() == out))
            return false;
        if (layouts.inputBuses.size() > 1)
        {
            const auto& sc = layouts.getChannelSet (true, 1);
            return sc.isDisabled() || sc == AudioChannelSet::mono() || sc == AudioChannelSet::stereo();
        }
        return true;
    }

    using pb::Processor::processBlock;
    void processBlock (AudioBuffer<float>& buffer, MidiBuffer& midi) override
    {
        const int n = buffer.getNumSamples();
        scChannels = 0;
        if (getBusCount (true) > 1)
            if (auto* bus = getBus (true, 1); bus != nullptr && bus->isEnabled() && bus->getNumberOfChannels() > 0)
            {
                auto sc = getBusBuffer (buffer, true, 1);
                scChannels = jmin (2, sc.getNumChannels());
                scBuffer.setSize (2, jmax (n, scBuffer.getNumSamples()), true, false, true);
                for (int ch = 0; ch < scChannels; ++ch)
                    scBuffer.copyFrom (ch, 0, sc, ch, 0, n);
            }
        scSamples = n;

        // dem Kit-Rahmen nur den Hauptbus geben (Bypass, Latenzausgleich, Pegel)
        auto main = getBusBuffer (buffer, false, 0);
        pb::Processor::processBlock (main, midi);
    }

    //--- DSP --------------------------------------------------------------------------
    void prepareDsp (double newSampleRate, int maxBlockSize, int numChannels) override
    {
        dsp.prepare (newSampleRate, maxBlockSize, numChannels);
        scBuffer.setSize (2, jmax (1, maxBlockSize));
        scBuffer.clear();
        setDspLatency (Compressor2Dsp::lookaheadSamples (param ("lookahead"), newSampleRate));
    }

    void resetDsp() override { dsp.reset(); }

    void processDsp (AudioBuffer<float>& buffer) override
    {
        if (scChannels > 0 && scSamples == buffer.getNumSamples())
        {
            AudioBuffer<float> sc (scBuffer.getArrayOfWritePointers(), scChannels, buffer.getNumSamples());
            dsp.process (buffer, &sc, settings());
        }
        else
        {
            dsp.process (buffer, nullptr, settings());
        }
        setDspLatency (dsp.getLatencySamples());
    }

protected:
    bool canApplyBusCountChange (bool isInput, bool isAdding, BusProperties& props) override
    {
        if (! (isInput && isAdding && addingSidechain))
            return false;
        props.busName = "Sidechain";
        props.defaultLayout = AudioChannelSet::stereo();
        props.isActivatedByDefault = true;
        return true;
    }

private:
    Compressor2Dsp::Settings settings() const
    {
        Compressor2Dsp::Settings s;
        s.style = roundToInt (param ("style"));
        s.thresholdDb = param ("threshold");
        s.ratio = param ("ratio");
        s.kneeDb = param ("knee");
        s.rangeDb = param ("range");
        s.attackMs = param ("attack");
        s.releaseMs = param ("release");
        s.autoRelease = param ("autoRelease") > 0.5f;
        s.holdMs = param ("hold");
        s.lookaheadMs = param ("lookahead");
        s.character = roundToInt (param ("character"));
        s.drive = param ("drive");
        s.makeupDb = param ("makeup");
        s.autoGain = param ("autoGain") > 0.5f;
        s.mix = param ("mix");
        s.link = param ("link");
        s.scSource = roundToInt (param ("scSource"));
        s.scGainDb = param ("scGain");
        s.scListen = param ("scListen") > 0.5f;
        s.eq.hpOn = param ("scHpOn") > 0.5f;
        s.eq.hpHz = param ("scHpFreq");
        s.eq.lpOn = param ("scLpOn") > 0.5f;
        s.eq.lpHz = param ("scLpFreq");
        s.eq.bellOn = param ("scBellOn") > 0.5f;
        s.eq.bellHz = param ("scBellFreq");
        s.eq.bellDb = param ("scBellGain");
        s.eq.bellQ = param ("scBellQ");
        return s;
    }

    static c2ui::Frame takeFrame (Compressor2Dsp::Meter& m)
    {
        c2ui::Frame f;
        f.inDb = dyn::toDb (m.input.exchange (0.0f));
        f.outDb = dyn::toDb (m.output.exchange (0.0f));
        f.grDb = m.reduction.exchange (0.0f);
        f.detDb = dyn::toDb (m.detector.exchange (0.0f));
        f.scDb = f.detDb;
        return f;
    }

    /** Editor-Bild ohne Host: echter DSP-Lauf über ein Testsignal (Schläge + Ton mit wechselnder Lautstärke). */
    std::vector<c2ui::Frame> demoFrames()
    {
        constexpr double sr = 48000.0;
        const int hop = (int) (sr / 30.0);
        Compressor2Dsp demo;
        demo.prepare (sr, hop, 2);
        const auto s = settings();
        Random rng (7);
        AudioBuffer<float> block (2, hop);
        std::vector<c2ui::Frame> frames;
        for (int start = 0; start < (int) (sr * 6.0); start += hop)
        {
            for (int i = 0; i < hop; ++i)
            {
                const double t = (start + i) / sr;
                const double beat = std::fmod (t, 0.5);
                const double phrase = 0.06 + 0.22 * (0.5 + 0.5 * std::sin (MathConstants<double>::twoPi * t / 3.0));
                double x = phrase * std::sin (MathConstants<double>::twoPi * 220.0 * t);
                x += 0.75 * std::exp (-beat / 0.08) * std::sin (MathConstants<double>::twoPi * 55.0 * beat);
                x += 0.25 * std::exp (-beat / 0.01) * (rng.nextFloat() * 2.0f - 1.0f);
                if (t > 4.6 && t < 5.2)
                    x *= 0.02;
                block.setSample (0, i, (float) x);
                block.setSample (1, i, (float) x);
            }
            demo.process (block, nullptr, s);
            frames.push_back (takeFrame (demo.meter));
        }
        return frames;
    }

    Compressor2Dsp dsp;
    AudioBuffer<float> scBuffer { 2, 512 };
    int scChannels = 0, scSamples = 0;
    bool addingSidechain = false;
};

AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Compressor2Processor(); }
