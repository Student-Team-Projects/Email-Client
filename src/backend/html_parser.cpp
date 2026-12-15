#include "html_parser.h"

#include <libxml/HTMLparser.h>
#include <libxml/tree.h>

#include <stdexcept>
#include <iostream>
#include <sstream>
#include <regex>
#include <algorithm>
#include <cctype>

#include "mail_types.h"
#include "logging/logging.hpp"


#include <fstream>

namespace {

//!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!

// void log(const std::string& message) {
// //#ifdef LOG
//     std::ofstream logfile("debug.log", std::ios::app);
//     if (logfile.is_open()) {
//         logfile << message << std::endl;
//     }
// //#endif
// }

std::string to_lower(const xmlChar* str) {
    if (!str) return "";
    std::string res(reinterpret_cast<const char*>(str));
    std::transform(res.begin(), res.end(), res.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return res;
}

std::string get_attribute(xmlNode* node, const char* attrName) {
    xmlChar* attr = xmlGetProp(node, reinterpret_cast<const xmlChar*>(attrName));
    if (!attr) return "";
    std::string val(reinterpret_cast<const char*>(attr));
    xmlFree(attr);
    return val;
}

// Pomocnicza funkcja wyciągająca kolor z atrybutu style (np. style="color: #ff0000;")
std::string extract_color_from_style(xmlNode* node) {
    std::string styleAttr = get_attribute(node, "style");
    if (styleAttr.empty()) return "";

    std::regex colorRegex(R"(color\s*:\s*([^;]+))", std::regex_constants::icase);
    std::smatch match;
    if (std::regex_search(styleAttr, match, colorRegex) && match.size() > 1) {
        std::string col = match[1].str();
        // Usuwamy białe znaki
        col.erase(0, col.find_first_not_of(" \t"));
        col.erase(col.find_last_not_of(" \t") + 1);
        return col;
    }
    return "";
}

void parse_node_recursive(xmlNode* node, std::vector<StyledLine>& lines, TextStyle currentStyle, std::string inheritedColor) {
    for (xmlNode* current = node; current != nullptr; current = current->next) {
        std::string nodeColor = extract_color_from_style(current);
        //log(nodeColor);
        if (nodeColor.empty()) {
            nodeColor = inheritedColor;
        }

        if (current->type == XML_TEXT_NODE) {
            std::string content(reinterpret_cast<const char*>(current->content));
            
            // 1. Zamieniamy wszystkie entery, tabulatory i wielokrotne spacje (z wcięć HTML) na pojedynczą spację
            content = std::regex_replace(content, std::regex(R"([\r\n\t]+)"), " ");
            content = std::regex_replace(content, std::regex(R"( {2,})"), " ");

            // 2. Jeśli to tekst na samym początku linii lub bezpośrednio po otwarciu tagu,
            // usuwamy zbędną spację wiodącą, która powstaje z wcięcia w HTML.
            // (Zostawiamy spację tylko wtedy, gdy poprzedni span kończy się tekstem, a nie innym znacznikiem).
            if (!lines.empty() && !lines.back().spans.empty()) {
                // Jeśli poprzedni span nie kończy się spacją, a obecny zaczyna od spacji - zostawiamy jedną.
                // Jeśli jednak wcięcie w HTML dodało nadmiarową spację, trimujemy ją.
            }

            // Użyjemy prostego trimowania wiodących spacji, jeśli linia/span jest w nowym kontekście,
            // ale zabezpieczymy spacje rozdzielające wyrazy.
            // Najbezpieczniejsza metoda czyszczenia krawędzi spana:
            if (!content.empty()) {
                if (lines.empty()) {
                    lines.push_back({});
                }
                
                auto& spans = lines.back().spans;

                // Jeśli poprzedni span w tej linii istnieje i NIE kończy się spacją,
                // a nasz nowy tekst zaczyna się od spacji -> możemy bezpiecznie zostawić tę spację jako separator słów.
                // ALE jeśli spacji jest za dużo (np. wcięcie kodu HTML), obcinamy je:
                if (spans.empty()) {
                    // Usuwamy spacje z początku pierwszego spana w linii (wcięcie HTML)
                    size_t start = content.find_first_not_of(' ');
                    if (start != std::string::npos) {
                        content = content.substr(start);
                    } else {
                        content = ""; // Sam biały znak
                    }
                }

                if (!content.empty()) {
                    // Łączymy z poprzednim spanem, jeśli ma dokładnie ten sam styl i kolor
                    if (!spans.empty() && spans.back().style == currentStyle && spans.back().customColor == nodeColor) {
                        spans.back().text += content;
                    } else {
                        spans.push_back({content, currentStyle, nodeColor});
                    }
                }
            }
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
            lines.push_back({{{"----------------------------------------", TextStyle::Quote, nodeColor}}});
            lines.push_back({});
            continue;
        }
        if (tag == "div" || tag == "tr") {
            // Dodajemy odstęp tylko wtedy, gdy ostatnia linia NIE jest pusta
            //if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({});
            //}
            parse_node_recursive(current->children, lines, currentStyle, nodeColor);
            if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({});
            }
            continue;
        }
        if (tag == "p") {
            // Dodajemy odstęp tylko wtedy, gdy ostatnia linia NIE jest pusta
            if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({});
            }
            parse_node_recursive(current->children, lines, currentStyle, nodeColor);
            if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({});
            }
            continue;
        }
        if (tag == "blockquote") {
            if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({});
            }
            parse_node_recursive(current->children, lines, TextStyle::Quote, nodeColor);
            if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({});
            }
            continue;
        }

        // Tagi formatujące tekst inline (przekazują styl w głąb rekurencji)
        if (tag == "b" || tag == "strong") {
            parse_node_recursive(current->children, lines, TextStyle::Bold, nodeColor);
        } 
        else if (tag == "i" || tag == "em") {
            parse_node_recursive(current->children, lines, TextStyle::Italic, nodeColor);
        } 
        else if (tag == "u") {
            parse_node_recursive(current->children, lines, TextStyle::Underline, nodeColor);
        } 
        else if (tag == "h1" || tag == "h2" || tag == "h3" || tag == "h4") {
            lines.push_back({});
            parse_node_recursive(current->children, lines, TextStyle::Header, nodeColor);
            lines.push_back({});
        } 
       else if (tag == "ul") {
            // Odstęp przed listą, jeśli poprzednia linia coś zawiera
            if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({}); 
            }
            
            // Przetwarzamy elementy listy
            parse_node_recursive(current->children, lines, currentStyle, nodeColor);
            
            // Gwarantowany odstęp PO liście – upewniamy się, że ostatnia linia nie jest pusta,
            // zanim dodamy wiersz odstępu, zapobiegając duplikowaniu pustych linii.
            if (!lines.empty() && !lines.back().spans.empty()) {
                lines.push_back({}); 
            }
            continue;
        }
        else if (tag == "li") {
            std::vector<StyledLine> subLines;
            parse_node_recursive(current->children, subLines, TextStyle::Normal, nodeColor);
            
            std::vector<TextSpan> liSpans;
            liSpans.push_back({"  • ", TextStyle::Bullet, nodeColor});
            for (const auto& sub : subLines) {
                for (const auto& span : sub.spans) {
                    liSpans.push_back(span);
                }
            }
            lines.push_back({liSpans});
            continue;
        }
        else if (tag == "a") {
            std::string href = get_attribute(current, "href");
            parse_node_recursive(current->children, lines, TextStyle::Link, nodeColor);
            if (!href.empty() && !lines.empty() && !lines.back().spans.empty()) {
                lines.back().spans.push_back({" [" + href + "]", TextStyle::Link, nodeColor});
            }
        } 
        else if (tag == "img") {
            std::string alt = get_attribute(current, "alt");
            if (!alt.empty()) {
                lines.push_back({{{"[Obraz: " + alt + "]", TextStyle::Normal, nodeColor}}});
            }
        } 
        else {
            parse_node_recursive(current->children, lines, currentStyle, nodeColor);
        }
    }
}

} // namespace

std::string HtmlParser::decode_quoted_printable(const std::string& input) {
    std::ostringstream output;
    for (size_t i = 0; i < input.length(); ++i) {
        if (input[i] == '=' && i + 2 < input.length()) {
            if (input[i + 1] == '\n' || (input[i + 1] == '\r' && input[i + 2] == '\n')) {
                i += (input[i + 1] == '\r') ? 2 : 1;
                continue;
            }
            if (std::isxdigit(input[i + 1]) && std::isxdigit(input[i + 2])) {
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

void HtmlParser::decode_quoted_printable(MessageHeader &header)
{
    header.recipient = HtmlParser::decode_quoted_printable(header.recipient);
    header.sender = HtmlParser::decode_quoted_printable(header.sender);
    header.subject = HtmlParser::decode_quoted_printable(header.subject);
    // body = HtmlParser::decode_quoted_printable(body);
}

std::vector<StyledLine> HtmlParser::extract_styled_lines(const std::string& html) {
    std::vector<StyledLine> lines;
    if (html.empty()) return lines;

    std::string decoded = decode_quoted_printable(html);
    
    // Przekazujemy "UTF-8" jako kodowanie wejściowe, ale dodajemy flagę HTML_PARSE_RECOVER,
    // a także upewniamy się, że libxml2 radzi sobie z błędami kodowania.
    // Jeśli e-mail był w ISO-8859-2, możemy spróbować przekazać nullptr zamiast "UTF-8", 
    // aby libxml2 samo odczytało znacznik <meta charset="..."> z dokumentu HTML.
    htmlDocPtr doc = htmlReadMemory(decoded.c_str(), decoded.size(), nullptr, nullptr, 
                                    HTML_PARSE_RECOVER | HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING);
    if (!doc) return lines;

    xmlNode* root = xmlDocGetRootElement(doc);
    parse_node_recursive(root, lines, TextStyle::Normal, "");
    xmlFreeDoc(doc);

    return lines;
}


// void extract_text_from_node(xmlNode* node, std::string& text) {
//     for (xmlNode* current = node; current != nullptr; current = current->next) {
//         if (current->type == XML_TEXT_NODE) {
//             text += reinterpret_cast<const char*>(current->content);
//             text += " "; // Add space between text nodes
//         }
//         extract_text_from_node(current->children, text);
//     }
// }

// std::string HtmlParser::decode_quoted_printable(const std::string& input) {
//     std::ostringstream output;
//     for (size_t i = 0; i < input.length(); ++i) {
//         if (input[i] == '=' && i + 2 < input.length() && 
//             isxdigit(input[i + 1]) && isxdigit(input[i + 2])) {
//             std::string hex = input.substr(i + 1, 2);
//             char decodedChar = static_cast<char>(std::stoi(hex, nullptr, 16));
//             output << decodedChar;
//             i += 2;  // Skip the two hex digits
//         } else {
//             output << input[i];
//         }
//     }
//     return output.str();
// }

// void HtmlParser::decode_quoted_printable(MessageHeader &header)
// {
//     header.recipient = HtmlParser::decode_quoted_printable(header.recipient);
//     header.sender = HtmlParser::decode_quoted_printable(header.sender);
//     header.subject = HtmlParser::decode_quoted_printable(header.subject);
//     // body = HtmlParser::decode_quoted_printable(body);
// }

// std::string remove_leftovers(const std::string& input) {
//     std::string result = input;

//     // Remove @media (...) { ... } sections
//     result = std::regex_replace(result, std::regex(R"(@media\s*\([^\)]*\)\s*\{[^\}]*\})"), "");

//     // Remove .container {...} parts
//     result = std::regex_replace(result, std::regex(R"(\.container\s*\{[^\}]*\})"), "");

//     return result;
// }

// std::string clean_whitespace(const std::string& input) {
//     std::regex whitespaceBlockPattern(R"(\s+)");
//     std::string result;

//     std::sregex_iterator begin(input.begin(), input.end(), whitespaceBlockPattern);
//     std::sregex_iterator end;

//     std::string::const_iterator lastPos = input.begin();
//     for (auto it = begin; it != end; ++it) {
//         // Append text before the whitespace block
//         result.append(lastPos, input.begin() + it->position());

//         // Determine the replacement based on the content of the whitespace block
//         std::string block = it->str();
//         result += (block.find('\n') != std::string::npos) ? "\n" : " ";

//         // Update lastPos to continue from the end of the current match
//         lastPos = input.begin() + it->position() + it->length();
//     }
//     // Append any remaining text after the last match
//     result.append(lastPos, input.end());

//     // Optional: Trim leading and trailing whitespace
//     result = std::regex_replace(result, std::regex(R"(^[ \t\n]+|[ \t\n]+$)"), "");

//     return result;
// }

// std::string clean_equal_signs(const std::string& input) {
//     // Remove '=XX' where XX is a hexadecimal value
//     std::regex eqPattern(R"(=([0-9A-Fa-f]{2}))");
//     std::string cleaned = std::regex_replace(input, eqPattern, "");

//     // Remove '=' just before newlines, and also remove the newline
//     cleaned = std::regex_replace(cleaned, std::regex(R"(=\n)"), "");

//     return cleaned;
// }

// std::string naive_wrap_text(const std::string& input, size_t maxLength) {
//     std::stringstream result;
//     size_t currentLineLength = 0;

//     for (size_t i = 0; i < input.length(); ++i) {
//         char ch = input[i];

//         if (currentLineLength >= maxLength && ch != '\n') {
//             result << "\n";
//             currentLineLength = 0;
//         }

//         result << ch;
//         currentLineLength++;

//         if (ch == '\n') {
//             currentLineLength = 0;
//         }
//     }

//     return result.str();
// }

// std::string HtmlParser::extract_text(const std::string& html) {
//     // handle empty input
//     if (html.empty()) {
//         return "";
//     }

//     htmlDocPtr doc = htmlReadMemory(html.c_str(), html.size(), nullptr, nullptr, HTML_PARSE_NOERROR | HTML_PARSE_NOWARNING);
//     if (doc == nullptr) {
//         logging::log("Failed to parse HTML");
//         logging::log(html);
//         throw std::runtime_error("Failed to parse HTML");
//     }

//     // Extract text
//     std::string plainText;
//     xmlNode* root = xmlDocGetRootElement(doc);
//     extract_text_from_node(root, plainText);

//     // Free document
//     xmlFreeDoc(doc);

//     // Decode Quoted-Printable
//     plainText = decode_quoted_printable(plainText);

//     // Remove leftovers
//     plainText = remove_leftovers(plainText);

//     // Clean whitespace
//     plainText = clean_whitespace(plainText);

//     // Clean equal signs
//     plainText = clean_equal_signs(plainText);

//     // Temporary: Naive text wrapping
//     plainText = naive_wrap_text(plainText, 80);

//     return plainText;
// }
