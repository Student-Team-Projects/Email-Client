#pragma once

#define Uses_TScroller
#define Uses_TScrollBar
#define Uses_TDrawBuffer
#define Uses_TRect
#include <tvision/tv.h>

#include <string>
#include <vector>
#include "backend/html_parser.h"

class HtmlTextView : public TScroller {
    std::vector<StyledLine> lines;
    std::vector<std::vector<TextSpan>> wrappedLines;

    TColorAttr resolveForeColor(const std::string& hexColor, TColorAttr defaultAttr) const;
    void reflowLines();

public:
    HtmlTextView(const TRect& bounds, TScrollBar* aHScrollBar, TScrollBar* aVScrollBar, const std::vector<StyledLine>& aLines);
    virtual void setState(ushort aState, bool enable) override;
    virtual void draw() override;
    void setLines(const std::vector<StyledLine>& newLines);
};