#pragma once

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include "Theme.h"
#include "PixelUI.h"

/**
 * Opt-in update check (Help > About > "Check for updates when TapeDeck starts", off by default).
 * One HTTPS request to GitHub's public API for the latest release of the tapedeck repository; nothing
 * about the user or their projects is sent. Releases are tagged "v<major>.<minor>.<patch>".
 */
namespace UpdateCheck
{
    inline const juce::String repo = "isaacfloresstudio-coder/tapedeck";
    inline const juce::String settingKey = "checkUpdates";

    /** "v0.10.2" -> {0, 10, 2}. Anything after a "-" (pre-release) is ignored. */
    inline juce::Array<int> parts(juce::String v)
    {
        v = v.trim();
        if (v.startsWithIgnoreCase("v"))
            v = v.substring(1);
        juce::StringArray tokens;
        tokens.addTokens(v.upToFirstOccurrenceOf("-", false, false), ".", "");
        juce::Array<int> out;
        for (auto& t : tokens)
            out.add(t.getIntValue());
        while (out.size() < 3)
            out.add(0);
        return out;
    }

    /** True when version a is newer than version b. */
    inline bool isNewer(const juce::String& a, const juce::String& b)
    {
        const auto pa = parts(a), pb = parts(b);
        for (int i = 0; i < 3; ++i)
            if (pa[i] != pb[i])
                return pa[i] > pb[i];
        return false;
    }

    struct Result
    {
        juce::String latest, url, error;
        bool newer = false;
    };

    /** Runs the request on a background thread; `done` is called on the message thread. */
    inline void run(const juce::String& current, std::function<void(Result)> done)
    {
        juce::Thread::launch([current, done]
        {
            Result r;
            int status = 0;
            const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                                     .withExtraHeaders("Accept: application/vnd.github+json\r\nUser-Agent: tapedeck/" + current)
                                     .withConnectionTimeoutMs(10000)
                                     .withStatusCode(&status);
            std::unique_ptr<juce::InputStream> in(juce::URL("https://api.github.com/repos/" + repo + "/releases/latest").createInputStream(options));
            if (status == 404)
                r.error = "no releases yet";
            else if (in == nullptr)
                r.error = "no connection";
            else if (status != 200)
                r.error = "GitHub answered " + juce::String(status);
            else
            {
                const auto json = juce::JSON::parse(in->readEntireStreamAsString());
                const auto tag = json.getProperty("tag_name", {}).toString();
                if (tag.isEmpty())
                    r.error = "unexpected answer";
                else
                {
                    r.latest = tag.startsWithIgnoreCase("v") ? tag.substring(1) : tag;
                    r.url = json.getProperty("html_url", "https://github.com/" + repo + "/releases/latest").toString();
                    r.newer = isNewer(r.latest, current);
                }
            }
            juce::MessageManager::callAsync([done, r] { done(r); });
        });
    }
}

/** Bottom-right card: "TapeDeck 0.2.0 is available (you have 0.1.0)." with DOWNLOAD and LATER. */
class UpdateNotice : public juce::Component
{
public:
    UpdateNotice(const juce::String& latest, const juce::String& current, const juce::String& url)
        : releaseUrl(url)
    {
        message.setText("TapeDeck " + latest + " is available (you have " + current + ").", juce::dontSendNotification);
        message.setFont(Pixel::uiFont(14.0f, false));
        message.setColour(juce::Label::textColourId, Theme::ink);
        addAndMakeVisible(message);
        download.onClick = [this]
        {
            juce::URL(releaseUrl).launchInDefaultBrowser();
            close();
        };
        later.onClick = [this] { close(); };
        addAndMakeVisible(download);
        addAndMakeVisible(later);
        setSize(juce::jmax(420, message.getFont().getStringWidth(message.getText()) + 220), 52);
    }

    std::function<void()> onClose;

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::goldLight);
        g.setColour(Theme::ink);
        g.drawRect(getLocalBounds(), 2);
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(10, 8);
        later.setBounds(area.removeFromRight(72));
        area.removeFromRight(8);
        download.setBounds(area.removeFromRight(104));
        area.removeFromRight(8);
        message.setBounds(area);
    }

private:
    juce::String releaseUrl;
    juce::Label message;
    juce::TextButton download{"DOWNLOAD"}, later{"LATER"};

    void close()
    {
        if (onClose)
            juce::MessageManager::callAsync(onClose);
    }

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(UpdateNotice)
};
