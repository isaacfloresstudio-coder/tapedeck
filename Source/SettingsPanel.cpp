#include "SettingsPanel.h"
#include "PixelUI.h"
#if TAPEDECK_ASIO_LOGO
 #include "AsioData.h"
#endif

SettingsPanel::SettingsPanel(AudioEngine& engineToUse)
    : engine(engineToUse), deviceSelector(engine.getDeviceManager(), 0, 32, 0, 2, false, false, false, false) // interfaces: all inputs (a Vocaster's mic is channel 5)
{
    addAndMakeVisible(deviceSelector);
    if (Pixel::touchUi)
        deviceSelector.setItemHeight(68);

    ticksLabel.setColour(juce::Label::textColourId, Theme::textOnWood);
    addAndMakeVisible(ticksLabel);

    ticksEditor.setInputRestrictions(2, "0123456789");
    ticksEditor.setText(juce::String(engine.getMusicalTime().ticksPerBeat), juce::dontSendNotification);
    Pixel::numberField(ticksEditor, ticksEditor.getFont(), juce::TextInputTarget::numericKeyboard);
    auto applyTicks = [this]
    {
        const int ticks = ticksEditor.getText().getIntValue();
        engine.getMusicalTime().ticksPerBeat = juce::jlimit(1, 96, ticks);
    };
    ticksEditor.onReturnKey = applyTicks;
    ticksEditor.onFocusLost = applyTicks;
    addAndMakeVisible(ticksEditor);

    reverbSectionLabel.setColour(juce::Label::textColourId, Theme::textOnWood);
    reverbSectionLabel.setFont(Pixel::uiFont(14.0f));
    addAndMakeVisible(reverbSectionLabel);

    auto setupReverbSlider = [this](juce::Slider& slider, juce::Label& label, float initialValue0to1,
                                     std::function<void(float)> onChange)
    {
        label.setColour(juce::Label::textColourId, Theme::textOnWood);
        addAndMakeVisible(label);

        slider.setViewportIgnoreDragFlag(Pixel::touchUi);
        slider.setSliderStyle(juce::Slider::LinearHorizontal);
        slider.setTextBoxStyle(juce::Slider::TextBoxRight, false, 50, 20);
        slider.setRange(0.0, 1.0, 0.01);
        slider.setValue(initialValue0to1, juce::dontSendNotification);
        slider.setDoubleClickReturnValue(true, initialValue0to1);
        slider.onValueChange = [&slider, onChange] { onChange((float) slider.getValue()); };
        addAndMakeVisible(slider);
    };

    setupReverbSlider(roomSizeSlider, roomSizeLabel, engine.getGlobalReverbRoomSize(),
                       [this](float v) { engine.setGlobalReverbRoomSize(v); });
    setupReverbSlider(dampingSlider, dampingLabel, engine.getGlobalReverbDamping(),
                       [this](float v) { engine.setGlobalReverbDamping(v); });

    setupReverbSlider(clickSlider, clickLabel, engine.getClickLevel(), [this](float v) { engine.setClickLevel(v); });
    clickSlider.setDoubleClickReturnValue(true, 0.6);

    offsetLabel.setColour(juce::Label::textColourId, Theme::textOnWood);
    addAndMakeVisible(offsetLabel);
    offsetEditor.setInputRestrictions(6, "-0123456789.");
    offsetEditor.setText(juce::String(engine.getRecordingOffsetMs(), 1), juce::dontSendNotification);
    Pixel::numberField(offsetEditor, offsetEditor.getFont(), juce::TextInputTarget::phoneNumberKeyboard); // needs "-" too
    offsetEditor.setTooltip("Added to the driver-reported latency. Raise it if takes land late, lower (negative) if early.");
    auto applyOffset = [this]
    {
        engine.setRecordingOffsetMs(offsetEditor.getText().getDoubleValue());
        offsetEditor.setText(juce::String(engine.getRecordingOffsetMs(), 1), juce::dontSendNotification);
        refreshLatencyInfo();
    };
    offsetEditor.onReturnKey = applyOffset;
    offsetEditor.onFocusLost = applyOffset;
    addAndMakeVisible(offsetEditor);

    latencyInfoLabel.setColour(juce::Label::textColourId, Theme::goldPale);
    latencyInfoLabel.setFont(Pixel::uiFont(11.0f, false));
    addAndMakeVisible(latencyInfoLabel);
   #if TAPEDECK_ASIO_LOGO
    asioLogo.setImage(juce::ImageCache::getFromMemory(AsioData::asio_logo_png, AsioData::asio_logo_pngSize),
                      juce::RectanglePlacement::xLeft | juce::RectanglePlacement::yMid | juce::RectanglePlacement::onlyReduceInSize);
    hasAsioLogo = true;
   #endif
    asioLogo.setInterceptsMouseClicks(false, false);
    addChildComponent(asioLogo);
    asioNotice.setColour(juce::Label::textColourId, Theme::goldPale);
    asioNotice.setFont(Pixel::uiFont(11.0f, false));
    addChildComponent(asioNotice);

    engine.getDeviceManager().addChangeListener(this);
    refreshLatencyInfo();

    setSize(500, (Pixel::touchUi ? 1160 : 654) + (hasAsioLogo ? 56 : 0));
}

SettingsPanel::~SettingsPanel()
{
    engine.getDeviceManager().removeChangeListener(this);
}

void SettingsPanel::refreshLatencyInfo()
{
    latencyInfoLabel.setText("Driver reports " + juce::String(engine.getReportedRoundTripLatencySeconds() * 1000.0, 1)
                                 + " ms round trip; takes are shifted earlier by "
                                 + juce::String(engine.getRecordingLatencySeconds() * 1000.0, 1) + " ms.",
                             juce::dontSendNotification);
    const bool asio = hasAsioLogo && engine.getDeviceManager().getCurrentAudioDeviceType() == "ASIO";
    asioLogo.setVisible(asio);
    asioNotice.setVisible(asio);
}

// JUCE caps the selector's channel list rows at 22 even with a larger item
// height. Its tick hit area is a square with sides equal to the row height.
void SettingsPanel::sizeChannelRows(juce::Component& parent)
{
    for (auto* child : parent.getChildren())
    {
        if (auto* list = dynamic_cast<juce::ListBox*>(child))
        {
            list->setRowHeight(68);
            // Use the selector's 17-unit gaps above and below short lists.
            if (list->getHeight() < 72 && list->getHeight() >= 44)
                list->setBounds(list->getBounds().withSizeKeepingCentre(list->getWidth(), 72));
        }
        else
            sizeChannelRows(*child);
    }
}

void SettingsPanel::resized()
{
    auto area = getLocalBounds().reduced(10);
    if (hasAsioLogo)
    {
        auto asioRow = area.removeFromBottom(48);
        asioLogo.setBounds(asioRow.removeFromLeft(120));
        asioRow.removeFromLeft(8);
        asioNotice.setBounds(asioRow);
        area.removeFromBottom(8);
    }

    latencyInfoLabel.setBounds(area.removeFromBottom(22));
    auto offsetRow = area.removeFromBottom(30);
    offsetLabel.setBounds(offsetRow.removeFromLeft(150));
    offsetEditor.setBounds(offsetRow.removeFromLeft(70));
    area.removeFromBottom(8);

    auto clickRow = area.removeFromBottom(Pixel::touchUi ? 68 : 26);
    clickLabel.setBounds(clickRow.removeFromLeft(110));
    clickSlider.setBounds(clickRow);
    area.removeFromBottom(8);

    auto ticksRow = area.removeFromBottom(30);
    ticksLabel.setBounds(ticksRow.removeFromLeft(110));
    ticksEditor.setBounds(ticksRow.removeFromLeft(60));

    area.removeFromBottom(10);

    auto dampingRow = area.removeFromBottom(Pixel::touchUi ? 68 : 26);
    dampingLabel.setBounds(dampingRow.removeFromLeft(80));
    dampingSlider.setBounds(dampingRow);

    area.removeFromBottom(6);

    auto roomSizeRow = area.removeFromBottom(Pixel::touchUi ? 68 : 26);
    roomSizeLabel.setBounds(roomSizeRow.removeFromLeft(80));
    roomSizeSlider.setBounds(roomSizeRow);

    area.removeFromBottom(6);
    reverbSectionLabel.setBounds(area.removeFromBottom(22));

    area.removeFromBottom(10);
    deviceSelector.setBounds(area);
    if (Pixel::touchUi)
        sizeChannelRows(deviceSelector);
}
