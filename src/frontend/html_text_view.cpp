#include "html_text_view.hpp"
#include <stdexcept>

TColorAttr HtmlTextView::resolveForeColor(const std::string& hexColor, TColorAttr defaultAttr) const {
    if (hexColor.empty()) return defaultAttr;
    if (hexColor[0] == '#' && hexColor.length() == 7) {
        try {
            int r = std::stoi(hexColor.substr(1, 2), nullptr, 16);
            int g = std::stoi(hexColor.substr(3, 2), nullptr, 16);
            int b = std::stoi(hexColor.substr(5, 2), nullptr, 16);

            TColorAttr attr = defaultAttr;
            setFore(attr, TColorRGB(r, g, b));
            return attr;
        } catch (...) {
            return defaultAttr;
        }
    }
    return defaultAttr;
}

void HtmlTextView::reflowLines() {
    wrappedLines.clear();
    int maxWidth = size.x > 5 ? size.x - 2 : 40;

    for (const auto& line : lines) {
        if (line.spans.empty()) {
            wrappedLines.push_back({});
            continue;
        }

        std::vector<TextSpan> currentWrappedSpans;
        int currentLineWidth = 0;

        for (const auto& span : line.spans) {
            const std::string& text = span.text;
            size_t pos = 0;

            while (pos < text.length()) {
                int spaceLeft = maxWidth - currentLineWidth;
                if (spaceLeft <= 0) {
                    wrappedLines.push_back(currentWrappedSpans);
                    currentWrappedSpans.clear();
                    currentLineWidth = 0;
                    spaceLeft = maxWidth;
                }

                size_t chunkLen = text.length() - pos;
                if (static_cast<int>(chunkLen) > spaceLeft) {
                    chunkLen = static_cast<size_t>(spaceLeft);
                }

                std::string chunk = text.substr(pos, chunkLen);
                currentWrappedSpans.push_back({chunk, span.style, span.customColor});
                currentLineWidth += static_cast<int>(chunk.length());
                pos += chunkLen;
            }
        }

        if (!currentWrappedSpans.empty()) {
            wrappedLines.push_back(currentWrappedSpans);
        }
    }

    setLimit(maxWidth, static_cast<int>(wrappedLines.size()));
}

HtmlTextView::HtmlTextView(const TRect& bounds, TScrollBar* aHScrollBar, TScrollBar* aVScrollBar, const std::vector<StyledLine>& aLines)
    : TScroller(bounds, aHScrollBar, aVScrollBar), lines(aLines)
{
    reflowLines();
}

void HtmlTextView::setState(ushort aState, bool enable) {
    TScroller::setState(aState, enable);
}

void HtmlTextView::draw() {
    TDrawBuffer buf;
    TRect r = getExtent();
    TColorAttr defaultAttr = getColor(1);

    setFore(defaultAttr, TColorBIOS(0x0F));

    if (wrappedLines.empty() && !lines.empty()) {
        reflowLines();
    }

    for (int y = 0; y < r.b.y; ++y) {
        int lineIdx = delta.y + y;
        buf.moveChar(0, ' ', defaultAttr, size.x);

        if (lineIdx >= 0 && lineIdx < static_cast<int>(wrappedLines.size())) {
            const auto& spanList = wrappedLines[lineIdx];
            int currentX = 0;

            for (const auto& span : spanList) {
                TColorAttr attr = defaultAttr;

                if (!span.customColor.empty()) {
                    attr = resolveForeColor(span.customColor, defaultAttr);
                }

                switch (span.style) {
                    case TextStyle::Header:
                        setStyle(attr, slBold);
                        if (span.customColor.empty()) setFore(attr, TColorBIOS(0x0E));
                        break;
                    case TextStyle::Bold:
                        setStyle(attr, slBold);
                        break;
                    case TextStyle::Italic:
                        setStyle(attr, slItalic);
                        break;
                    case TextStyle::Underline:
                        setStyle(attr, slUnderline);
                        break;
                    case TextStyle::Link:
                        setStyle(attr, slUnderline);
                        if (span.customColor.empty()) setFore(attr, TColorBIOS(0x0B));
                        break;
                    case TextStyle::Quote:
                        setStyle(attr, slItalic);
                        if (span.customColor.empty()) setFore(attr, TColorBIOS(0x07));
                        break;
                    default:
                        break;
                }

                buf.moveStr(currentX, span.text.c_str(), attr, size.x - currentX, 0);
                currentX += static_cast<int>(span.text.length());
            }
        }

        writeLine(0, y, size.x, 1, buf);
    }
}

void HtmlTextView::setLines(const std::vector<StyledLine>& newLines) {
    lines = newLines;
    scrollTo(0, 0);
    reflowLines();
    draw();
}