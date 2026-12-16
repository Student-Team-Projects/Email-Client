#include "html_text_view.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct TextToken {
    std::string text;
    int cols = 0;
    bool isSpace = false;
    TextStyle style = TextStyle::Normal;
    std::string customColor;
    std::string customBgColor;
};

std::string to_lower_trim(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    const auto last = s.find_last_not_of(" \t\r\n");
    s = s.substr(first, last - first + 1);
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

int clamp_byte(int v) {
    if (v < 0) return 0;
    if (v > 255) return 255;
    return v;
}

TColorRGB map_fore_color(TColorRGB c) {
    if (c.r == 0 && c.g == 0 && c.b == 0) {
        return TColorRGB(255, 255, 255);
    }
    return c;
}

std::optional<TColorRGB> parse_rgb_color(const std::string& raw) {
    const std::string c = to_lower_trim(raw);
    if (c.empty()) return std::nullopt;

    if (c[0] == '#') {
        try {
            if (c.size() == 7) {
                const int r = std::stoi(c.substr(1, 2), nullptr, 16);
                const int g = std::stoi(c.substr(3, 2), nullptr, 16);
                const int b = std::stoi(c.substr(5, 2), nullptr, 16);
                return TColorRGB(clamp_byte(r), clamp_byte(g), clamp_byte(b));
            }
            if (c.size() == 4) {
                const int r = std::stoi(std::string(2, c[1]), nullptr, 16);
                const int g = std::stoi(std::string(2, c[2]), nullptr, 16);
                const int b = std::stoi(std::string(2, c[3]), nullptr, 16);
                return TColorRGB(clamp_byte(r), clamp_byte(g), clamp_byte(b));
            }
        } catch (...) {
            return std::nullopt;
        }
        return std::nullopt;
    }

    if (c.rfind("rgb(", 0) == 0 && c.back() == ')') {
        const std::string inside = c.substr(4, c.size() - 5);
        int vals[3] = {0, 0, 0};
        size_t start = 0;
        for (int idx = 0; idx < 3; ++idx) {
            if (start >= inside.size()) return std::nullopt;
            const size_t comma = inside.find(',', start);
            const std::string part = to_lower_trim(
                comma == std::string::npos ? inside.substr(start) : inside.substr(start, comma - start)
            );
            try {
                vals[idx] = clamp_byte(std::stoi(part));
            } catch (...) {
                return std::nullopt;
            }
            if (comma == std::string::npos) {
                if (idx != 2) return std::nullopt;
                break;
            }
            start = comma + 1;
        }
        return TColorRGB(vals[0], vals[1], vals[2]);
    }

    if (c == "black" || c == "czarny") return TColorRGB(0, 0, 0);
    if (c == "white" || c == "biały" || c == "bialy") return TColorRGB(255, 255, 255);
    if (c == "red" || c == "czerwony") return TColorRGB(255, 0, 0);
    if (c == "green" || c == "zielony" || c == "lime") return TColorRGB(0, 255, 0);
    if (c == "blue" || c == "niebieski") return TColorRGB(0, 0, 255);
    if (c == "yellow" || c == "żółty" || c == "zolty") return TColorRGB(255, 255, 0);
    if (c == "cyan" || c == "aqua") return TColorRGB(0, 255, 255);
    if (c == "magenta" || c == "fuchsia" || c == "fioletowy") return TColorRGB(255, 0, 255);
    if (c == "purple" || c == "violet") return TColorRGB(160, 32, 240);
    if (c == "pink" || c == "różowy" || c == "rozowy") return TColorRGB(255, 192, 203);
    if (c == "orange" || c == "pomarańczowy" || c == "pomaranczowy") return TColorRGB(255, 165, 0);
    if (c == "gray" || c == "grey" || c == "szary") return TColorRGB(128, 128, 128);

    return std::nullopt;
}

size_t utf8_char_bytes(unsigned char lead) {
    if ((lead & 0x80u) == 0u) return 1;
    if ((lead & 0xE0u) == 0xC0u) return 2;
    if ((lead & 0xF0u) == 0xE0u) return 3;
    if ((lead & 0xF8u) == 0xF0u) return 4;
    return 1;
}

bool decode_utf8_codepoint(const std::string& s, size_t pos, char32_t& cp, size_t& bytes) {
    if (pos >= s.size()) return false;

    const unsigned char b0 = static_cast<unsigned char>(s[pos]);
    bytes = utf8_char_bytes(b0);

    if (pos + bytes > s.size()) {
        cp = static_cast<char32_t>(b0);
        bytes = 1;
        return true;
    }

    if (bytes == 1) {
        cp = static_cast<char32_t>(b0);
        return true;
    }

    char32_t acc = 0;
    if (bytes == 2) {
        acc = b0 & 0x1Fu;
    } else if (bytes == 3) {
        acc = b0 & 0x0Fu;
    } else {
        acc = b0 & 0x07u;
    }

    for (size_t i = 1; i < bytes; ++i) {
        const unsigned char bx = static_cast<unsigned char>(s[pos + i]);
        if ((bx & 0xC0u) != 0x80u) {
            cp = static_cast<char32_t>(b0);
            bytes = 1;
            return true;
        }
        acc = (acc << 6) | (bx & 0x3Fu);
    }

    cp = acc;
    return true;
}

int codepoint_columns(char32_t cp) {
    if (cp == U'\t') return 4;
    if (cp < 0x20u || (cp >= 0x7Fu && cp < 0xA0u)) return 0;
    if ((cp >= 0x1100u && cp <= 0x115Fu) ||
        (cp >= 0x2E80u && cp <= 0xA4CFu && cp != 0x303Fu) ||
        (cp >= 0xAC00u && cp <= 0xD7A3u) ||
        (cp >= 0xF900u && cp <= 0xFAFFu) ||
        (cp >= 0xFE10u && cp <= 0xFE19u) ||
        (cp >= 0xFE30u && cp <= 0xFE6Fu) ||
        (cp >= 0xFF00u && cp <= 0xFF60u) ||
        (cp >= 0xFFE0u && cp <= 0xFFE6u) ||
        (cp >= 0x20000u && cp <= 0x2FFFDu) ||
        (cp >= 0x30000u && cp <= 0x3FFFDu)) {
        return 2;
    }
    return 1;
}

int utf8_display_width(const std::string& s) {
    int width = 0;
    size_t pos = 0;
    while (pos < s.size()) {
        char32_t cp = 0;
        size_t bytes = 1;
        decode_utf8_codepoint(s, pos, cp, bytes);
        width += codepoint_columns(cp);
        pos += bytes;
    }
    return width;
}

bool is_break_space(char32_t cp) {
    return cp == U' ' || cp == U'\t';
}

std::vector<TextToken> tokenize_span(const TextSpan& span) {
    std::vector<TextToken> tokens;
    const std::string& text = span.text;
    size_t pos = 0;

    while (pos < text.size()) {
        char32_t firstCp = 0;
        size_t firstBytes = 1;
        decode_utf8_codepoint(text, pos, firstCp, firstBytes);
        const bool spaceToken = is_break_space(firstCp);

        size_t end = pos + firstBytes;
        int cols = codepoint_columns(firstCp);

        while (end < text.size()) {
            char32_t nextCp = 0;
            size_t nextBytes = 1;
            decode_utf8_codepoint(text, end, nextCp, nextBytes);
            if (is_break_space(nextCp) != spaceToken) {
                break;
            }
            cols += codepoint_columns(nextCp);
            end += nextBytes;
        }

        tokens.push_back(TextToken{
            text.substr(pos, end - pos),
            cols,
            spaceToken,
            span.style,
            span.customColor,
            span.customBgColor
        });
        pos = end;
    }

    return tokens;
}

void append_wrapped_span(std::vector<TextSpan>& target, const std::string& chunk,
                         TextStyle style, const std::string& fgColor, const std::string& bgColor) {
    if (chunk.empty()) return;
    if (!target.empty() &&
        target.back().style == style &&
        target.back().customColor == fgColor &&
        target.back().customBgColor == bgColor) {
        target.back().text += chunk;
    } else {
        target.push_back({chunk, style, fgColor, bgColor});
    }
}

void append_long_word_wrapped(const TextToken& tok, int maxWidth,
                              std::vector<std::vector<TextSpan>>& wrappedLines,
                              std::vector<TextSpan>& currentWrappedSpans,
                              int& currentLineWidth) {
    size_t pos = 0;
    const std::string& text = tok.text;

    while (pos < text.size()) {
        if (currentLineWidth >= maxWidth) {
            wrappedLines.push_back(currentWrappedSpans);
            currentWrappedSpans.clear();
            currentLineWidth = 0;
        }

        const int spaceLeft = maxWidth - currentLineWidth;
        size_t chunkStart = pos;
        size_t chunkEnd = pos;
        int chunkCols = 0;

        while (chunkEnd < text.size()) {
            char32_t cp = 0;
            size_t bytes = 1;
            decode_utf8_codepoint(text, chunkEnd, cp, bytes);
            const int cols = codepoint_columns(cp);

            if (chunkCols + cols > spaceLeft) {
                if (chunkEnd == chunkStart && currentLineWidth > 0) {
                    chunkEnd = chunkStart;
                } else if (chunkEnd == chunkStart) {
                    chunkEnd += bytes;
                    chunkCols += cols;
                }
                break;
            }

            chunkEnd += bytes;
            chunkCols += cols;
        }

        if (chunkEnd == chunkStart) {
            wrappedLines.push_back(currentWrappedSpans);
            currentWrappedSpans.clear();
            currentLineWidth = 0;
            continue;
        }

        append_wrapped_span(
            currentWrappedSpans,
            text.substr(chunkStart, chunkEnd - chunkStart),
            tok.style,
            tok.customColor,
            tok.customBgColor
        );
        currentLineWidth += chunkCols;
        pos = chunkEnd;
    }
}

TColorAttr apply_span_colors(const TextSpan& span, TColorAttr baseAttr) {
    TColorAttr attr = baseAttr;

    if (!span.customColor.empty()) {
        if (const auto fg = parse_rgb_color(span.customColor)) {
            setFore(attr, map_fore_color(*fg));
        }
    }

    if (!span.customBgColor.empty()) {
        if (const auto bg = parse_rgb_color(span.customBgColor)) {
            setBack(attr, *bg);
        }
    }

    return attr;
}

} // namespace

TColorAttr HtmlTextView::resolveForeColor(const std::string& hexColor, TColorAttr defaultAttr) const {
    if (const auto fg = parse_rgb_color(hexColor)) {
        TColorAttr attr = defaultAttr;
        setFore(attr, map_fore_color(*fg));
        return attr;
    }
    return defaultAttr;
}

void HtmlTextView::reflowLines() {
    wrappedLines.clear();
    const int maxWidth = size.x > 4 ? size.x - 1 : (size.x > 0 ? size.x : 40);

    for (const auto& line : lines) {
        if (line.spans.empty()) {
            wrappedLines.push_back({});
            continue;
        }

        std::vector<TextSpan> currentWrappedSpans;
        int currentLineWidth = 0;

        for (const auto& span : line.spans) {
            std::vector<TextToken> tokens = tokenize_span(span);

            for (const auto& tok : tokens) {
                if (tok.isSpace) {
                    if (currentWrappedSpans.empty() || currentLineWidth == 0) {
                        continue;
                    }
                    if (currentLineWidth + tok.cols > maxWidth) {
                        wrappedLines.push_back(currentWrappedSpans);
                        currentWrappedSpans.clear();
                        currentLineWidth = 0;
                        continue;
                    }
                    append_wrapped_span(currentWrappedSpans, tok.text, tok.style,
                                        tok.customColor, tok.customBgColor);
                    currentLineWidth += tok.cols;
                    continue;
                }

                if (currentLineWidth + tok.cols > maxWidth) {
                    if (!currentWrappedSpans.empty()) {
                        wrappedLines.push_back(currentWrappedSpans);
                        currentWrappedSpans.clear();
                        currentLineWidth = 0;
                    }
                    if (tok.cols > maxWidth) {
                        append_long_word_wrapped(tok, maxWidth, wrappedLines,
                                               currentWrappedSpans, currentLineWidth);
                        continue;
                    }
                }

                append_wrapped_span(currentWrappedSpans, tok.text, tok.style,
                                    tok.customColor, tok.customBgColor);
                currentLineWidth += tok.cols;
            }
        }

        if (!currentWrappedSpans.empty() || wrappedLines.empty()) {
            wrappedLines.push_back(currentWrappedSpans);
        }
    }

    setLimit(0, static_cast<int>(wrappedLines.size()));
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

    const int startY = delta.y > 0 ? delta.y : 0;

    for (int y = 0; y < r.b.y; ++y) {
        const int lineIdx = startY + y;
        buf.moveChar(0, ' ', defaultAttr, size.x);

        if (lineIdx >= 0 && lineIdx < static_cast<int>(wrappedLines.size())) {
            const auto& spanList = wrappedLines[lineIdx];
            int currentX = 0;

            for (const auto& span : spanList) {
                if (currentX >= size.x) break;

                TColorAttr attr = apply_span_colors(span, defaultAttr);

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

                const int remainingCols = size.x - currentX;
                const int spanCols = utf8_display_width(span.text);
                const int drawCols = spanCols < remainingCols ? spanCols : remainingCols;

                buf.moveStr(currentX, span.text.c_str(), attr, drawCols, 0);
                currentX += spanCols;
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
