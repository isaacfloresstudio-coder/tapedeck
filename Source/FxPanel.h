#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "MixerChannel.h"
#include "KnobLookAndFeel.h"
#include "PixelUI.h"

/**
 * Per-track FX popover (an overlay inside the main window, anchored next to the track's FX
 * button): 3-band EQ as vertical bars (fill up/down from 0 dB, value above each), compressor and
 * reverb send as horizontal amount bars with % readouts, plus RESET. Same parameters as the
 * mixer drawer strip; both re-sync from the channel, so either can be used.
 */
class FxPanel : public juce::Component, private juce::Timer
{
public:
    FxPanel(MixerChannel& channelToControl, const juce::String& trackName)
        : channel(channelToControl), title("FX - " + trackName.toUpperCase())
    {
        setupEq(low, "LOW", "80 HZ", [this](double v) { channel.setLowGainDb((float) v); });
        setupEq(mid, "MID", "1 KHZ", [this](double v) { channel.setMidGainDb((float) v); });
        setupEq(high, "HIGH", "12 KHZ", [this](double v) { channel.setHighGainDb((float) v); });
        setupAmount(comp, "COMP", "How hard the compressor works (evens out loud and quiet parts)",
                    [this](double v) { channel.setCompressionAmount((float) v); });
        setupAmount(reverb, "MIX", "Reverb wet/dry blend",
                    [this](double v) { channel.setReverbMix((float) v); });

        setupAmount(space, "SPACE", "Room size and decay", [this](double v) { channel.setSpace((float) v); });
        space.setDoubleClickReturnValue(true, 0.5);
        space.setTooltip("Room size and decay. Reset FX restores the global room.");
        Pixel::makeValueBar(attack, "ATTACK", true, false, 1, 100, 1, 10,
                            [](double v) { return juce::String((int) v) + " ms"; });
        attack.setSkewFactorFromMidPoint(10);
        attack.setLookAndFeel(&KnobLookAndFeel::getInstance());
        attack.setTooltip("Short attack catches peaks. Longer attack lets the pick through.");
        attack.onValueChange = [this] { channel.setAttack((float) attack.getValue()); };
        addAndMakeVisible(attack);
        for (auto* b : {&compButton, &verbButton})
        {
            b->setClickingTogglesState(true);
            b->setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
            b->setColour(juce::TextButton::textColourOnId, Theme::ink);
            addAndMakeVisible(b);
        }
        compButton.onClick = [this] { channel.bypassComp(compButton.getToggleState()); };
        verbButton.onClick = [this] { channel.bypassVerb(verbButton.getToggleState()); };

        routing.setTooltip("Switch between pre-FX gain (legacy) and post-FX volume. Changes the sound of compression.");
        routing.onClick = [this] { channel.setLegacy(!channel.isLegacy()); sync(); };
        addAndMakeVisible(routing);
        lowCutButton.setClickingTogglesState(true);
        lowCutButton.setColour(juce::TextButton::buttonColourId, Theme::paperLight);
        lowCutButton.setColour(juce::TextButton::buttonOnColourId, Theme::goldLight);
        lowCutButton.setColour(juce::TextButton::textColourOffId, Theme::inkMuted);
        lowCutButton.setColour(juce::TextButton::textColourOnId, Theme::ink);
        lowCutButton.setTooltip("Low cut: removes rumble and boom below 100 Hz (good for mics, vocals, guitar)");
        lowCutButton.onClick = [this] { channel.setLowCut(lowCutButton.getToggleState()); };
        addAndMakeVisible(lowCutButton);

        closeButton.setTooltip("Close (Esc)");
        closeButton.onClick = [this]
        {
            if (onClose)
                onClose();
        };
        addAndMakeVisible(closeButton);

        resetButton.setColour(juce::TextButton::buttonColourId, Theme::paperLight);
        resetButton.setColour(juce::TextButton::textColourOffId, Theme::inkHeading);
        resetButton.setTooltip("Flat EQ, low cut off, no compression, no reverb");
        resetButton.onClick = [this]
        {
            channel.setLowGainDb(0.0f);
            channel.setMidGainDb(0.0f);
            channel.setHighGainDb(0.0f);
            channel.setAttack(10);
            channel.setSpace(-1);
            channel.bypassComp(false);
            channel.bypassVerb(false);
            channel.setCompressionAmount(0.0f);
            channel.setReverbMix(0.0f);
            channel.setLowCut(false);
            sync();
        };
        addAndMakeVisible(resetButton);

        sync();
        startTimerHz(10);
        setSize(398, 238);
    }

    std::function<void()> onClose;
    MixerChannel& getChannel() const noexcept { return channel; }

    void paint(juce::Graphics& g) override
    {
        // Popover frame: ink outline, gold inner rule (DESIGN.SELECTED_BORDER), hard drop shadow.
        auto frame = getLocalBounds().withTrimmedRight(4).withTrimmedBottom(4);
        g.setColour(Theme::ink.withAlpha(0.45f));
        g.fillRect(frame.translated(4, 4));
        Pixel::box(g, frame, Theme::paper);
        g.setColour(Theme::selectedBorder);
        g.drawRect(frame.reduced(Pixel::line), Pixel::line);

        auto band = frame.reduced(Pixel::line * 2).removeFromTop(26);
        g.setColour(Theme::wood);
        g.fillRect(band);
        g.setColour(Theme::ink);
        g.fillRect(band.getX(), band.getBottom() - Pixel::line, band.getWidth(), Pixel::line);
        g.setColour(Theme::textOnWood);
        g.setFont(Pixel::displayFont(8.0f));
        g.drawText(title, band.reduced(10, 0), juce::Justification::centredLeft, true);

        // Section headers + a divider between EQ and DYN / SPACE.
        g.setFont(Pixel::displayFont(8.0f));
        g.setColour(Theme::inkHeading);
        g.drawText("EQ", 16, 40, 40, 10, juce::Justification::centredLeft, false);
        g.drawText("DYN / SPACE", dividerX + 14, 40, 140, 10, juce::Justification::centredLeft, false);
        g.setColour(Theme::borderCard);
        g.fillRect(dividerX, 40, Pixel::line, 132);

        // EQ: value above each bar, band name + frequency below.
        for (auto* s : {&low, &mid, &high})
        {
            const auto b = s->getBounds();
            const double v = s->getValue();
            g.setFont(Pixel::displayFont(8.0f));
            g.setColour(std::abs(v) < 0.05 ? Theme::inkMuted : Theme::inkHeading);
            g.drawText(Pixel::dbText(v), b.getX() - 10, b.getY() - 16, b.getWidth() + 20, 10, juce::Justification::centred, false);
            g.setFont(Pixel::uiFont(10.0f));
            g.setColour(Theme::inkHeading);
            g.drawText(s->getProperties()["caption"].toString(), b.getX() - 10, b.getBottom() + 6, b.getWidth() + 20, 12,
                       juce::Justification::centred, false);
            g.setFont(Pixel::uiFont(8.0f, false));
            g.setColour(Theme::inkMuted);
            g.drawText(s->getProperties()["sub"].toString(), b.getX() - 10, b.getBottom() + 18, b.getWidth() + 20, 10,
                       juce::Justification::centred, false);
        }

        g.setColour(Theme::inkMuted);
        g.setFont(Pixel::uiFont(9.0f, false));
        const auto gr = channel.getReduction();
        g.drawText("GR " + juce::String(gr, 1) + " dB", dividerX + 14, 179, 76, 14, juce::Justification::centredLeft);
        g.setColour(Theme::borderCard);
        g.fillRect(dividerX + 90, 184, 120, 5);
        g.setColour(Theme::rec);
        g.fillRect(dividerX + 90, 184, juce::jmin(120, juce::roundToInt(6 * gr)), 5);
        g.setColour(Theme::inkMuted);
    }

    void resized() override
    {
        if (Pixel::touchUi)
            closeButton.setBounds(getWidth() - 4 - 50, 5, 46, 24); // finger-sized on phones
        else
            closeButton.setBounds(getWidth() - 4 - 30, 7, 24, 20);
        lowCutButton.setBounds(dividerX - 14 - 66, 36, 66, 18);

        // EQ: three 22-wide vertical bars, 84 tall (+-15 dB).
        const int eqTop = 72, eqHeight = 84;
        low.setBounds(34, eqTop, 22, eqHeight);
        mid.setBounds(76, eqTop, 22, eqHeight);
        high.setBounds(118, eqTop, 22, eqHeight);

        const int rx = dividerX + 14, rw = getWidth() - 4 - rx - 16;
        comp.setBounds(rx, 56, rw - 55, 27);
        attack.setBounds(rx, 86, rw, 27);
        reverb.setBounds(rx, 119, rw - 55, 27);
        space.setBounds(rx, 149, rw, 27);
        compButton.setBounds(rx + rw - 51, 56, 51, 27);
        verbButton.setBounds(rx + rw - 51, 119, 51, 27);
        routing.setBounds(rx, 200, rw - 86, 24);
        resetButton.setBounds(rx + rw - 80, 200, 80, 24);
    }

private:
    static constexpr int dividerX = 162;

    void setupEq(juce::Slider& s, const juce::String& caption, const juce::String& sub, std::function<void(double)> apply)
    {
        Pixel::makeValueBar(s, caption, true, true, -15.0, 15.0, 0.5, 0.0, Pixel::dbText);
        s.getProperties().set("sub", sub);
        s.setTooltip(caption + " (" + sub.toLowerCase() + ") - drag up/down, double-click for 0 dB");
        s.setLookAndFeel(&KnobLookAndFeel::getInstance());
        s.onValueChange = [this, &s, apply] { apply(s.getValue()); repaint(); };
        addAndMakeVisible(s);
    }

    void setupAmount(juce::Slider& s, const juce::String& caption, const juce::String& tip, std::function<void(double)> apply)
    {
        Pixel::makeValueBar(s, caption, true, false, 0.0, 1.0, 0.01, 0.0, Pixel::percentText);
        s.setTooltip(tip + ". Double-click for 0.");
        s.setLookAndFeel(&KnobLookAndFeel::getInstance());
        s.onValueChange = [&s, apply] { apply(s.getValue()); };
        addAndMakeVisible(s);
    }

    void sync()
    {
        bool changed = false;
        auto set = [&changed](juce::Slider& s, float v)
        {
            if (!s.isMouseButtonDown() && std::abs(s.getValue() - (double) v) > 1.0e-4)
            {
                s.setValue(v, juce::dontSendNotification);
                changed = true;
            }
        };
        set(low, channel.getLowGainDb());
        set(mid, channel.getMidGainDb());
        set(high, channel.getHighGainDb());
        routing.setButtonText(channel.isLegacy() ? "Pre FX (legacy)" : "Post FX");
        set(attack, channel.getAttack());
        set(space, channel.getSpace());
        compButton.setToggleState(channel.compBypassed(), juce::dontSendNotification);
        verbButton.setToggleState(channel.verbBypassed(), juce::dontSendNotification);
        set(comp, channel.getCompressionAmount());
        set(reverb, channel.getReverbMix());
        if (lowCutButton.getToggleState() != channel.isLowCutOn())
            lowCutButton.setToggleState(channel.isLowCutOn(), juce::dontSendNotification);
        if (changed)
            repaint();
    }

    void timerCallback() override { sync(); repaint(dividerX, 178, 230, 18); }

    MixerChannel& channel;
    juce::String title;
    juce::Slider low, mid, high, comp, reverb, attack, space;
    juce::TextButton compButton{"Bypass"}, verbButton{"Bypass"};
    juce::TextButton routing;
    juce::TextButton resetButton{"Reset"};
    juce::TextButton lowCutButton{"Low cut"};
    juce::TextButton closeButton{"X"};
};
