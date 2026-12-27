#pragma once

#include <vector>

namespace bl::ui {

struct CommandItem {
    int width;
    bool separator = false;
    bool preferred = false;
};

struct CommandLayout {
    std::vector<bool> visible;
    bool more = false;
};

// Keep the original order on both sides of the overflow menu. Remove commands from the right,
// keeping the common tools until last. A separator only takes space between two visible groups.
inline CommandLayout fitCommands(const std::vector<CommandItem>& items, int room, int gap, int moreWidth) {
    CommandLayout layout;
    layout.visible.resize(items.size(), true);
    auto width = [&] {
        int used = 0;
        int separator = -1;
        for (int i = 0; i < static_cast<int>(items.size()); ++i) {
            if (items[i].separator) {
                layout.visible[i] = false;
                separator = i;
            } else if (layout.visible[i]) {
                if (used && separator >= 0) {
                    layout.visible[separator] = true;
                    used += gap + items[separator].width;
                }
                separator = -1;
                used += (used ? gap : 0) + items[i].width;
            }
        }
        return used;
    };
    if (width() <= room) {
        return layout;
    }
    layout.more = true;
    for (bool preferred : {false, true}) {
        for (int i = static_cast<int>(items.size()) - 1; i >= 0; --i) {
            if (!items[i].separator && items[i].preferred == preferred) {
                layout.visible[i] = false;
                if (width() + gap + moreWidth <= room) {
                    return layout;
                }
            }
        }
    }
    return layout;
}

} // namespace bl::ui
