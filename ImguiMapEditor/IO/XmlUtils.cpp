#include "XmlUtils.h"

#include "Utils/AsciiStringUtils.h"
#include "Utils/PathUtf8.h"
#include <algorithm>
#include <spdlog/spdlog.h>
#include <string>
#include <system_error>

namespace MapEditor::IO {

namespace fs = std::filesystem;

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
