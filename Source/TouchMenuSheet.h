#pragma once

#include <juce_gui_basics/juce_gui_basics.h>
#include "PixelUI.h"
#include <functional>
#include <vector>

/**
 * Touch replacement for the desktop menu bar (phones/tablets): a paper sheet of finger-sized
 * rows, grouped into the same sections as the menu bar and built from the same
 * MenuBarModel::getMenuForIndex() menus, so the two can never drift apart.
 *
 * Covers its parent below `topInset` with a scrim; tapping outside the sheet dismisses it.
 * A row with a sub-menu (e.g. Delete Track) calls onSubMenu instead of onItem.
 */
class TouchMenuSheet : public juce::Component
{
public:
    struct Item
    {
        int id = 0;
        juce::String text;
        bool enabled = true;
        bool ticked = false;
        std::unique_ptr<juce::PopupMenu> subMenu;
    };

    struct Section
    {
        juce::String title;
        std::vector<std::shared_ptr<Item>> items;
    };

    static constexpr int rowHeight = 44;
    static constexpr int headerHeight = 24;
    static constexpr int columnWidth = 264;

    std::function<void(int itemId)> onItem;
    std::function<void(const juce::PopupMenu& subMenu)> onSubMenu;
    std::function<void()> onDismiss;

    /** Builds the sections from a menu-bar model, dropping keyboard-shortcut hints like "(Ctrl+S)". */
    static std::vector<Section> fromMenuBar(juce::MenuBarModel& model)
    {
        std::vector<Section> sections;
        const auto names = model.getMenuBarNames();
        for (int i = 0; i < names.size(); ++i)
        {
            Section section;
            section.title = names[i].toUpperCase();
            const auto menu = model.getMenuForIndex(i, names[i]);
            for (juce::PopupMenu::MenuItemIterator it(menu); it.next();)
            {
                const auto& source = it.getItem();
                if (source.isSeparator || source.isSectionHeader || source.text.isEmpty())
                    continue;

                auto item = std::make_shared<Item>();
                item->id = source.itemID;
                item->text = source.text.upToFirstOccurrenceOf("   (", false, false).trimEnd();
                item->enabled = source.isEnabled;
                item->ticked = source.isTicked;
                if (source.subMenu != nullptr)
                    item->subMenu = std::make_unique<juce::PopupMenu>(*source.subMenu);
                section.items.push_back(item);
            }
            sections.push_back(std::move(section));
        }
        return sections;
    }

    void setSections(std::vector<Section> newSections, int newTopInset)
    {
        sections = std::move(newSections);
        topInset = newTopInset;
        resized();
        repaint();
    }

    void resized() override
    {
        rows.clear();

        // Column 1: the first section (File); column 2: the rest stacked. Falls back to one
        // column if the screen is too narrow.
        const bool twoColumns = getWidth() >= 2 * columnWidth + 40 && sections.size() > 1;
        const int pad = 12;
        int colHeights[2] = {0, 0};
        for (size_t s = 0; s < sections.size(); ++s)
        {
            const int col = (twoColumns && s > 0) ? 1 : 0;
            colHeights[col] += headerHeight + (int) sections[s].items.size() * rowHeight;
        }

        const int sheetW = (twoColumns ? 2 * columnWidth + 16 : columnWidth) + 2 * pad;
        const int sheetH = juce::jmax(colHeights[0], colHeights[1]) + 2 * pad;
        sheet = {8, topInset - 6, sheetW, juce::jmin(sheetH, getHeight() - topInset)};

        int y[2] = {sheet.getY() + pad, sheet.getY() + pad};
        for (size_t s = 0; s < sections.size(); ++s)
        {
            const int col = (twoColumns && s > 0) ? 1 : 0;
            const int x = sheet.getX() + pad + col * (columnWidth + 16);
            headers.set((int) s, {x, y[col], columnWidth, headerHeight});
            y[col] += headerHeight;
            for (auto& item : sections[s].items)
            {
                rows.push_back({item, {x, y[col], columnWidth, rowHeight}});
                y[col] += rowHeight;
            }
        }
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(Theme::ink.withAlpha(0.55f));
        g.fillRect(getLocalBounds().withTrimmedTop(topInset));

        // Sheet: ink outline, gold inner rule, hard drop shadow (matches the FX popover).
        g.setColour(Theme::ink.withAlpha(0.6f));
        g.fillRect(sheet.translated(4, 4));
        Pixel::box(g, sheet, Theme::paperLight);
        g.setColour(Theme::selectedBorder);
        g.drawRect(sheet.reduced(Pixel::line), Pixel::line);

        g.setFont(Pixel::displayFont(8.0f));
        g.setColour(Theme::inkMuted);
        for (size_t s = 0; s < sections.size(); ++s)
            g.drawText(sections[s].title, headers[(int) s].withTrimmedLeft(4).withTrimmedTop(6), juce::Justification::centredLeft, false);

        for (size_t r = 0; r < rows.size(); ++r)
        {
            const auto& [item, bounds] = rows[r];
            if ((int) r == pressedRow && item->enabled)
            {
                g.setColour(Theme::goldLight);
                g.fillRect(bounds.withTrimmedBottom(Pixel::line));
            }
            g.setColour(Theme::borderCard);
            g.fillRect(bounds.getX(), bounds.getBottom() - Pixel::line, bounds.getWidth(), Pixel::line);

            g.setColour(item->enabled ? Theme::ink : Theme::inkMuted.withAlpha(0.5f));
            g.setFont(Pixel::uiFont(14.0f));
            g.drawText(item->text, bounds.reduced(10, 0), juce::Justification::centredLeft, true);

            auto right = bounds.reduced(10, 0).removeFromRight(20);
            if (item->ticked)
                Pixel::box(g, right.withSizeKeepingCentre(12, 12), Theme::gold);
            if (item->subMenu != nullptr)
                Pixel::glyph(g, {"k  ", "kk ", "kkk", "kk ", "k  "}, right, Theme::ink, Theme::ink, 2);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        pressedRow = rowAt(e.getPosition());
        repaint();
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        const int row = rowAt(e.getPosition());
        const bool outside = !sheet.contains(e.getMouseDownPosition()) && e.getMouseDownY() >= topInset;
        const int pressed = pressedRow;
        pressedRow = -1;
        repaint();

        if (outside)
        {
            if (onDismiss)
                onDismiss();
            return;
        }

        if (row < 0 || row != pressed)
            return;

        const auto item = rows[(size_t) row].first;
        if (!item->enabled)
            return;

        if (item->subMenu != nullptr)
        {
            if (onSubMenu)
                onSubMenu(*item->subMenu);
        }
        else if (onItem)
            onItem(item->id);
    }

    // Taps on the deck area above the scrim still reach the deck (e.g. MENU again to close).
    bool hitTest(int, int y) override { return y >= topInset; }

private:
    int rowAt(juce::Point<int> p) const
    {
        for (size_t r = 0; r < rows.size(); ++r)
            if (rows[r].second.contains(p))
                return (int) r;
        return -1;
    }

    std::vector<Section> sections;
    std::vector<std::pair<std::shared_ptr<Item>, juce::Rectangle<int>>> rows;
    juce::Array<juce::Rectangle<int>> headers;
    juce::Rectangle<int> sheet;
    int topInset = 0;
    int pressedRow = -1;
};
