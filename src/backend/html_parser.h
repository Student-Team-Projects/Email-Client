#pragma once
#include <string>
#include <vector>

class MessageHeader;

enum class TextStyle {
    Normal,
    Bold,
    Italic,
    Underline,
    Header,
    Quote,
    Link,
    Bullet
};

struct TextSpan {
    std::string text;
    TextStyle style = TextStyle::Normal;
    std::string customColor = "";
    std::string customBgColor = "";
};

struct StyledLine {
    std::vector<TextSpan> spans;
};

struct ListContext {
    bool ordered = false;
    int depth = 0; // 0..2
    int itemIndex = 0;
};

class HtmlParser {
public:
    static std::vector<StyledLine> extract_styled_lines(const std::string& html);
    static std::vector<StyledLine> plain_text_to_styled_lines(const std::string& plainText);
    static std::string convert_to_utf8(const std::string& input, const std::string& fromCharset);
    static std::string decode_quoted_printable(const std::string& input);
    static void decode_quoted_printable(MessageHeader &header);
};