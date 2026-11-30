#ifndef DOSBOX_KIOSK_UI_CAROUSEL_INTERNAL_H
#define DOSBOX_KIOSK_UI_CAROUSEL_INTERNAL_H

// Small helpers shared by the ViewCarousel translation units
// (src/kiosk/ui/view_carousel.cpp and src/kiosk/ui/carousel/*.cpp).

#include <cctype>
#include <cstddef>
#include <string>

namespace kiosk_carousel {

inline std::string ToLowerCopy(const std::string& s) {
    std::string out = s;
    for (size_t i = 0; i < out.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(out[i])));
    }
    return out;
}

} // namespace kiosk_carousel

#endif // DOSBOX_KIOSK_UI_CAROUSEL_INTERNAL_H
