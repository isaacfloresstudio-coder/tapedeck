#include <juce_gui_extra/juce_gui_extra.h>
#include "MainComponent.h"
#include "AudioProbe.h"
#include "DawExport.h"

class TapeDeckApplication : public juce::JUCEApplication
{
public:
    TapeDeckApplication() = default;

    const juce::String getApplicationName() override    { return "TapeDeck"; }
    const juce::String getApplicationVersion() override { return TAPEDECK_VERSION_STRING; }

    void initialise(const juce::String&) override
    {
        for (const auto& arg : getCommandLineParameterArray())
            if (arg.startsWith("--ui-mix-selftest="))
            {
                const juce::File folder(arg.fromFirstOccurrenceOf("=", false, false).unquoted());
                auto app = std::make_unique<MainComponent>(true);
                const auto result = app->mixSelfTest(folder);
                std::fprintf(stdout, "MIX_SELFTEST %s\n", result.toRawUTF8());
                setApplicationReturnValue(result == "PASS" ? 0 : 1);
                quit();
                return;
            }
        // --ui-audio-probe=<report.txt>[|<device filter>]: measure the driver modes, then quit (no window).
        for (auto& arg : getCommandLineParameterArray())
            if (arg.startsWith("--ui-audio-probe="))
            {
                const auto v = arg.fromFirstOccurrenceOf("=", false, false).unquoted();
                AudioProbe::run(juce::File(v.upToFirstOccurrenceOf("|", false, false)),
                                v.contains("|") ? v.fromFirstOccurrenceOf("|", false, false) : juce::String("SSL"));
                quit();
                return;
            }
        snapUiScaleToWholeNumber();
        mainWindow = std::make_unique<MainWindow>(getApplicationName());
    }

    void shutdown() override
    {
        mainWindow = nullptr;
    }

    // One TapeDeck at a time (two would fight over the audio device and the same song files).
    // Starting it again - e.g. double-clicking a .tdbook - hands the command line to the running
    // window (anotherInstanceStarted) instead. Test runs (--ui-* flags) stay independent so they
    // never reach a TapeDeck someone is using, unless they ask for it with --ui-single-instance.
    bool moreThanOneInstanceAllowed() override
    {
        const auto args = getCommandLineParameterArray();
        bool testRun = false;
        for (auto& arg : args)
            testRun = testRun || arg.startsWith("--ui-");
        return testRun && !args.contains("--ui-single-instance");
    }

    void anotherInstanceStarted(const juce::String& commandLine) override
    {
        if (mainWindow != nullptr)
            if (auto* content = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
                content->openedFromAnotherInstance(commandLine);
    }

    // Android/iOS: the app left the screen (home, app switch, call). The OS may kill it later
    // without running destructors, so write the autosave now.
    void suspended() override
    {
        if (mainWindow != nullptr)
            if (auto* content = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
                content->appWentToBackground();
    }

    void resumed() override
    {
        if (mainWindow != nullptr)
            if (auto* content = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
                content->appCameBack();
    }

    // Android back gesture: close the top-most overlay instead of leaving the app.
    bool backButtonPressed() override
    {
        if (mainWindow != nullptr)
            if (auto* content = dynamic_cast<MainComponent*>(mainWindow->getContentComponent()))
                return content->handleBackButton();
        return false;
    }

private:
    /**
     * Pixel fonts and 2px pixel-art outlines only stay crisp when one logical pixel maps to a
     * whole number of physical pixels. Windows display scaling is often fractional (125%, 150%,
     * 175%), so override JUCE's scale with a global factor that lands the effective scale on the
     * nearest whole number that still fits the default 1280x720 window on the primary display.
     */
    static void snapUiScaleToWholeNumber()
    {
        auto& desktop = juce::Desktop::getInstance();
        const auto* display = desktop.getDisplays().getPrimaryDisplay();
        if (display == nullptr)
            return;

        const double osScale = display->scale;
       #if JUCE_ANDROID || JUCE_IOS
        // Landscape phones are ~1080 px tall: the layout needs ~176 px of bars plus a few track
        // rows, so a 2x phone (1200x540 logical) is fine - 640 would push it down to an
        // unreadable 1x.
        constexpr double minHeight = 520.0;
       #else
        constexpr double minHeight = 640.0;
       #endif
        auto physical = display->userArea.toDouble() * osScale;
       #if JUCE_ANDROID || JUCE_IOS
        // Phones rotate: size the UI for landscape whichever way the phone is held at launch,
        // so turning it upright (track page) or back keeps the same scale.
        if (physical.getHeight() > physical.getWidth())
            physical = physical.withSize(physical.getHeight(), physical.getWidth());
       #endif

        // Fit test uses the minimum window size (see setResizeLimits), not the default 1280x720:
        // a 2560x1600 @200% laptop should stay at 2x even though its work area is a few pixels
        // short of a full 1280x720 window plus title bar - the window just opens maximised-ish.
        int target = juce::jmax(1, juce::roundToInt(osScale));
        while (target > 1 && (1100.0 * target > physical.getWidth() || minHeight * target > physical.getHeight()))
            --target;

       #if JUCE_ANDROID
        // JUCE 8's Android peer applies the global scale factor twice (measured: density 2.625
        // with factor 2/2.625 rendered at 1.52x, i.e. 2.625 * f^2), so pass the square root to
        // land on the intended whole-number scale. Tablets at an integer density (f = 1) are
        // unaffected either way.
        desktop.setGlobalScaleFactor((float) std::sqrt(target / osScale));
       #else
        desktop.setGlobalScaleFactor((float) (target / osScale));
       #endif
    }

    class MainWindow : public juce::DocumentWindow
                     #if JUCE_ANDROID || JUCE_IOS
                       , private juce::Timer
                     #endif
    {
    public:
        explicit MainWindow(const juce::String& name)
            : DocumentWindow(name,
                              juce::Desktop::getInstance().getDefaultLookAndFeel()
                                  .findColour(juce::ResizableWindow::backgroundColourId),
                              DocumentWindow::allButtons)
        {
            setUsingNativeTitleBar(true);
            auto* content = new MainComponent();
            setContentOwned(content, true);

           #if JUCE_ANDROID || JUCE_IOS
            setFullScreen(true); // mobile: the whole screen, no desktop window frame
           #else
            // Never open larger than the screen's usable area.
            if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
            {
                const auto area = display->userArea;
                setSize(juce::jmin(getWidth(), area.getWidth()), juce::jmin(getHeight(), area.getHeight()));
            }
            centreWithSize(getWidth(), getHeight());
            setResizable(true, true);
            setResizeLimits(1100, 640, 10000, 10000);
           #endif

           #if !(JUCE_ANDROID || JUCE_IOS)
            // Layout checks: --ui-size=<w>x<h> (the content size, may be below the normal minimum,
            // e.g. a 1200x540 phone), --ui-offscreen (out of sight; --ui-snapshot still renders it).
            for (auto& arg : juce::JUCEApplication::getCommandLineParameterArray())
                if (arg.startsWith("--ui-size="))
                {
                    const auto v = arg.fromFirstOccurrenceOf("=", false, false);
                    const int w = v.upToFirstOccurrenceOf("x", false, true).getIntValue();
                    const int h = v.fromFirstOccurrenceOf("x", false, true).getIntValue();
                    if (w >= 320 && h >= 320)
                    {
                        setResizeLimits(320, 320, 10000, 10000);
                        setContentComponentSize(w, h);
                    }
                }
            if (juce::JUCEApplication::getCommandLineParameterArray().contains("--ui-offscreen"))
                setTopLeftPosition(-12000, -12000); // not -32000: Windows treats that as minimised
           #endif

            content->applyUiFlags(juce::JUCEApplication::getCommandLineParameterArray());
            setVisible(true);

           #if JUCE_ANDROID || JUCE_IOS
            // Immersive full screen: hide the system status/navigation bars, which otherwise draw
            // over the menu bar and the drawer bar. Keep the screen awake - it's a recorder.
            juce::Desktop::getInstance().setKioskModeComponent(this, false);
            juce::Desktop::getInstance().setScreenSaverEnabled(false);
            // The margin kept clear of camera cut-outs: app colour, not the default blue-grey.
            setBackgroundColour(Theme::menuBar);
            startTimer(500);
           #endif
        }

       #if JUCE_ANDROID || JUCE_IOS
        // Android brings the system bars back whenever another activity (share sheet,
        // permission dialog) covers us - re-enter immersive mode when we're active again.
        void activeWindowStatusChanged() override
        {
            DocumentWindow::activeWindowStatusChanged();
            if (isActiveWindow() && getPeer() != nullptr)
                juce::Desktop::getInstance().setKioskModeComponent(this, false);
            resized(); // safe-area insets may have changed
        }

        // A portrait activity on top (the file picker) can leave us sized for portrait: JUCE
        // re-applies full screen on focus using the display size from before the rotation back.
        // Re-apply until the window matches the screen again.
        void timerCallback() override
        {
            if (getPeer() == nullptr)
                return;
            if (const auto* display = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay())
                if (getScreenBounds() != display->totalArea && ! display->totalArea.isEmpty())
                    getPeer()->setFullScreen(true); // (setKioskModeComponent ignores a repeat call)
        }

        // Keep the UI clear of camera cut-outs and rounded corners (the S25's punch-hole sits
        // over the top-left buttons in landscape). The margin shows the window background.
        juce::BorderSize<int> getContentComponentBorder() const override
        {
            if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(getScreenBounds()))
            {
                const auto insets = display->safeAreaInsets;
                // Landscape: the cut-out is at a side; portrait: at the top. (Bottom is the
                // gesture bar, which immersive mode hides - don't give it up.)
                return { insets.getTop(), insets.getLeft(), 0, insets.getRight() };
            }
            return {};
        }
       #endif

        void closeButtonPressed() override
        {
            JUCEApplication::getInstance()->systemRequestedQuit();
        }
    };

    std::unique_ptr<MainWindow> mainWindow;
};

START_JUCE_APPLICATION(TapeDeckApplication)
