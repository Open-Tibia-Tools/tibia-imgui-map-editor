#include "XmlUtils.h"

#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <fstream>
#include <spdlog/spdlog.h>
#include <string>
#include <string_view>
#include <system_error>

namespace MapEditor::IO {

namespace fs = std::filesystem;

namespace {

[[nodiscard]] bool isXmlWhitespace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

[[nodiscard]] bool isXmlNameChar(char c) noexcept {
    const unsigned char u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') ||
           (u >= '0' && u <= '9') || c == '_' || c == '-' || c == ':' ||
           c == '.';
}

[[nodiscard]] bool isAttrNameBoundary(char c) noexcept {
    return isXmlWhitespace(c) || c == '/' || c == '>' || c == '<' || c == '=';
}

void skipQuoted(std::string_view buf, size_t& i) noexcept {
    const char q = buf[i++];
    while (i < buf.size() && buf[i] != q) {
        ++i;
    }
    if (i < buf.size()) {
        ++i;
    }
}

void inspectChildTag(std::string_view tag_name_lower,
                     std::string_view parent_tag_lower,
                     std::string_view attr_slice,
                     size_t depth,
                     XmlRootPeek& out) noexcept {
    const bool check_spawn_coords = (depth == 1u);
    const bool is_creature_tag =
        (tag_name_lower == "monster" || tag_name_lower == "npc" ||
         tag_name_lower == "creature");
    const bool check_file_include =
        is_creature_tag &&
        (depth == 1u ||
         (depth == 2u &&
          (parent_tag_lower == "monsters" || parent_tag_lower == "npcs")));
    if (!check_spawn_coords && !check_file_include) {
        return;
    }
    size_t i = 0;
    while (i < attr_slice.size()) {
        while (i < attr_slice.size() && isXmlWhitespace(attr_slice[i])) {
            ++i;
        }
        const size_t name_start = i;
        while (i < attr_slice.size() && isXmlNameChar(attr_slice[i])) {
            ++i;
        }
        if (i == name_start) {
            if (i < attr_slice.size() &&
                (attr_slice[i] == '"' || attr_slice[i] == '\'')) {
                skipQuoted(attr_slice, i);
            } else if (i < attr_slice.size()) {
                ++i;
            }
            continue;
        }
        const std::string_view attr_name =
            attr_slice.substr(name_start, i - name_start);
        while (i < attr_slice.size() && isXmlWhitespace(attr_slice[i])) {
            ++i;
        }
        const bool has_eq = (i < attr_slice.size() && attr_slice[i] == '=');
        if (has_eq) {
            if (check_spawn_coords &&
                (Utils::equalsIgnoreCaseAscii(attr_name, "centerx") ||
                 Utils::equalsIgnoreCaseAscii(attr_name, "centery"))) {
                out.has_spawn_coords = true;
            } else if (check_file_include &&
                       Utils::equalsIgnoreCaseAscii(attr_name, "file")) {
                out.has_ot_file_include = true;
            }
            ++i;
            while (i < attr_slice.size() && isXmlWhitespace(attr_slice[i])) {
                ++i;
            }
            if (i < attr_slice.size() &&
                (attr_slice[i] == '"' || attr_slice[i] == '\'')) {
                skipQuoted(attr_slice, i);
            }
        } else if (i < attr_slice.size() && !isAttrNameBoundary(attr_slice[i])) {
            ++i;
        }
    }
}

[[nodiscard]] XmlRootPeek peekRootDomFallback(const fs::path& path) {
    XmlRootPeek out;
    pugi::xml_document doc;
    if (!doc.load_file(path.c_str())) {
        return out;
    }
    for (const pugi::xml_node node : doc.children()) {
        if (node.type() != pugi::node_element) {
            continue;
        }
        out.root_name_lower = Utils::toLowerAscii(node.name());
        for (const pugi::xml_node child : node.children()) {
            if (child.type() != pugi::node_element) {
                continue;
            }
            const std::string child_lower = Utils::toLowerAscii(child.name());
            const bool is_creature_tag =
                (child_lower == "monster" || child_lower == "npc" ||
                 child_lower == "creature");
            for (const pugi::xml_attribute attr : child.attributes()) {
                if (Utils::equalsIgnoreCaseAscii(attr.name(), "centerx") ||
                    Utils::equalsIgnoreCaseAscii(attr.name(), "centery")) {
                    out.has_spawn_coords = true;
                } else if (is_creature_tag &&
                           Utils::equalsIgnoreCaseAscii(attr.name(), "file")) {
                    out.has_ot_file_include = true;
                }
            }
            if (child_lower == "monsters" || child_lower == "npcs") {
                for (const pugi::xml_node grandchild : child.children()) {
                    if (grandchild.type() != pugi::node_element) {
                        continue;
                    }
                    const std::string gc_lower =
                        Utils::toLowerAscii(grandchild.name());
                    if (gc_lower == "monster" || gc_lower == "npc" ||
                        gc_lower == "creature") {
                        for (const pugi::xml_attribute attr :
                             grandchild.attributes()) {
                            if (Utils::equalsIgnoreCaseAscii(attr.name(),
                                                             "file")) {
                                out.has_ot_file_include = true;
                                break;
                            }
                        }
                    }
                    if (out.has_ot_file_include) {
                        break;
                    }
                }
            }
            if (out.has_spawn_coords && out.has_ot_file_include) {
                break;
            }
        }
        break;
    }
    return out;
}

} // namespace

pugi::xml_node XmlUtils::loadXmlFile(
    const fs::path& path,
    const char* rootNodeName,
    pugi::xml_document& doc,
    std::string& errorOut) {
    return loadXmlDocument(path, {rootNodeName}, doc, errorOut);
}

pugi::xml_node XmlUtils::loadXmlDocument(
    const fs::path& path,
    std::initializer_list<const char*> rootNodeNames,
    pugi::xml_document& doc,
    std::string& errorOut) {

    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        errorOut = ec ? ("Failed to access file '" + Utils::toGenericUtf8Path(path) +
                         "': " + Utils::formatErrorCode(ec))
                      : ("File not found: " + Utils::toGenericUtf8Path(path));
        return pugi::xml_node();
    }

    pugi::xml_parse_result parseResult = doc.load_file(path.c_str());
    if (!parseResult) {
        errorOut = "XML parse error at offset " +
                   std::to_string(parseResult.offset) + ": " +
                   parseResult.description();
        return pugi::xml_node();
    }

    for (const pugi::xml_node child : doc.children()) {
        if (child.type() != pugi::node_element) {
            continue;
        }
        for (const char* rootName : rootNodeNames) {
            if (rootName && Utils::equalsIgnoreCaseAscii(child.name(), rootName)) {
                return child;
            }
        }
    }

    std::string expected;
    size_t count = 0;
    for (const char* rootName : rootNodeNames) {
        if (!rootName) {
            continue;
        }
        if (count > 0) {
            expected += ", ";
        }
        expected += '<';
        expected += rootName;
        expected += '>';
        ++count;
    }
    errorOut = "Invalid root node: expected " + expected;
    return pugi::xml_node();
}

XmlRootPeek XmlUtils::peekRootElement(const fs::path& path) {
    XmlRootPeek out;
    std::error_code ec;
    if (path.empty() || !fs::is_regular_file(path, ec) || ec) {
        return out;
    }

    constexpr size_t kPeekBytes = 64u * 1024u;
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return out;
    }
    std::string buf(kPeekBytes, '\0');
    in.read(buf.data(), static_cast<std::streamsize>(buf.size()));
    const auto got = static_cast<size_t>(in.gcount());
    buf.resize(got);
    if (buf.empty()) {
        return out;
    }
    const bool truncated = !in.eof();

    std::string_view sv(buf);
    if (sv.size() >= 3 && static_cast<unsigned char>(sv[0]) == 0xEF &&
        static_cast<unsigned char>(sv[1]) == 0xBB &&
        static_cast<unsigned char>(sv[2]) == 0xBF) {
        sv.remove_prefix(3);
    }

    bool saw_root = false;
    bool root_closed = false;
    size_t depth = 0;
    std::string depth1_tag_lower;
    size_t i = 0;
    while (i < sv.size()) {
        const size_t lt = sv.find('<', i);
        if (lt == std::string_view::npos) {
            break;
        }
        i = lt + 1;
        if (i >= sv.size()) {
            break;
        }
        if (sv[i] == '?') {
            const size_t end = sv.find("?>", i + 1);
            if (end == std::string_view::npos) {
                break;
            }
            i = end + 2;
            continue;
        }
        if (sv.substr(i, 3) == "!--") {
            const size_t end = sv.find("-->", i + 3);
            if (end == std::string_view::npos) {
                break;
            }
            i = end + 3;
            continue;
        }
        if (sv.substr(i, 8) == "![CDATA[") {
            const size_t end = sv.find("]]>", i + 8);
            if (end == std::string_view::npos) {
                break;
            }
            i = end + 3;
            continue;
        }
        if (sv[i] == '!') {
            int bracket_depth = 0;
            bool in_quote = false;
            char q = '\0';
            while (i < sv.size()) {
                const char c = sv[i++];
                if (in_quote) {
                    if (c == q) in_quote = false;
                } else if (c == '"' || c == '\'') {
                    in_quote = true;
                    q = c;
                } else if (c == '[') {
                    ++bracket_depth;
                } else if (c == ']' && bracket_depth > 0) {
                    --bracket_depth;
                } else if (c == '>' && bracket_depth == 0) {
                    break;
                }
            }
            continue;
        }
        if (sv[i] == '/') {
            const size_t end = sv.find('>', i + 1);
            if (end == std::string_view::npos) {
                break;
            }
            if (depth > 0) {
                --depth;
                if (depth < 2u) {
                    depth1_tag_lower.clear();
                }
                if (saw_root && depth == 0) {
                    root_closed = true;
                    break;
                }
            }
            i = end + 1;
            continue;
        }

        const size_t name_start = i;
        while (i < sv.size() && isXmlNameChar(sv[i])) {
            ++i;
        }
        if (i == name_start) {
            continue;
        }
        const std::string tag_lower =
            Utils::toLowerAscii(sv.substr(name_start, i - name_start));

        const size_t attr_start = i;
        bool found_gt = false;
        bool self_closing = false;
        while (i < sv.size()) {
            const char c = sv[i];
            if (c == '"' || c == '\'') {
                skipQuoted(sv, i);
                continue;
            }
            if (c == '>') {
                found_gt = true;
                size_t back = i;
                while (back > attr_start && isXmlWhitespace(sv[back - 1])) {
                    --back;
                }
                self_closing = (back > attr_start && sv[back - 1] == '/');
                ++i;
                break;
            }
            ++i;
        }
        if (!found_gt) {
            break;
        }

        if (!saw_root) {
            saw_root = true;
            out.root_name_lower = tag_lower;
            if (self_closing) {
                root_closed = true;
                break;
            }
            depth = 1;
            continue;
        }

        if (depth == 1u || depth == 2u) {
            const std::string_view attr_slice =
                sv.substr(attr_start, (i - 1) - attr_start);
            inspectChildTag(tag_lower, depth1_tag_lower, attr_slice, depth, out);
            if (out.has_spawn_coords && out.has_ot_file_include) {
                break;
            }
        }
        if (!self_closing) {
            if (depth == 1u) {
                depth1_tag_lower = tag_lower;
            }
            ++depth;
        }
    }

    const bool needs_deep_classification =
        truncated && !root_closed &&
        (out.root_name_lower == "monsters" || out.root_name_lower == "npcs" ||
         out.root_name_lower == "creatures") &&
        !out.has_spawn_coords;
    if ((!saw_root && truncated && !root_closed) || needs_deep_classification) {
        return peekRootDomFallback(path);
    }
    return out;
}

std::vector<fs::path> XmlUtils::collectXmlFiles(const fs::path& folder,
                                                bool recursive) {
    std::vector<fs::path> result;
    std::error_code ec;
    if (!fs::exists(folder, ec) || ec || !fs::is_directory(folder, ec) || ec) {
        return result;
    }

    auto maybeCollect = [&result](const fs::directory_entry& entry) {
        std::error_code entryEc;
        if (entry.is_regular_file(entryEc) && !entryEc &&
            Utils::equalsIgnoreCaseAscii(
                Utils::toGenericUtf8Path(entry.path().extension()), ".xml")) {
            result.push_back(entry.path());
        }
    };

    if (recursive) {
        for (fs::recursive_directory_iterator it(folder, ec), end;
             !ec && it != end; it.increment(ec)) {
            maybeCollect(*it);
        }
    } else {
        for (fs::directory_iterator it(folder, ec), end;
             !ec && it != end; it.increment(ec)) {
            maybeCollect(*it);
        }
    }

    if (ec) {
        spdlog::error("[XmlUtils] Error scanning folder '{}': {}",
                      Utils::toGenericUtf8Path(folder),
                      Utils::formatErrorCode(ec));
    }

    std::sort(result.begin(), result.end());
    return result;
}

} // namespace MapEditor::IO
