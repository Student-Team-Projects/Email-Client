#include "html_parser.h"

#include <iconv.h>
#include <libxml/HTMLparser.h>
#include <libxml/tree.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <fstream>
#include <iostream>
#include <regex>
#include <sstream>
#include <stdexcept>

#include "logging/logging.hpp"
#include "mail_types.h"

namespace {

std::string to_lower(const xmlChar* str) {
    if (!str) return "";
    std::string res(reinterpret_cast<const char*>(str));
    std::transform(res.begin(), res.end(), res.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return res;
}

std::string to_lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string trim_whitespace(std::string s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return "";
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

std::string normalize_color_value(std::string val) {
    val = trim_whitespace(std::move(val));
    if (val.empty()) return "";
    // Obsługa ewentualnego !important na końcu deklaracji CSS
    static const std::regex importantRe(R"(\s*!important\s*$)", std::regex_constants::icase);
    val = std::regex_replace(val, importantRe, "");
    val = trim_whitespace(std::move(val));
    return to_lower_ascii(std::move(val));
}

std::string get_attribute(xmlNode* node, const char* attrName) {
    if (!node || !attrName) return "";
    xmlChar* attr = xmlGetProp(node, reinterpret_cast<const xmlChar*>(attrName));
    if (!attr) return "";
    std::string val(reinterpret_cast<const char*>(attr));
    xmlFree(attr);
    return val;
}

// Wyciąga kolor pierwszego planu (nie dopasowując "background-color")
std::string extract_fore_color(xmlNode* node) {
    const std::string styleAttr = get_attribute(node, "style");
    if (!styleAttr.empty()) {
        // (?<![a-zA-Z-])color\s*: nie zadziała w std::regex (brak lookbehind),
        // więc dzielimy deklaracje po ';' i sprawdzamy dokładną nazwę właściwości.
        std::stringstream ss(styleAttr);
        std::string decl;
        while (std::getline(ss, decl, ';')) {
            const auto colonPos = decl.find(':');
            if (colonPos == std::string::npos) continue;
            std::string prop = to_lower_ascii(trim_whitespace(decl.substr(0, colonPos)));
            if (prop == "color") {
                std::string col = normalize_color_value(decl.substr(colonPos + 1));
                if (!col.empty()) return col;
            }
        }
    }

    const std::string colorAttr = normalize_color_value(get_attribute(node, "color"));
    if (!colorAttr.empty()) return colorAttr;

    return "";
}

// Wyciąga kolor tła z background-color, background lub bgcolor
std::string extract_bg_color(xmlNode* node) {
    const std::string styleAttr = get_attribute(node, "style");
    if (!styleAttr.empty()) {
        std::stringstream ss(styleAttr);
        std::string decl;
        while (std::getline(ss, decl, ';')) {
            const auto colonPos = decl.find(':');
            if (colonPos == std::string::npos) continue;
            std::string prop = to_lower_ascii(trim_whitespace(decl.substr(0, colonPos)));
            if (prop == "background-color" || prop == "background") {
                std::string rawVal = normalize_color_value(decl.substr(colonPos + 1));
                if (rawVal.empty() || rawVal == "none" || rawVal == "transparent") continue;
                // Jeśli w `background` podano kilka tokenów (np. "#ffccff url(...)"), weź pierwszy sensowny kolor
                std::istringstream tokens(rawVal);
                std::string tok;
                while (tokens >> tok) {
                    if (tok.front() == '#' || tok.rfind("rgb", 0) == 0 ||
                        std::all_of(tok.begin(), tok.end(), [](unsigned char c) { return std::isalpha(c); })) {
                        return tok;
                    }
                }
            }
        }
    }

    const std::string bgAttr = normalize_color_value(get_attribute(node, "bgcolor"));
    if (!bgAttr.empty()) return bgAttr;

    return "";
}

std::string normalize_html_text(const std::string& raw, bool lineStartsEmpty, bool prevEndsWithSpace) {
    if (raw.empty()) return "";

    std::string collapsed;
    collapsed.reserve(raw.size());
    bool inWhitespace = false;

    for (unsigned char ch : raw) {
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') {
            if (!inWhitespace) {
                collapsed.push_back(' ');
                inWhitespace = true;
            }
        } else {
            collapsed.push_back(static_cast<char>(ch));
            inWhitespace = false;
        }
    }

    if (collapsed.empty()) return "";

    if (lineStartsEmpty && collapsed.front() == ' ') {
        collapsed.erase(collapsed.begin());
    } else if (prevEndsWithSpace && collapsed.front() == ' ') {
        collapsed.erase(collapsed.begin());
    }

    return collapsed;
}

bool ends_with_space(const StyledLine& line) {
    if (line.spans.empty()) return true;
    const std::string& lastText = line.spans.back().text;
    if (lastText.empty()) return true;
    unsigned char lastChar = static_cast<unsigned char>(lastText.back());
    return lastChar == ' ' || lastChar == '\t';
}

void ensure_line_exists(std::vector<StyledLine>& lines) {
    if (lines.empty()) {
        lines.push_back({});
    }
}

void append_blank_line_if_needed(std::vector<StyledLine>& lines) {
    if (!lines.empty() && !lines.back().spans.empty()) {
        lines.push_back({});
    }
}

void append_span(std::vector<StyledLine>& lines, const std::string& text,
                 TextStyle style, const std::string& fgColor, const std::string& bgColor) {
    if (text.empty()) return;
    ensure_line_exists(lines);
    auto& spans = lines.back().spans;
    if (!spans.empty() &&
        spans.back().style == style &&
        spans.back().customColor == fgColor &&
        spans.back().customBgColor == bgColor) {
        spans.back().text += text;
    } else {
        spans.push_back({text, style, fgColor, bgColor});
    }
}

void parse_node_recursive(xmlNode* node, std::vector<StyledLine>& lines,
                          TextStyle currentStyle,
                          const std::string& inheritedFgColor,
                          const std::string& inheritedBgColor) {
    for (xmlNode* current = node; current != nullptr; current = current->next) {
        std::string nodeFg = extract_fore_color(current);
        if (nodeFg.empty()) {
            nodeFg = inheritedFgColor;
        }

        std::string nodeBg = extract_bg_color(current);
        if (nodeBg.empty()) {
            nodeBg = inheritedBgColor;
        }

        if (current->type == XML_TEXT_NODE) {
            if (!current->content) continue;
            std::string raw(reinterpret_cast<const char*>(current->content));
            bool lineStartsEmpty = lines.empty() || lines.back().spans.empty();
            bool prevSpace = !lines.empty() && ends_with_space(lines.back());

            std::string cleaned = normalize_html_text(raw, lineStartsEmpty, prevSpace);
            append_span(lines, cleaned, currentStyle, nodeFg, nodeBg);
            continue;
        }

        if (current->type != XML_ELEMENT_NODE) continue;

        std::string tag = to_lower(current->name);

        if (tag == "style" || tag == "script" || tag == "head" || tag == "meta" || tag == "title") {
            continue;
        }

        if (tag == "br") {
            lines.push_back({});
            continue;
        }

        if (tag == "hr") {
            append_blank_line_if_needed(lines);
            lines.push_back({{{"----------------------------------------", TextStyle::Quote, nodeFg, nodeBg}}});
            lines.push_back({});
            continue;
        }

        if (tag == "p" || tag == "div" || tag == "tr" || tag == "section" || tag == "article") {
            append_blank_line_if_needed(lines);
            parse_node_recursive(current->children, lines, currentStyle, nodeFg, nodeBg);
            append_blank_line_if_needed(lines);
            continue;
        }

        if (tag == "blockquote") {
            append_blank_line_if_needed(lines);
            parse_node_recursive(current->children, lines, TextStyle::Quote, nodeFg, nodeBg);
            append_blank_line_if_needed(lines);
            continue;
        }

        if (tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4" || tag == "h5" || tag == "h6") {
            append_blank_line_if_needed(lines);
            parse_node_recursive(current->children, lines, TextStyle::Header, nodeFg, nodeBg);
            append_blank_line_if_needed(lines);
            continue;
        }

        if (tag == "ul" || tag == "ol") {
            append_blank_line_if_needed(lines);
            parse_node_recursive(current->children, lines, currentStyle, nodeFg, nodeBg);
            append_blank_line_if_needed(lines);
            continue;
        }

        if (tag == "li") {
            std::vector<StyledLine> subLines;
            parse_node_recursive(current->children, subLines, TextStyle::Normal, nodeFg, nodeBg);

            std::vector<TextSpan> liSpans;
            liSpans.push_back({"  • ", TextStyle::Bullet, nodeFg, nodeBg});
            for (const auto& sub : subLines) {
                for (const auto& span : sub.spans) {
                    if (!liSpans.empty() &&
                        liSpans.back().style == span.style &&
                        liSpans.back().customColor == span.customColor &&
                        liSpans.back().customBgColor == span.customBgColor) {
                        liSpans.back().text += span.text;
                    } else {
                        liSpans.push_back(span);
                    }
                }
            }
            lines.push_back({liSpans});
            continue;
        }

        if (tag == "b" || tag == "strong") {
            TextStyle nextStyle = (currentStyle == TextStyle::Header) ? TextStyle::Header : TextStyle::Bold;
            parse_node_recursive(current->children, lines, nextStyle, nodeFg, nodeBg);
            continue;
        }

        if (tag == "i" || tag == "em") {
            TextStyle nextStyle = (currentStyle == TextStyle::Header) ? TextStyle::Header : TextStyle::Italic;
            parse_node_recursive(current->children, lines, nextStyle, nodeFg, nodeBg);
            continue;
        }

        if (tag == "u") {
            TextStyle nextStyle = (currentStyle == TextStyle::Header) ? TextStyle::Header : TextStyle::Underline;
            parse_node_recursive(current->children, lines, nextStyle, nodeFg, nodeBg);
            continue;
        }

        if (tag == "a") {
            std::string href = trim_whitespace(get_attribute(current, "href"));
            parse_node_recursive(current->children, lines, TextStyle::Link, nodeFg, nodeBg);
            if (!href.empty() && href.front() != '#' && !lines.empty() && !lines.back().spans.empty()) {
                append_span(lines, " [" + href + "]", TextStyle::Link, nodeFg, nodeBg);
            }
            continue;
        }

        if (tag == "img") {
            std::string alt = trim_whitespace(get_attribute(current, "alt"));
            if (!alt.empty()) {
                append_span(lines, "[Obraz: " + alt + "]", TextStyle::Normal, nodeFg, nodeBg);
            }
            continue;
        }

        parse_node_recursive(current->children, lines, currentStyle, nodeFg, nodeBg);
    }
}

} // namespace

std::string HtmlParser::convert_to_utf8(const std::string& input, const std::string& fromCharset) {
    if (input.empty() || fromCharset.empty()) {
        return input;
    }

    const std::string lower = to_lower_ascii(fromCharset);
    if (lower == "utf-8" || lower == "utf8") {
        return input;
    }

    iconv_t cd = iconv_open("UTF-8", fromCharset.c_str());
    if (cd == reinterpret_cast<iconv_t>(-1)) {
        return input;
    }

    std::string output;
    output.resize(input.size() * 4 + 16);

    char* inBuf = const_cast<char*>(input.data());
    size_t inBytesLeft = input.size();
    char* outBuf = output.data();
    size_t outBytesLeft = output.size();

    while (inBytesLeft > 0) {
        const size_t res = iconv(cd, &inBuf, &inBytesLeft, &outBuf, &outBytesLeft);
        if (res == static_cast<size_t>(-1)) {
            if (errno == E2BIG) {
                const size_t used = output.size() - outBytesLeft;
                output.resize(output.size() * 2);
                outBuf = output.data() + used;
                outBytesLeft = output.size() - used;
                continue;
            }
            if (outBytesLeft > 0) {
                *outBuf++ = *inBuf++;
                --inBytesLeft;
                --outBytesLeft;
            } else {
                break;
            }
        }
    }

    iconv_close(cd);
    output.resize(output.size() - outBytesLeft);
    return output;
}

std::vector<StyledLine> HtmlParser::plain_text_to_styled_lines(const std::string& plainText) {
    std::vector<StyledLine> lines;
    std::string normalized = plainText;
    normalized.erase(std::remove(normalized.begin(), normalized.end(), '\r'), normalized.end());

    std::istringstream iss(normalized);
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) {
            lines.push_back({});
        } else {
            lines.push_back({{{std::move(line), TextStyle::Normal, "", ""}}});
        }
    }

    if (lines.empty()) {
        lines.push_back({});
    }
    return lines;
}

std::string HtmlParser::decode_quoted_printable(const std::string& input) {
    std::ostringstream output;
    for (size_t i = 0; i < input.length(); ++i) {
        if (input[i] == '=') {
            if (i + 1 < input.length() && input[i + 1] == '\n') {
                i += 1;
                continue;
            }
            if (i + 2 < input.length() && input[i + 1] == '\r' && input[i + 2] == '\n') {
                i += 2;
                continue;
            }
            if (i + 2 < input.length() &&
                std::isxdigit(static_cast<unsigned char>(input[i + 1])) &&
                std::isxdigit(static_cast<unsigned char>(input[i + 2]))) {
                std::string hex = input.substr(i + 1, 2);
                output << static_cast<char>(std::stoi(hex, nullptr, 16));
                i += 2;
                continue;
            }
        }
        output << input[i];
    }
    return output.str();
}

void HtmlParser::decode_quoted_printable(MessageHeader& header) {
    header.recipient = HtmlParser::decode_quoted_printable(header.recipient);
    header.sender = HtmlParser::decode_quoted_printable(header.sender);
    header.subject = HtmlParser::decode_quoted_printable(header.subject);
}

std::vector<StyledLine> HtmlParser::extract_styled_lines(const std::string& html) {
    std::vector<StyledLine> lines;
    if (html.empty()) return lines;

    std::string decoded = decode_quoted_printable(html);

    htmlDocPtr doc = htmlReadMemory(
        decoded.c_str(),
        static_cast<int>(decoded.size()),
        nullptr,
        "UTF-8",
        HTML_PARSE_RECOVER | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING
    );
    if (!doc) return lines;

    xmlNode* root = xmlDocGetRootElement(doc);
    if (root) {
        parse_node_recursive(root, lines, TextStyle::Normal, "", "");
    }
    xmlFreeDoc(doc);

    return lines;
}
