#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "BinaryData.h"
#include "Theme.h"
#include <functional>

/**
 * Loading screen, matching TrainLog's and InkWell's boot splash: the TapeDeck book above its
 * name plate, centred on dark wood, shown while the audio device opens.
 *
 * Art (Resources/splash): splash_book.png is the 64 px app icon, splash_logo.png the 150 x 20
 * name plate. Both are drawn at whole-number scales, nearest-neighbour. On desktop the book is
 * 4x and the plate 3x, so it matches the Godot apps' 1280 x 800 splash pixel for pixel.
 */
class SplashComponent : public juce::Component, private juce::Timer
{
public:
    SplashComponent()
    {
        book = resourceImage("splash_book.png");
        plate = resourceImage("splash_logo.png");
        setOpaque(true);
        startTimerHz(30);
    }

    /** The app is ready: close once the splash has been up for at least minShowMs. */
    void setReady() { ready = true; }
    void setHoldMs(double ms) { minShowMs = ms; }
    std::function<void()> onFinished;
    /** Fired once the splash is on screen (the slow start-up work goes here; it stays up). */
    std::function<void()> onShown;

    void paint(juce::Graphics& g) override
    {
        painted = true;
        g.fillAll(Theme::woodDark);
        if (!book.isValid() || !plate.isValid())
            return;
        g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
        const auto s = pickScale();
        const int bookW = book.getWidth() * s.book, bookH = book.getHeight() * s.book;
        const int plateW = plate.getWidth() * s.plate, plateH = plate.getHeight() * s.plate;
        const int gap = 11 * s.book;
        const int top = (getHeight() - (bookH + gap + plateH)) / 2;
        draw(g, book, (getWidth() - bookW) / 2, top, s.book);
        draw(g, plate, (getWidth() - plateW) / 2, top + bookH + gap, s.plate);
    }

    void mouseUp(const juce::MouseEvent&) override { skip = true; }

private:
    struct Scale { int book, plate; };

    juce::Image book, plate;
    double startMs = 0.0, minShowMs = 600.0;
    bool ready = false, skip = false, shownFired = false, painted = false;
    int exitStep = 0;

    double elapsed() const { return startMs > 0.0 ? juce::Time::getMillisecondCounterHiRes() - startMs : 0.0; }

    /** Largest book/plate scale pair (4:3 like the Godot splash, or the nearest whole-number pair)
        that fits in 80% of the width and 70% of the height. */
    Scale pickScale() const
    {
        static constexpr Scale steps[] = {{12, 9}, {8, 6}, {4, 3}, {3, 2}, {2, 2}, {1, 1}};
        for (const auto& s : steps)
        {
            const int w = juce::jmax(book.getWidth() * s.book, plate.getWidth() * s.plate);
            const int h = book.getHeight() * s.book + 11 * s.book + plate.getHeight() * s.plate;
            // The 1280 x 800 Godot splash uses 4x/3x; only go bigger on much larger windows.
            const double room = s.book > 4 ? 0.35 : 0.8;
            if (w <= getWidth() * room && h <= getHeight() * 0.7)
                return s;
        }
        return {1, 1};
    }

    void timerCallback() override
    {
        // The clock starts at the first frame actually drawn (Android shows its own launch
        // screen until then; on Windows the window may still be opening).
        if (startMs <= 0.0)
        {
            if (painted && isShowing())
                startMs = juce::Time::getMillisecondCounterHiRes();
            else
                repaint();
            return;
        }
        if (!shownFired)
        {
            shownFired = true;
            // After this frame is on screen: the callback may block for a while.
            if (onShown)
                juce::Timer::callAfterDelay(40, [sp = juce::Component::SafePointer<SplashComponent>(this)]
                {
                    if (sp != nullptr && sp->onShown)
                        sp->onShown();
                });
            else
                ready = true;
            return;
        }
        if (exitStep == 0 && !(ready && (elapsed() >= minShowMs || skip)))
            return;
        // Four whole steps of transparency, then gone.
        ++exitStep;
        setAlpha(juce::jmax(0.0f, 1.0f - 0.25f * (float) exitStep));
        if (exitStep >= 4)
        {
            stopTimer();
            if (onFinished)
                juce::MessageManager::callAsync([cb = onFinished] { cb(); });
        }
    }

    static void draw(juce::Graphics& g, const juce::Image& im, int x, int y, int k)
    {
        g.drawImageTransformed(im, juce::AffineTransform::scale((float) k).translated((float) x, (float) y));
    }

    static juce::Image resourceImage(const juce::String& file)
    {
        for (int i = 0; i < BinaryData::namedResourceListSize; ++i)
            if (file == BinaryData::originalFilenames[i])
            {
                int size = 0;
                if (auto* data = BinaryData::getNamedResource(BinaryData::namedResourceList[i], size))
                    return juce::ImageCache::getFromMemory(data, size);
            }
        return {};
    }
};
