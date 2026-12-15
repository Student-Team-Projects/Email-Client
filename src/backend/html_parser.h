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
};

struct StyledLine {
    std::vector<TextSpan> spans;
};

class HtmlParser {
public:
    static std::vector<StyledLine> extract_styled_lines(const std::string& html);
    static std::string decode_quoted_printable(const std::string& input);
    static void decode_quoted_printable(MessageHeader &header);
};


// class MessageHeader;

// class HtmlParser {
// public:
//     // Function to extract text from HTML content
//     static std::string extract_text(const std::string& html);
//     static std::string decode_quoted_printable(const std::string& input);
//     static void decode_quoted_printable(MessageHeader& header);
// };


