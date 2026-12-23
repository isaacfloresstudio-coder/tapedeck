#pragma once

#include <juce_audio_utils/juce_audio_utils.h>
#include "AudioEngine.h"
#include <functional>
#include <vector>

/**
 * Settings, as a pixel-style page in the app's own look (desktop: a dialog with a scrolling page;
 * touch: a MobileSheet). Sections:
 *   AUDIO      device picker (+ Steinberg's ASIO logo and trademark line while ASIO is chosen)
 *   RECORDING  latency offset, count-in, monitoring, click volume
 *   LIBRARY    where it's saved (CHANGE... / OPEN FOLDER), "open .tdbook files with TapeDeck",
 *              Android: All files access on/off (ALLOW opens the system page while it's off)
 *   UPDATES    the opt-in update check (desktop)
 *   ADVANCED   folded: ticks per beat, global reverb character
 * The panel sizes its own height (the device picker grows and shrinks); MainComponent wires the
 * parts that aren't the audio engine through Hooks.
 */
class SettingsPanel : public juce::Component, private juce::ChangeListener, private juce::Timer
{
public:
    struct Hooks
    {
        std::function<bool()> getMonitoring;
        std::function<void(bool)> setMonitoring;
        std::function<int()> getCountIn;        // 0 off, 1 one bar, 2 two bars
        std::function<void(int)> setCountIn;
        std::function<juce::String()> getLibraryText;
        std::function<void()> changeLibrary, openLibraryFolder; // empty = not offered (phones)
        std::function<bool()> getAssociation;   // empty = not offered (not Windows)
        std::function<void(bool)> setAssociation;
        std::function<bool()> getUpdateChecks;  // empty = not offered (phones)
        std::function<void(bool)> setUpdateChecks;
        std::function<void()> checkUpdatesNow;
        std::function<bool()> getAllFilesAccess;  // empty = not offered (desktop)
        std::function<void()> allowAllFiles;      // opens Android's All files access page
        // Wi-Fi sync: SYNC WITH PHONE (PC) / SYNC WITH PC (phone); it sizes its own height.
        std::function<std::unique_ptr<juce::Component>()> makeSyncSection;
    };

    explicit SettingsPanel(AudioEngine& engineToUse, Hooks hooksToUse = {});
    ~SettingsPanel() override;

    void paint(juce::Graphics& g) override;
    void resized() override;
    void childBoundsChanged(juce::Component* child) override;

    void setAdvancedOpen(bool open);
    void refreshFromHooks(); // re-read monitoring / count-in / library text (they can change outside)

private:
    void changeListenerCallback(juce::ChangeBroadcaster*) override { refreshLatencyInfo(); resized(); }
    void timerCallback() override; // picks up changes made elsewhere (library moved, I key, deck count-in)
    juce::String shownLibraryText;
    void refreshLatencyInfo();
    void updateCountInChips();
    void updateToggle(juce::TextButton& b, bool on);
    int rowHeight() const;
    bool laying = false;

    AudioEngine& engine;
    Hooks hooks;
    juce::AudioDeviceSelectorComponent deviceSelector;

    // Painted text: section headers, row labels, notes.
    struct Text { juce::Rectangle<int> r; juce::String s; int kind; }; // 0 header, 1 label, 2 note
    std::vector<Text> texts;

    // RECORDING
    juce::TextEditor offsetEditor;
    juce::String latencyText;
    juce::OwnedArray<juce::TextButton> countInChips;
    juce::TextButton monitorToggle;
    juce::Slider clickSlider;

    // LIBRARY
    juce::TextButton changeLibraryButton{"CHANGE..."}, openFolderButton{"OPEN FOLDER"};
    juce::TextButton associationToggle;
    juce::TextButton allFilesAllowButton{"ALLOW"};
    bool shownAllFiles = false;

    // UPDATES
    juce::TextButton updatesToggle, checkNowButton{"CHECK NOW"};

    // SYNC WITH PHONE / SYNC WITH PC (built by SyncController.h)
    std::unique_ptr<juce::Component> syncSection;

    // ADVANCED (folded)
    juce::TextButton advancedButton;
    bool advancedOpen = false;
    juce::TextEditor ticksEditor;
    juce::Slider roomSizeSlider, dampingSlider;

    // Steinberg's licence: the "ASIO compatible" logo and the trademark line appear wherever
    // ASIO is chosen (shown while the ASIO driver type is selected).
    juce::ImageComponent asioLogo;
    juce::Label asioNotice{"", "ASIO is a trademark of Steinberg Media Technologies GmbH, registered in Europe and other countries."};
    bool hasAsioLogo = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SettingsPanel)
};
