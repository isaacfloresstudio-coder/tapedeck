#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "AudioEngine.h"
#include "InputChoices.h"
#include "KnobLookAndFeel.h"
#include "PixelUI.h"
#include "Theme.h"
#include <functional>

/**
 * Phones held upright: one track's page, everything finger-sized (see "Portrait = track page" on
 * docs/mockup/Mobile + Library Options.html).
 *
 *   [<]  (chip) TRACK NAME   2 / 6  [>]      swipe sideways for the next / previous track
 *   [ARM] [M] [S]            [IN 1 v]
 *   EQ  .......................... [LOW CUT]
 *        |  |  |   three tall bars, value above, band below
 *   COMP / REVERB / PAN bars
 *   VOLUME bar + level meter
 *   LCD + |< > [] REC                       the transport stays at hand while mixing
 *
 * Edits go straight to the track's MixerChannel; a timer re-syncs from it, so the deck, mixer
 * drawer and FX popover always agree. The owner recreates the page whenever tracks are rebuilt.
 */
class TrackPage : public juce::Component, private juce::Timer
{
public:
    std::function<void(int newIndex)> onShowTrack;
    std::function<void()> onRtz, onPlayPause, onStop, onRecord;
    std::function<juce::String()> getCounterText, getClockText;
    std::function<float()> getMeterLevel;

    TrackPage(AudioEngine& engineToUse, int trackIndex)
        : engine(engineToUse), index(juce::jlimit(0, juce::jmax(0, engine.getNumTracks() - 1), trackIndex))
    {
        setOpaque(true);
        track = engine.getTrack(index);

        auto setupButton = [this](juce::TextButton& b, const juce::String& text) { b.setButtonText(text); addAndMakeVisible(b); };
        setupButton(prevButton, "<");
        setupButton(nextButton, ">");
        prevButton.onClick = [this] { showTrack(index - 1); };
        nextButton.onClick = [this] { showTrack(index + 1); };

        setupButton(armButton, "ARM");
        armButton.setClickingTogglesState(true);
        armButton.setColour(juce::TextButton::buttonOnColourId, Theme::rec);
        armButton.setColour(juce::TextButton::textColourOnId, Theme::recPale);
        armButton.onClick = [this] { if (track) track->setArmed(armButton.getToggleState()); };
        setupButton(muteButton, "M");
        muteButton.setClickingTogglesState(true);
        muteButton.setColour(juce::TextButton::buttonOnColourId, Theme::gold);
        muteButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
        muteButton.onClick = [this] { if (track) track->setMuted(muteButton.getToggleState()); };
        setupButton(soloButton, "S");
        soloButton.setClickingTogglesState(true);
        soloButton.setColour(juce::TextButton::buttonOnColourId, Theme::meterOk);
        soloButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
        soloButton.onClick = [this] { if (track) track->setSoloed(soloButton.getToggleState()); };

        inputCombo.onChange = [this] { if (track != nullptr) InputChoices::apply(inputCombo, *track); };
        addAndMakeVisible(inputCombo);

        lowCutButton.setButtonText("LOW CUT");
        lowCutButton.setClickingTogglesState(true);
        lowCutButton.setColour(juce::TextButton::buttonColourId, Theme::paperLight);
        lowCutButton.setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
        lowCutButton.setColour(juce::TextButton::textColourOffId, Theme::inkMuted);
        lowCutButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
        lowCutButton.onClick = [this] { if (track) track->getMixer().setLowCut(lowCutButton.getToggleState()); };
        addAndMakeVisible(lowCutButton);

        resetButton.setButtonText("RESET FX");
        resetButton.setColour(juce::TextButton::buttonColourId, Theme::paperLight);
        resetButton.setColour(juce::TextButton::textColourOffId, Theme::inkHeading);
        resetButton.onClick = [this]
        {
            if (track == nullptr) return;
            auto& m = track->getMixer();
            m.setLowGainDb(0.0f); m.setMidGainDb(0.0f); m.setHighGainDb(0.0f);
            m.setCompressionAmount(0.0f); m.setReverbMix(0.0f); m.setLowCut(false);
            m.setAttack(10); m.setSpace(-1); m.bypassComp(false); m.bypassVerb(false);
            sync(true);
        };
        addAndMakeVisible(resetButton);
        for (auto* b : {&compButton, &verbButton})
        {
            b->setClickingTogglesState(true);
            b->setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
            b->setColour(juce::TextButton::textColourOnId, Theme::ink);
            addAndMakeVisible(b);
        }
        compButton.onClick = [this] { if (track) track->getMixer().bypassComp(compButton.getToggleState()); };
        verbButton.onClick = [this] { if (track) track->getMixer().bypassVerb(verbButton.getToggleState()); };

        setupEq(low, "LOW", "80 HZ", [this](double v) { if (track) track->getMixer().setLowGainDb((float) v); });
        setupEq(mid, "MID", "1 KHZ", [this](double v) { if (track) track->getMixer().setMidGainDb((float) v); });
        setupEq(high, "HIGH", "12 KHZ", [this](double v) { if (track) track->getMixer().setHighGainDb((float) v); });
        setupBar(comp, "COMP", true, 0.0, 1.0, 0.01, 0.0, Pixel::percentText, [this](double v) { if (track) track->getMixer().setCompressionAmount((float) v); });
        setupBar(attack, "ATTACK", true, 1, 100, 1, 10, [](double v) { return juce::String((int) v) + " ms"; },
                 [this](double v) { if (track) track->getMixer().setAttack((float) v); });
        attack.setSkewFactorFromMidPoint(10);
        setupBar(space, "SPACE", true, 0, 1, 0.01, 0.5, Pixel::percentText, [this](double v) { if (track) track->getMixer().setSpace((float) v); });
        setupBar(reverb, "MIX", true, 0.0, 1.0, 0.01, 0.0, Pixel::percentText, [this](double v) { if (track) track->getMixer().setReverbMix((float) v); });
        setupBar(pan, "PAN", true, -1.0, 1.0, 1.0 / Pixel::panSteps, 0.0, Pixel::panText, [this](double v) { if (track) track->getMixer().setPan((float) v); });
        setupBar(volume, "VOLUME", false, -60.0, 18.0, 0.1, 0.0,
                 [](double db) { return db <= -59.95 ? juce::String("-INF") : (db >= 0.05 ? "+" : "") + juce::String(db, 1) + " DB"; },
                 [this](double v) { if (track) track->getMixer().setGainDb((float) v); });
        volume.setSkewFactorFromMidPoint(-12.0);
        volume.getProperties().set("fillFromStart", true); // a level, not +/- around a centre

        setupButton(rtzButton, "|<");
        setupButton(playButton, ">");
        setupButton(stopButton, "[]");
        setupButton(recButton, "REC");
        recButton.setColour(juce::TextButton::buttonColourId, Theme::recDark);
        recButton.setColour(juce::TextButton::buttonOnColourId, Theme::rec);
        rtzButton.onClick = [this] { if (onRtz) onRtz(); };
        playButton.onClick = [this] { if (onPlayPause) onPlayPause(); };
        stopButton.onClick = [this] { if (onStop) onStop(); };
        recButton.onClick = [this] { if (onRecord) onRecord(); };

        sync(true);
        startTimerHz(15);
    }

    ~TrackPage() override
    {
        for (auto* s : {&low, &mid, &high, &comp, &reverb, &attack, &space, &pan, &volume})
            s->setLookAndFeel(nullptr);
    }

    int getTrackIndex() const noexcept { return index; }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::woodDark);
        const auto colour = Theme::trackColour(index);

        // Header band.
        Pixel::frame(g, headerBounds, Theme::wood);
        g.setColour(colour);
        g.fillRect(headerBounds.reduced(Pixel::line).removeFromBottom(4));
        Pixel::box(g, chipBounds, colour);
        g.setColour(Theme::ink);
        g.setFont(Pixel::displayFont(16.0f));
        g.drawText(juce::String(index + 1), chipBounds, juce::Justification::centred, false);
        g.setColour(Theme::textOnWood);
        g.setFont(Pixel::uiFont(18.0f));
        g.drawText(track != nullptr ? track->getName().toUpperCase() : juce::String("NO TRACK"), nameBounds, juce::Justification::centredLeft, true);
        g.setColour(Theme::goldPale);
        g.setFont(Pixel::displayFont(8.0f));
        g.drawText(juce::String(index + 1) + " / " + juce::String(engine.getNumTracks()), countBounds, juce::Justification::centredRight, false);

        // Cards.
        Pixel::frame(g, eqCard, Theme::paper);
        Pixel::frame(g, fxCard, Theme::paper);
        if (track)
        {
            auto meter = comp.getBounds().translated(0, comp.getHeight()).withHeight(4);
            g.setColour(Theme::borderCard);
            g.fillRect(meter);
            g.setColour(Theme::rec);
            g.fillRect(meter.withWidth(juce::roundToInt(meter.getWidth() * juce::jmin(1.0f, track->getMixer().getReduction() / 20))));
        }
        g.setColour(Theme::inkHeading);
        g.setFont(Pixel::displayFont(16.0f));
        g.drawText("EQ", eqCard.reduced(14, 12).removeFromTop(20), juce::Justification::centredLeft, false);
        for (auto* s : {&low, &mid, &high})
        {
            const auto b = s->getBounds();
            const double v = s->getValue();
            g.setFont(Pixel::displayFont(16.0f));
            g.setColour(std::abs(v) < 0.05 ? Theme::inkMuted : Theme::inkHeading);
            g.drawText(Pixel::dbText(v), b.getX() - 30, b.getY() - 30, b.getWidth() + 60, 18, juce::Justification::centred, false);
            g.setFont(Pixel::uiFont(14.0f));
            g.setColour(Theme::inkHeading);
            g.drawText(s->getProperties()["caption"].toString(), b.getX() - 30, b.getBottom() + 10, b.getWidth() + 60, 16, juce::Justification::centred, false);
            g.setFont(Pixel::uiFont(11.0f, false));
            g.setColour(Theme::inkMuted);
            g.drawText(s->getProperties()["sub"].toString(), b.getX() - 30, b.getBottom() + 28, b.getWidth() + 60, 14, juce::Justification::centred, false);
        }

        // Volume meter under the volume bar.
        Pixel::meter(g, meterBounds, getMeterLevel ? getMeterLevel() : 0.0f, false);

        // Transport.
        Pixel::frame(g, transportBounds, Theme::wood);
        Pixel::box(g, lcdBounds, Theme::hud);
        g.setColour(Theme::goldLight);
        g.setFont(Pixel::displayFont(16.0f));
        g.drawText(getCounterText ? getCounterText() : juce::String(), lcdBounds.reduced(12, 0), juce::Justification::centredLeft, false);
        g.setColour(Theme::hudText);
        g.setFont(Pixel::displayFont(8.0f));
        g.drawText(getClockText ? getClockText() : juce::String(), lcdBounds.reduced(12, 0), juce::Justification::centredRight, false);
        if (engine.isRecording())
        {
            g.setColour(Theme::recHot);
            g.drawText("REC", lcdBounds.reduced(12, 0).withTrimmedRight(110), juce::Justification::centredRight, false);
        }
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10);
        headerBounds = area.removeFromTop(64);
        {
            auto h = headerBounds.reduced(8, 8);
            prevButton.setBounds(h.removeFromLeft(56));
            nextButton.setBounds(h.removeFromRight(56));
            h.reduce(10, 0);
            chipBounds = h.removeFromLeft(40).withSizeKeepingCentre(36, 36);
            h.removeFromLeft(10);
            countBounds = h.removeFromRight(70);
            nameBounds = h;
        }
        area.removeFromTop(10);

        transportBounds = area.removeFromBottom(128);
        {
            auto t = transportBounds.reduced(10);
            lcdBounds = t.removeFromTop(44);
            t.removeFromTop(10);
            const int gap = 8, w = (t.getWidth() - 3 * gap) / 5;
            rtzButton.setBounds(t.removeFromLeft(w)); t.removeFromLeft(gap);
            playButton.setBounds(t.removeFromLeft(w)); t.removeFromLeft(gap);
            stopButton.setBounds(t.removeFromLeft(w)); t.removeFromLeft(gap);
            recButton.setBounds(t);
        }
        area.removeFromBottom(10);

        {
            auto row = area.removeFromTop(52);
            const int gap = 8;
            armButton.setBounds(row.removeFromLeft(96)); row.removeFromLeft(gap);
            muteButton.setBounds(row.removeFromLeft(60)); row.removeFromLeft(gap);
            soloButton.setBounds(row.removeFromLeft(60)); row.removeFromLeft(gap);
            inputCombo.setBounds(row.removeFromRight(120).withSizeKeepingCentre(120, 40));
        }
        area.removeFromTop(10);

        // Volume (on wood) + meter, just above the transport.
        auto volArea = area.removeFromBottom(76);
        volume.setBounds(volArea.removeFromTop(56).reduced(16, 0));
        meterBounds = volArea.removeFromTop(12).reduced(20, 0);
        area.removeFromBottom(10);

        fxCard = area.removeFromBottom(3 * 62 + 24 + 52);
        {
            auto f = fxCard.reduced(18, 14);
            auto pair = [&f](juce::Component& a, juce::Component& b)
            {
                auto row = f.removeFromTop(56);
                a.setBounds(row.removeFromLeft(row.getWidth()/2 - 4));
                b.setBounds(row.withTrimmedLeft(8));
                f.removeFromTop(6);
            };
            pair(comp, attack);
            pair(reverb, space);
            pan.setBounds(f.removeFromTop(56)); f.removeFromTop(8);
            const int w = f.getWidth()/3;
            compButton.setBounds(f.removeFromLeft(w).reduced(3, 0));
            verbButton.setBounds(f.removeFromLeft(w).reduced(3, 0));
            resetButton.setBounds(f.reduced(3, 0));
        }
        area.removeFromBottom(10);

        eqCard = area;
        {
            auto e = eqCard.reduced(14, 12);
            lowCutButton.setBounds(e.removeFromTop(34).removeFromRight(120));
            e.removeFromTop(40);  // values above the bars
            e.removeFromBottom(50); // band names below
            const int barW = 40, span = e.getWidth() / 3;
            for (int i = 0; i < 3; ++i)
            {
                auto* s = i == 0 ? &low : i == 1 ? &mid : &high;
                s->setBounds(e.getX() + span * i + (span - barW) / 2, e.getY(), barW, juce::jmax(80, e.getHeight()));
            }
        }
    }

    // Swipe sideways on the page (not on a control) for the next / previous track.
    void mouseUp(const juce::MouseEvent& e) override
    {
        const int dx = e.getDistanceFromDragStartX(), dy = e.getDistanceFromDragStartY();
        if (std::abs(dx) > 80 && std::abs(dx) > 2 * std::abs(dy))
            showTrack(dx < 0 ? index + 1 : index - 1);
    }

private:
    AudioEngine& engine;
    int index;
    Track* track = nullptr;

    juce::TextButton prevButton, nextButton, armButton, muteButton, soloButton, lowCutButton, resetButton;
    juce::TextButton rtzButton, playButton, stopButton, recButton;
    juce::ComboBox inputCombo;
    juce::Slider low, mid, high, comp, reverb, attack, space, pan, volume;
    juce::TextButton compButton{"Skip comp"}, verbButton{"Skip verb"};
    juce::Rectangle<int> headerBounds, chipBounds, nameBounds, countBounds, eqCard, fxCard, meterBounds, transportBounds, lcdBounds;

    void showTrack(int newIndex)
    {
        if (newIndex < 0 || newIndex >= engine.getNumTracks() || newIndex == index)
            return;
        if (onShowTrack)
            onShowTrack(newIndex);
    }

    void setupEq(juce::Slider& s, const juce::String& caption, const juce::String& sub, std::function<void(double)> apply)
    {
        Pixel::makeValueBar(s, caption, true, true, -15.0, 15.0, 0.5, 0.0, Pixel::dbText);
        s.getProperties().set("sub", sub);
        s.getProperties().set("large", true);
        s.setLookAndFeel(&KnobLookAndFeel::getInstance());
        s.onValueChange = [this, &s, apply] { apply(s.getValue()); repaint(); };
        addAndMakeVisible(s);
    }

    void setupBar(juce::Slider& s, const juce::String& caption, bool onPaper, double lo, double hi, double step, double def,
                  std::function<juce::String(double)> format, std::function<void(double)> apply)
    {
        Pixel::makeValueBar(s, caption, onPaper, false, lo, hi, step, def, std::move(format));
        s.getProperties().set("large", true);
        s.setLookAndFeel(&KnobLookAndFeel::getInstance());
        s.onValueChange = [&s, apply] { apply(s.getValue()); };
        addAndMakeVisible(s);
    }

    void sync(bool force = false)
    {
        if (track == nullptr)
            return;
        auto& m = track->getMixer();
        auto set = [force](juce::Slider& s, double v)
        {
            if ((force || !s.isMouseButtonDown()) && std::abs(s.getValue() - v) > 1.0e-4)
                s.setValue(v, juce::dontSendNotification);
        };
        set(low, m.getLowGainDb()); set(mid, m.getMidGainDb()); set(high, m.getHighGainDb());
        set(attack, m.getAttack()); set(space, m.getSpace());
        compButton.setToggleState(m.compBypassed(), juce::dontSendNotification);
        verbButton.setToggleState(m.verbBypassed(), juce::dontSendNotification);
        set(comp, m.getCompressionAmount()); set(reverb, m.getReverbMix()); set(pan, m.getPan()); set(volume, m.getGainDb());
        lowCutButton.setToggleState(m.isLowCutOn(), juce::dontSendNotification);
        armButton.setToggleState(track->isArmed(), juce::dontSendNotification);
        muteButton.setToggleState(track->isMuted(), juce::dontSendNotification);
        soloButton.setToggleState(track->isSoloed(), juce::dontSendNotification);
        if (force && !inputCombo.isPopupActive())
            InputChoices::fill(inputCombo, engine, *track);
        recButton.setToggleState(engine.isRecording(), juce::dontSendNotification);
        playButton.setButtonText(engine.isPlaying() ? "||" : ">");
        prevButton.setEnabled(index > 0);
        nextButton.setEnabled(index < engine.getNumTracks() - 1);
    }

    void timerCallback() override
    {
        sync();
        repaint(lcdBounds);
        repaint(meterBounds.expanded(2));
        repaint(eqCard);
        repaint(comp.getBounds().translated(0, comp.getHeight()).withHeight(4));
    }
};
