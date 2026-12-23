#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>
#include "PixelUI.h"
#include "Theme.h"

/**
 * Small pixel widgets for the Wi-Fi sync screens (SyncController.h): wrapped text, a progress
 * bar, the first-sync choice card, a toast, and SyncPage - a vertical stack that sizes its own
 * height (shown inside a MobileSheet on the phone, or inside Settings on the PC).
 */
namespace SyncUI
{
    inline int rowHeight() { return Pixel::touchUi ? 44 : 28; }   // touch targets >= 44 px

    inline void goldButton(juce::TextButton& b)
    {
        b.setColour(juce::TextButton::buttonColourId, Theme::goldLight);
        b.setColour(juce::TextButton::textColourOffId, Theme::ink);
    }

    /** Word-wrapped text that knows its height for a width. */
    struct WrapText : public juce::Component
    {
        juce::String text;
        juce::Font font { juce::FontOptions(12.0f) };
        juce::Colour colour = Theme::textOnWood;
        juce::Justification justification = juce::Justification::topLeft;

        WrapText() { setInterceptsMouseClicks(false, false); }
        WrapText(const juce::String& t, juce::Font f, juce::Colour c) : text(t), font(f), colour(c) { setInterceptsMouseClicks(false, false); }

        void setText(const juce::String& t) { if (t != text) { text = t; repaint(); } }

        juce::TextLayout layoutFor(float width) const
        {
            juce::AttributedString a;
            a.append(text, font, colour);
            a.setWordWrap(juce::AttributedString::byWord);
            a.setJustification(justification);
            juce::TextLayout l;
            l.createLayout(a, juce::jmax(10.0f, width));
            return l;
        }
        int heightFor(int width) const { return text.isEmpty() ? 0 : (int) std::ceil(layoutFor((float) width).getHeight()) + 2; }
        void paint(juce::Graphics& g) override { if (text.isNotEmpty()) layoutFor((float) getWidth()).draw(g, getLocalBounds().toFloat()); }
    };

    /** Square progress bar: paper groove, gold fill. */
    struct ProgressBar : public juce::Component
    {
        double fraction = 0.0;
        void setFraction(double f) { f = juce::jlimit(0.0, 1.0, f); if (std::abs(f - fraction) > 0.001) { fraction = f; repaint(); } }
        void paint(juce::Graphics& g) override
        {
            auto r = getLocalBounds();
            Pixel::box(g, r, Theme::paperLight);
            auto in = r.reduced(Pixel::line);
            g.setColour(Theme::gold);
            g.fillRect(in.withWidth(juce::roundToInt(in.getWidth() * fraction)));
        }
    };

    /** A first-sync choice: a heading, a line of explanation; selected = gold with a thick frame. */
    struct ChoiceCard : public juce::Button
    {
        WrapText head, sub;
        bool chosen = false;
        ChoiceCard(const juce::String& heading, const juce::String& detail) : juce::Button(heading)
        {
            head.text = heading;
            head.font = Pixel::displayFont(8.0f);
            head.colour = Theme::ink;
            sub.text = detail;
            sub.font = Pixel::uiFont(Pixel::touchUi ? 13.0f : 12.0f, false);
            sub.colour = Theme::inkMuted;
            addAndMakeVisible(head);
            addAndMakeVisible(sub);
            setMouseCursor(juce::MouseCursor::PointingHandCursor);
        }
        int heightFor(int w) const { return juce::jmax(Pixel::touchUi ? 56 : 44, 14 + head.heightFor(w - 28) + 4 + sub.heightFor(w - 28) + 12); }
        void resized() override
        {
            const int w = getWidth() - 28;
            head.setBounds(14, 12, w, head.heightFor(w));
            sub.setBounds(14, head.getBottom() + 4, w, sub.heightFor(w));
        }
        void paintButton(juce::Graphics& g, bool over, bool down) override
        {
            const auto fill = chosen ? Theme::goldLight : down ? Theme::goldPale : over ? Theme::fieldFocus : Theme::paperLight;
            Pixel::box(g, getLocalBounds(), fill, Theme::ink, chosen ? 4 : Pixel::line);
        }
    };

    /** A short message over the bottom of the window, gone after a few seconds. */
    struct Toast : public juce::Component, private juce::Timer
    {
        WrapText label;
        Toast()
        {
            label.font = Pixel::uiFont(Pixel::touchUi ? 14.0f : 13.0f);
            label.colour = Theme::ink;
            label.justification = juce::Justification::centredLeft;
            addAndMakeVisible(label);
            setInterceptsMouseClicks(false, false);
        }
        void show(juce::Component& parent, const juce::String& text, int ms)
        {
            // bottom right (as in TrainLog), above the library's footer and its panel buttons;
            // clicks go through it
            label.setText(text);
            const int w = juce::jmin(parent.getWidth() - 24, 520);
            const int h = label.heightFor(w - 32) + 24;
            setBounds(parent.getWidth() - w - 14, parent.getHeight() - h - (Pixel::touchUi ? 124 : 112), w, h);
            if (getParentComponent() != &parent) parent.addAndMakeVisible(this);
            setVisible(true);
            toFront(false);
            startTimer(juce::jmax(1200, ms));
        }
        void resized() override { label.setBounds(getLocalBounds().reduced(16, 12)); }
        void paint(juce::Graphics& g) override { Pixel::box(g, getLocalBounds(), Theme::goldLight); }
        void timerCallback() override { stopTimer(); setVisible(false); }
    };

    /**
     * A vertical stack of rows that sizes its own height to its width. A row is one or more
     * components side by side, each with a fixed width (0 = share the rest); text rows wrap.
     */
    class SyncPage : public juce::Component
    {
    public:
        struct Row
        {
            std::vector<juce::Component*> comps;
            std::vector<int> widths;     // 0 = flexible
            int height = 0;              // 0 = from the text / card
            int gapAfter = 10;
            bool alignRight = false;
            juce::Component* sizedBy = nullptr; // WrapText / ChoiceCard / SyncPage: height from width
            int indent = 0;
        };

        int padding = 16;
        int top = 12;
        juce::Colour background = Theme::woodDark;
        bool paintBackground = true;
        std::function<void()> onHeightChanged;

        WrapText* text(const juce::String& t, juce::Font f, juce::Colour c, const juce::String& id = {}, int gapAfter = 10)
        {
            auto* w = own(new WrapText(t, f, c));
            w->setComponentID(id);
            Row r;
            r.comps = { w };
            r.widths = { 0 };
            r.sizedBy = w;
            r.gapAfter = gapAfter;
            rows.push_back(r);
            return w;
        }
        WrapText* heading(const juce::String& t, const juce::String& id = {}) { return text(t, Pixel::displayFont(16.0f), Theme::goldLight, id, 12); }
        WrapText* label(const juce::String& t, const juce::String& id = {}) { return text(t.toUpperCase(), Pixel::displayFont(8.0f), Theme::goldPale, id, 8); }
        WrapText* body(const juce::String& t, const juce::String& id = {}) { return text(t, Pixel::uiFont(Pixel::touchUi ? 14.0f : 13.0f, false), Theme::textOnWood, id); }
        WrapText* note(const juce::String& t, const juce::String& id = {}) { return text(t, Pixel::uiFont(Pixel::touchUi ? 13.0f : 11.0f, false), Theme::textOnWood.withAlpha(0.75f), id, 8); }

        juce::TextButton* button(const juce::String& t, const juce::String& id, std::function<void()> onClick, bool gold = false)
        {
            auto* b = own(new juce::TextButton(t));
            b->setComponentID(id);
            b->onClick = std::move(onClick);
            if (gold) goldButton(*b);
            return b;
        }

        /** Components side by side (widths: 0 = share the rest). */
        void row(std::vector<juce::Component*> comps, std::vector<int> widths, int height = 0, bool alignRight = false, int gapAfter = 10)
        {
            Row r;
            r.comps = std::move(comps);
            r.widths = std::move(widths);
            r.height = height > 0 ? height : rowHeight();
            r.alignRight = alignRight;
            r.gapAfter = gapAfter;
            rows.push_back(r);
        }
        void card(ChoiceCard* c, int gapAfter = 10)
        {
            own(c);
            Row r;
            r.comps = { c };
            r.widths = { 0 };
            r.sizedBy = c;
            r.gapAfter = gapAfter;
            rows.push_back(r);
        }
        /** A nested stack (a framed panel); it is sized by its own content. */
        void nested(SyncPage* p, int gapAfter = 10)
        {
            own(p);
            Row r;
            r.comps = { p };
            r.widths = { 0 };
            r.sizedBy = p;
            r.gapAfter = gapAfter;
            rows.push_back(r);
        }
        void gap(int px) { if (!rows.empty()) rows.back().gapAfter += px; else top += px; }
        void clear() { rows.clear(); owned.clear(); }

        template <class C> C* own(C* c) { owned.add(c); addAndMakeVisible(c); return c; }

        int heightFor(int width) const
        {
            int y = top;
            const int inner = width - 2 * padding;
            for (auto& r : rows) y += rowH(r, inner) + r.gapAfter;
            return y + 6;
        }

        void resized() override
        {
            const int inner = getWidth() - 2 * padding;
            int y = top;
            for (auto& r : rows)
            {
                const int h = rowH(r, inner);
                int fixed = 0, flex = 0;
                for (auto w : r.widths) { fixed += w; if (w == 0) ++flex; }
                const int gaps = juce::jmax(0, (int) r.comps.size() - 1) * 8;
                const int flexW = flex > 0 ? juce::jmax(0, (inner - fixed - gaps) / flex) : 0;
                int total = gaps;
                for (auto w : r.widths) total += w > 0 ? w : flexW;
                int x = padding + (r.alignRight ? inner - total : 0);
                for (size_t i = 0; i < r.comps.size(); ++i)
                {
                    const int w = r.widths[i] > 0 ? r.widths[i] : flexW;
                    r.comps[i]->setBounds(x, y, w, h);
                    x += w + 8;
                }
                y += h + r.gapAfter;
            }
            const int want = y + 6;
            if (getHeight() != want)
            {
                setSize(getWidth(), want);
                if (onHeightChanged) onHeightChanged();
            }
        }

        void paint(juce::Graphics& g) override { if (paintBackground) g.fillAll(background); }

    private:
        std::vector<Row> rows;
        juce::OwnedArray<juce::Component> owned;

        static int rowH(const Row& r, int inner)
        {
            if (r.sizedBy == nullptr) return r.height;
            if (auto* t = dynamic_cast<WrapText*>(r.sizedBy)) return t->heightFor(inner);
            if (auto* c = dynamic_cast<ChoiceCard*>(r.sizedBy)) return c->heightFor(inner);
            if (auto* p = dynamic_cast<SyncPage*>(r.sizedBy)) return p->heightFor(inner);
            return r.height;
        }
    };

    /** A framed paper panel (the pairing code). Text colours should be ink. */
    struct PaperPanel : public SyncPage
    {
        PaperPanel() { padding = 14; top = 12; paintBackground = false; }
        void paint(juce::Graphics& g) override { Pixel::box(g, getLocalBounds(), Theme::paperLight); }
    };

    /** Depth-first search by component ID (tests drive the sync screens through these IDs). */
    inline juce::Component* findById(juce::Component* root, const juce::String& id)
    {
        if (root == nullptr) return nullptr;
        if (root->getComponentID() == id) return root;
        for (auto* c : root->getChildren())
            if (auto* hit = findById(c, id)) return hit;
        return nullptr;
    }
}
