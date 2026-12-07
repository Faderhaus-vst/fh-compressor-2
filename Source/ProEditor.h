#pragma once

// FH Compressor 2 im Look der FH Profi-Linie (kit/FhPro.h). Vorlage: profi-linie-handoff, Abschnitt "FH Compressor 2",
// mockups/quelle/Compressor2.dc.html (Maße in Design-Pixeln des Inhalts 960 x 520).
//
//   oben links  Pegelverlauf: Eingang graue Fläche, Ausgang Linie, Absenkung von oben (bis 24 dB), Threshold-Linie
//               mit Chip (senkrecht ziehen)
//   oben rechts Kennlinie: Punkt waagerecht = Threshold, senkrecht = Ratio, Mausrad = Knee
//   rechts      GR-Balken mit Wert
//   unten       Konsole: Threshold als Ring, Ratio/Attack/Release/Makeup/Dry-Wet, Style und Character als Dropdowns,
//               Knee/Range/Hold/Lookahead/Drive/Stereo Link als Bogenschieber, AUTO an Release und Makeup,
//               Leiste "Side Chain" (Quelle, SC-Gain, HP/LP/Glocke, Listen)

#include "FhPro.h"
#include "Compressor2Dsp.h"
#include <functional>
#include <vector>

namespace c2ui
{
    namespace pro = pb::pro;

    struct Frame
    {
        float inDb = -100.0f, outDb = -100.0f, grDb = 0.0f, detDb = -100.0f, scDb = -100.0f;
    };

    inline float get (juce::AudioProcessorValueTreeState& p, const juce::String& id)
    {
        auto* v = p.getRawParameterValue (id);
        return v != nullptr ? v->load() : 0.0f;
    }

    inline Compressor2Dsp::Settings curveSettings (juce::AudioProcessorValueTreeState& p)
    {
        Compressor2Dsp::Settings s;
        s.thresholdDb = get (p, "threshold");
        s.ratio = get (p, "ratio");
        s.kneeDb = get (p, "knee");
        s.rangeDb = get (p, "range");
        return s;
    }

    //==============================================================================
    /** Anzeige über die ganze Inhaltsfläche: Verlauf (0..600 x 330), Kennlinie (624, 12, 272 x 272), GR-Balken (938). */
    class Display : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit Display (juce::AudioProcessorValueTreeState& p)
            : params (p), threshold (p, "threshold"), ratio (p, "ratio"), knee (p, "knee")
        {
            frames.resize (numFrames);
        }

        void push (const Frame& f)
        {
            frames[(size_t) write] = f;
            write = (write + 1) % numFrames;
        }

        const Frame& at (int k) const     { return frames[(size_t) ((write + k) % numFrames)]; }
        const Frame& latest() const       { return at (numFrames - 1); }

        /** Absenkung der letzten 6 Bilder (Segmentring des Hauptreglers). */
        float recentPeakGr() const
        {
            float m = 0.0f;
            for (int k = numFrames - 6; k < numFrames; ++k)
                m = juce::jmax (m, at (k).grDb);
            return m;
        }

        bool hitTest (int x, int y) override
        {
            // nur die Anzeige oben, nicht die Konsole darunter (die Bauteile liegen eigenständig darüber)
            return y < 300 || box().contains ((float) x, (float) y);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto acc = look.acc();
            const auto lineC = look.lineColour();

            //--- Verlauf ---------------------------------------------------------------
            for (float db : { 0.0f, -12.0f, -24.0f, -36.0f, -48.0f })
            {
                g.setColour (T.grid);
                g.fillRect (juce::Rectangle<float> (0.0f, ly (db), histW, 1.0f));
            }

            const float dx = histW / (float) (numFrames - 1);
            juce::Path in, out, gr, grLine;
            in.startNewSubPath (0.0f, histH);
            gr.startNewSubPath (0.0f, 0.0f);
            float inTop = histH, grBottom = 0.0f;
            for (int k = 0; k < numFrames; ++k)
            {
                const auto& f = at (k);
                const float x = (float) k * dx;
                const float yi = ly (f.inDb), yo = ly (f.outDb), yg = gy (f.grDb);
                in.lineTo (x, yi);
                if (k == 0) out.startNewSubPath (x, yo); else out.lineTo (x, yo);
                gr.lineTo (x, yg);
                if (k == 0) grLine.startNewSubPath (x, yg); else grLine.lineTo (x, yg);
                inTop = juce::jmin (inTop, yi);
                grBottom = juce::jmax (grBottom, yg);
            }
            in.lineTo (histW, histH);
            in.closeSubPath();
            gr.lineTo (histW, 0.0f);
            gr.closeSubPath();

            const auto inC = look.dark ? juce::Colour (0xff9aa3ae) : juce::Colour (0xff7a818a);
            g.setGradientFill (juce::ColourGradient::vertical (inC.withAlpha (look.dark ? 0.26f : 0.34f), inTop, inC.withAlpha (0.0f), histH));
            g.fillPath (in);
            g.setColour (look.dark ? juce::Colour (236, 238, 241).withAlpha (0.5f) : juce::Colour (32, 35, 39).withAlpha (0.42f));
            g.strokePath (out, juce::PathStrokeType (1.3f));

            g.setGradientFill (juce::ColourGradient::vertical (acc.withAlpha (look.dark ? 0.42f : 0.34f), 0.0f, acc.withAlpha (0.04f),
                                                               juce::jmax (1.0f, grBottom)));
            g.fillPath (gr);
            g.setColour (acc.withAlpha (0.18f));
            g.strokePath (grLine, juce::PathStrokeType (6.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            g.setColour (lineC);
            g.strokePath (grLine, juce::PathStrokeType (2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

            // Threshold: gestrichelte Akzentlinie mit Chip
            const float th = threshold.plain();
            juce::Path line, dashed;
            line.startNewSubPath (0.0f, ly (th));
            line.lineTo (histW, ly (th));
            const float dash[] = { 7.0f, 6.0f };
            juce::PathStrokeType (thHot ? 2.0f : 1.4f).createDashedStroke (dashed, line, dash, 2);
            g.setColour (acc);
            g.fillPath (dashed);

            // Skala rechts im Verlauf: 10 px / 600 faint
            for (float db : { 0.0f, -12.0f, -24.0f, -36.0f, -48.0f })
                pro::drawText (g, db == 0.0f ? juce::String ("0") : pro::fmt::realMinus (juce::String ((int) db)),
                               { 570.0f, ly (db) + 3.0f, 24.0f, pro::lineHeight (10.0f) }, pro::font (10.0f, pro::Weight::semiBold, 0.0f, true),
                               T.faint, juce::Justification::centredRight);

            pro::drawChip (g, thChipPos(), thChipText(), look);
            pro::drawChip (g, { 14.0f, 252.0f }, pb::tr ("label.grChip"), look, pro::ChipStyle::plain);

            //--- GR-Balken ---------------------------------------------------------------
            const float grNow = latest().grDb;
            g.setColour (T.track);
            g.fillRoundedRectangle ({ 938.0f, 12.0f, 8.0f, 318.0f }, 4.0f);
            const float h = juce::jlimit (0.0f, 318.0f, grNow / 24.0f * 318.0f);
            if (h > 0.5f)
            {
                g.setColour (acc);
                g.fillRoundedRectangle ({ 938.0f, 12.0f, 8.0f, juce::jmax (h, 8.0f) }, 4.0f);
            }
            pro::drawText (g, grNow >= 0.05f ? pro::fmt::realMinus ("-") + pro::fmt::number (grNow, 1) : pro::fmt::number (0.0, 1),
                           { 930.0f, 336.0f, 26.0f, pro::lineHeight (10.5f) }, pro::font (10.5f, pro::Weight::bold, 0.0f, true), look.accText());

            //--- Kennlinie ---------------------------------------------------------------
            const auto b = box();
            g.setColour (look.dark ? juce::Colour (14, 16, 18).withAlpha (0.82f) : juce::Colours::white.withAlpha (0.88f));
            g.fillRoundedRectangle (b, 10.0f);
            {
                juce::Graphics::ScopedSaveState state (g);
                g.reduceClipRegion (b.toNearestInt());
                g.addTransform (juce::AffineTransform::scale (k).translated (b.getX(), b.getY()));
                for (float d : { -45.0f, -30.0f, -15.0f })
                {
                    g.setColour (T.grid);
                    g.fillRect (juce::Rectangle<float> (tx (d) - 0.5f / k, 10.0f, 1.0f / k, 280.0f));
                    g.fillRect (juce::Rectangle<float> (10.0f, ty (d) - 0.5f / k, 280.0f, 1.0f / k));
                }
                juce::Path diag, diagDashed;
                diag.startNewSubPath (10.0f, 290.0f);
                diag.lineTo (290.0f, 10.0f);
                const float dd[] = { 3.0f / k, 4.0f / k };
                juce::PathStrokeType (1.0f / k).createDashedStroke (diagDashed, diag, dd, 2);
                g.setColour (T.grid2);
                g.fillPath (diagDashed);

                const auto s = curveSettings (params);
                const float kneeW = s.kneeDb / 60.0f * 280.0f;
                g.setColour (look.A (0.10f));
                g.fillRect (juce::Rectangle<float> (tx (s.thresholdDb - s.kneeDb * 0.5f), 10.0f, kneeW, 280.0f));

                juce::Path curve;
                for (int i = 0; i <= 120; ++i)
                {
                    const float x = -60.0f + (float) i * 0.5f;
                    const float y = x - Compressor2Dsp::staticReductionDb (x, s);
                    if (i == 0) curve.startNewSubPath (tx (x), ty (y)); else curve.lineTo (tx (x), ty (y));
                }
                pro::strokeGlow (g, curve, acc, 0.0f, 7.0f);
                g.setColour (lineC);
                g.strokePath (curve, juce::PathStrokeType (2.2f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));

                const float lvl = latest().detDb;
                if (lvl > -60.0f)
                {
                    g.setColour (T.text);
                    g.fillEllipse (juce::Rectangle<float> (7.0f, 7.0f).withCentre ({ tx (lvl), ty (lvl - Compressor2Dsp::staticReductionDb (lvl, s)) }));
                }
                const float r = handleHot ? 7.0f * pro::interact::hoverGrow : 7.0f;
                const auto hp = juce::Point<float> (tx (s.thresholdDb), ty (s.thresholdDb - Compressor2Dsp::staticReductionDb (s.thresholdDb, s)));
                g.setColour (acc);
                g.fillEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (hp));
                g.setColour (lineC);
                g.drawEllipse (juce::Rectangle<float> (2.0f * r, 2.0f * r).withCentre (hp), 1.5f);
            }
            g.setColour (T.line2);
            g.drawRoundedRectangle (b.reduced (0.5f), 10.0f, 1.0f);

            const auto rf = pro::font (11.0f, pro::Weight::bold, 0.0f, true);
            const auto kf = pro::font (11.0f, pro::Weight::semiBold, 0.0f, true);
            const auto ratioText = ratio.text();
            const auto kneeText = juce::String (" ") + juce::String::charToString ((juce::juce_wchar) 0x00b7) + " " + pb::tr ("param.knee") + " " + knee.text();
            const float rw = pro::textWidth (rf, ratioText);
            pro::drawText (g, ratioText, { b.getX() + 10.0f, b.getY() + 8.0f, rw + 1.0f, pro::lineHeight (11.0f) }, rf, T.text,
                           juce::Justification::centredLeft);
            pro::drawText (g, kneeText, { b.getX() + 10.0f + rw, b.getY() + 8.0f, 200.0f, pro::lineHeight (11.0f) }, kf, T.muted,
                           juce::Justification::centredLeft);
        }

        //--- Maus --------------------------------------------------------------------
        void mouseMove (const juce::MouseEvent& e) override
        {
            const bool th = onThreshold (e.position), h = onHandle (e.position);
            if (th != thHot || h != handleHot)
            {
                thHot = th;
                handleHot = h;
                setMouseCursor (h ? juce::MouseCursor::DraggingHandCursor : th ? juce::MouseCursor::UpDownResizeCursor
                                                                                 : juce::MouseCursor::NormalCursor);
                repaint();
            }
        }

        void mouseExit (const juce::MouseEvent&) override   { thHot = handleHot = false; repaint(); }

        void mouseDown (const juce::MouseEvent& e) override
        {
            drag = onHandle (e.position) ? Drag::curve : onThreshold (e.position) ? Drag::history : Drag::none;
            startTh = threshold.plain();
            startRatio = ratio.plain();
            if (drag != Drag::none)
                threshold.begin();
            if (drag == Drag::curve)
                ratio.begin();
        }

        void mouseDrag (const juce::MouseEvent& e) override
        {
            const float fine = e.mods.isShiftDown() ? pro::interact::fineFactor : 1.0f;
            if (drag == Drag::history)
                threshold.setPlain (juce::jlimit (-60.0f, 0.0f, startTh - (float) e.getDistanceFromDragStartY() * 60.0f / histH * fine));
            else if (drag == Drag::curve)
            {
                // waagerecht = Threshold (Kästchenbreite = 60 dB), senkrecht = Ratio (nach unten flacher)
                threshold.setPlain (juce::jlimit (-60.0f, 0.0f, startTh + (float) e.getDistanceFromDragStartX() / (280.0f * k) * 60.0f * fine));
                ratio.setPlain (juce::jlimit (1.0f, 100.0f, startRatio * std::pow (1.02f, (float) e.getDistanceFromDragStartY() * fine)));
            }
            repaint();
        }

        void mouseUp (const juce::MouseEvent&) override
        {
            if (drag != Drag::none)
                threshold.end();
            if (drag == Drag::curve)
                ratio.end();
            drag = Drag::none;
            repaint();
        }

        void mouseDoubleClick (const juce::MouseEvent& e) override
        {
            if (onThreshold (e.position) || onHandle (e.position))
                threshold.reset();
        }

        void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& w) override
        {
            if (box().contains (e.position))
                knee.setOnce01 (knee.value01() + pro::interact::wheelDelta (w, e.mods.isShiftDown()) * 4.0f);
        }

        juce::String getTooltip() override
        {
            const auto p = getMouseXYRelative().toFloat();
            if (box().contains (p))                     return pb::tr ("tip.curve");
            if (p.x >= 930.0f)                          return pb::tr ("tip.meter");
            if (p.x < histW && p.y < histH)             return pb::tr ("tip.history");
            return {};
        }

    private:
        static constexpr int numFrames = 180;   // 6 s bei 30 Hz
        static constexpr float histW = 600.0f, histH = 330.0f, k = 272.0f / 300.0f;

        static float ly (float db)   { return juce::jlimit (0.0f, histH, -db / 60.0f * histH); }
        static float gy (float gr)   { return juce::jlimit (0.0f, histH * 0.5f, gr / 24.0f * histH * 0.5f); }
        static float tx (float db)   { return 10.0f + (db + 60.0f) / 60.0f * 280.0f; }
        static float ty (float db)   { return 290.0f - (juce::jlimit (-60.0f, 0.0f, db) + 60.0f) / 60.0f * 280.0f; }
        static juce::Rectangle<float> box()   { return { 624.0f, 12.0f, 272.0f, 272.0f }; }

        juce::String thChipText() const     { return pb::tr ("param.threshold") + " " + threshold.text(); }
        juce::Point<float> thChipPos() const { return { 14.0f, juce::jmax (40.0f, ly (threshold.plain()) - 11.0f) }; }

        bool onThreshold (juce::Point<float> p) const
        {
            if (pro::chipBounds (thChipPos(), thChipText(), pro::ChipStyle::accent).expanded (2.0f).contains (p))
                return true;
            return p.x < histW && std::abs (p.y - ly (threshold.plain())) < 6.0f;
        }

        bool onHandle (juce::Point<float> p) const
        {
            const auto s = curveSettings (params);
            const auto hp = juce::Point<float> (tx (s.thresholdDb), ty (s.thresholdDb - Compressor2Dsp::staticReductionDb (s.thresholdDb, s)));
            return p.getDistanceFrom (box().getTopLeft() + hp * k) < 14.0f;
        }

        enum class Drag { none, history, curve };
        juce::AudioProcessorValueTreeState& params;
        pro::ParamRef threshold, ratio, knee;
        std::vector<Frame> frames;
        int write = 0;
        Drag drag = Drag::none;
        float startTh = 0.0f, startRatio = 1.0f;
        bool thHot = false, handleHot = false;
    };

    //==============================================================================
    /** Reiter "Side Chain" unter der Konsole: klappt die Sidechain-Leiste auf. */
    class SideChainTab : public juce::Component, public juce::SettableTooltipClient
    {
    public:
        explicit SideChainTab (juce::AudioProcessorValueTreeState& p) : source (p, "scSource")
        {
            setMouseCursor (juce::MouseCursor::PointingHandCursor);
        }

        std::function<void()> onClick;
        bool open = false;

        int preferredWidth() const
        {
            return (int) std::ceil (12.0f + 10.0f + 7.0f + pro::textWidth (capFont(), pro::upper (pb::tr ("label.sideChain")))
                                    + 7.0f + pro::textWidth (srcFont(), source.text()) + 12.0f + 2.0f);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            auto b = getLocalBounds().toFloat().reduced (0.5f);
            g.setColour (open ? look.A (look.dark ? 0.14f : 0.10f)
                              : (look.dark ? juce::Colour (30, 32, 36).withAlpha (0.9f) : juce::Colours::white.withAlpha (0.9f)));
            g.fillRoundedRectangle (b, 11.0f);
            g.setColour (open ? look.acc() : T.line2);
            g.drawRoundedRectangle (b, 11.0f, 1.0f);

            auto r = b.reduced (12.0f, 0.0f);
            const auto chev = r.removeFromLeft (10.0f).withSizeKeepingCentre (10.0f, 10.0f);
            juce::Path p;
            const float y0 = open ? 7.5f : 4.5f, y1 = open ? 4.5f : 7.5f, kk = 10.0f / 12.0f;
            p.startNewSubPath (chev.getX() + 3.0f * kk, chev.getY() + y0 * kk);
            p.lineTo (chev.getX() + 6.0f * kk, chev.getY() + y1 * kk);
            p.lineTo (chev.getX() + 9.0f * kk, chev.getY() + y0 * kk);
            const auto tc = open ? (look.dark ? look.acc() : T.text) : T.muted;
            g.setColour (tc);
            g.strokePath (p, juce::PathStrokeType (1.8f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            r.removeFromLeft (7.0f);
            const auto cap = pro::upper (pb::tr ("label.sideChain"));
            const float cw = pro::textWidth (capFont(), cap);
            pro::drawText (g, cap, r.removeFromLeft (cw + 1.0f), capFont(), tc, juce::Justification::centredLeft);
            r.removeFromLeft (7.0f);
            pro::drawText (g, source.text(), r, srcFont(), T.muted, juce::Justification::centredLeft);
        }

        void mouseUp (const juce::MouseEvent& e) override
        {
            if (e.mouseWasClicked() && onClick)
                onClick();
        }

    private:
        static juce::Font capFont()   { return pro::font (10.5f, pro::Weight::bold, 0.16f); }
        static juce::Font srcFont()   { return pro::font (10.5f, pro::Weight::semiBold, 0.04f); }
        pro::ParamRef source;
    };

    //==============================================================================
    /** Quelle (Pillen), Beschriftung "SOURCE" und der Pegel des Erkennungssignals (Sidechain-Leiste links). */
    class SourceBlock : public juce::Component
    {
    public:
        explicit SourceBlock (juce::AudioProcessorValueTreeState& p) : pills (p, "scSource")
        {
            addAndMakeVisible (pills);
            pills.setTooltipKey ("tip.scSource");
        }

        float levelDb = -100.0f;

        void resized() override
        {
            pills.setBounds (0, captionH + 10, pills.preferredSize().x, 24);
        }

        void paint (juce::Graphics& g) override
        {
            const auto& look = pro::lookOf (*this);
            const auto& T = look.tokens();
            const auto f = pro::font (10.5f, pro::Weight::bold, 0.13f);
            pro::drawText (g, pro::upper (pb::tr ("label.source")), { 0.0f, 0.0f, 200.0f, (float) captionH }, f, T.muted,
                           juce::Justification::centredLeft);
            const float y = (float) (captionH + 10 + 24 + 10);
            const auto lvl = pro::upper (pb::tr ("label.level"));
            const float lw = pro::textWidth (f, lvl);
            pro::drawText (g, lvl, { 0.0f, y, lw + 1.0f, 14.0f }, f, T.muted, juce::Justification::centredLeft);
            const auto bar = juce::Rectangle<float> (lw + 8.0f, y + 4.0f, 110.0f, 6.0f);
            g.setColour (T.track);
            g.fillRoundedRectangle (bar, 3.0f);
            const float frac = juce::jlimit (0.04f, 1.0f, (levelDb + 60.0f) / 60.0f);
            g.setColour (look.acc());
            g.fillRoundedRectangle (bar.withWidth (bar.getWidth() * frac), 3.0f);
        }

    private:
        static constexpr int captionH = 14;
        pro::Pills pills;
    };

    //==============================================================================
    class Editor : public pro::Editor
    {
    public:
        Editor (pb::Processor& p, std::function<Frame()> pollFrame, const std::vector<Frame>& demo)
            : pro::Editor (p, pro::accentFor ("Compressor 2")), poll (std::move (pollFrame)), params (p.params),
              display (p.params),
              threshold (p.params, "threshold"),
              style (p.params, "style", "param.style"), character (p.params, "character", "param.character"),
              ratio (p.params, "ratio", 64), attack (p.params, "attack", 64), release (p.params, "release", 64),
              makeup (p.params, "makeup", 52), mix (p.params, "mix", 52),
              knee (p.params, "knee"), range (p.params, "range"), hold (p.params, "hold"), lookahead (p.params, "lookahead"),
              drive (p.params, "drive"), link (p.params, "link"),
              autoRelease (p.params, "autoRelease", "label.auto", pro::GlowTag::Style::compact),
              autoGain (p.params, "autoGain", "label.auto", pro::GlowTag::Style::compact),
              tab (p.params), source (p.params),
              scGain (p.params, "scGain", 60), scHp (p.params, "scHpFreq", 60), scLp (p.params, "scLpFreq", 60),
              scBell (p.params, "scBellFreq", 60), scBellGain (p.params, "scBellGain", 52), scBellQ (p.params, "scBellQ", 52),
              listen (p.params, "scListen", "label.listen", pro::GlowTag::Style::compact),
              hpOn (p.params, "scHpOn", "label.hp", pro::GlowTag::Style::compact),
              lpOn (p.params, "scLpOn", "label.lp", pro::GlowTag::Style::compact),
              bellOn (p.params, "scBellOn", "label.bell", pro::GlowTag::Style::compact)
        {
            for (auto& f : demo)
                display.push (f);

            auto& c = content();
            c.addAndMakeVisible (display);
            c.addAndMakeVisible (shade);
            for (juce::Component* comp : mainControls())
                c.addAndMakeVisible (comp);
            for (juce::Component* comp : scControls())
                c.addChildComponent (comp);
            c.addAndMakeVisible (tab);

            for (auto* d : { &style, &character })
            {
                d->setValueAccent (false);
                d->setFontSize (13.0f);
            }
            character.setTooltipKey ("tip.character");
            drive.setTooltipKey ("tip.drive");
            link.setTooltipKey ("tip.link");
            autoRelease.setTooltipKey ("tip.autoRelease");
            autoGain.setTooltipKey ("tip.autoGain");
            listen.setTooltipKey ("tip.listen");
            scGain.setTooltipKey ("tip.scGain");
            scGain.setCaptionKey ("label.scGain");
            scHp.setCaptionKey ("label.highPass");
            scLp.setCaptionKey ("label.lowPass");
            scBell.setCaptionKey ("label.bell");
            scBellGain.setCaptionKey ("label.bellGain");
            scBellQ.setCaptionKey ("label.bellQ");
            tab.onClick = [this] { showSideChain (! tab.open); };

            setHintKey ("hint.curve");
            layoutContent();
            // Editor-Bild der Sidechain-Leiste: PB_DEMO_VIEW=sidechain
            if (juce::SystemStats::getEnvironmentVariable ("PB_DEMO_VIEW", {}) == "sidechain")
                showSideChain (true);
            tick();
        }

        void showSideChain (bool open)
        {
            tab.open = open;
            for (auto* comp : mainControls())
                comp->setVisible (! open);
            for (auto* comp : scControls())
                comp->setVisible (open);
            tab.repaint();
        }

    protected:
        void layoutContent() override
        {
            // Konsole: 232 hoch am unteren Rand des Inhalts (Oberkante 288), Maße aus Compressor2.dc.html
            constexpr int top = contentH - 232;
            display.setBounds (0, 0, designW, contentH);
            shade.setBounds (0, top, designW, 232);

            threshold.setTopCentre (120, top + 2);
            style.setBounds (362 - 75, top + 34, 150, 26);
            character.setBounds (362 - 75, top + 34 + 26 + 8, 150, 26);
            ratio.setTopCentre (245, top + 20);
            attack.setTopCentre (478, top + 20);
            release.setTopCentre (592, top + 20);
            makeup.setTopCentre (712, top + 28);
            mix.setTopCentre (812, top + 28);
            const int arcX[] = { 120, 245, 478, 592, 712, 812 };
            int i = 0;
            for (auto* a : { &knee, &range, &hold, &lookahead, &drive, &link })
                a->setTopCentre (arcX[i++], top + 156);
            autoRelease.setTopCentre (592, top + 0);
            autoGain.setTopCentre (712, top + 8);

            const int tw = tab.preferredWidth();
            tab.setBounds (362 - tw / 2, top + 204, tw, 22);

            source.setBounds (24, top + 30, 220, 90);
            scGain.setTopCentre (300, top + 20);
            scHp.setTopCentre (420, top + 20);
            scLp.setTopCentre (540, top + 20);
            scBell.setTopCentre (660, top + 20);
            scBellGain.setTopCentre (770, top + 28);
            scBellQ.setTopCentre (860, top + 28);
            listen.setTopCentre (62, top + 112);
            hpOn.setTopCentre (420, top);
            lpOn.setTopCentre (540, top);
            bellOn.setTopCentre (660, top);
        }

        void tick() override
        {
            if (poll)
            {
                const auto f = poll();
                display.push (f);
                source.levelDb = juce::jmax (f.scDb, source.levelDb - 1.5f);
            }
            display.repaint (0, 0, designW, 360);
            threshold.setActivityDb (display.recentPeakGr());
            if (source.isVisible())
                source.repaint();
            const int tw = tab.preferredWidth();
            if (tw != tab.getWidth())
                tab.setBounds (362 - tw / 2, tab.getY(), tw, 22);
            tab.repaint();
        }

    private:
        std::vector<juce::Component*> mainControls()
        {
            return { &threshold, &style, &character, &ratio, &attack, &release, &makeup, &mix,
                     &knee, &range, &hold, &lookahead, &drive, &link, &autoRelease, &autoGain };
        }

        std::vector<juce::Component*> scControls()
        {
            return { &source, &scGain, &scHp, &scLp, &scBell, &scBellGain, &scBellQ, &listen, &hpOn, &lpOn, &bellOn };
        }

        std::function<Frame()> poll;
        juce::AudioProcessorValueTreeState& params;
        Display display;
        pro::ConsoleShade shade;
        pro::RingKnob threshold;
        pro::Dropdown style, character;
        pro::Knob ratio, attack, release, makeup, mix;
        pro::ArcSlider knee, range, hold, lookahead, drive, link;
        pro::GlowTag autoRelease, autoGain;
        SideChainTab tab;
        SourceBlock source;
        pro::Knob scGain, scHp, scLp, scBell, scBellGain, scBellQ;
        pro::GlowTag listen, hpOn, lpOn, bellOn;
    };
}
