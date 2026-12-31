#include "IO/MountXmlReader.h"

#include "IO/XmlUtils.h"
#include "Utils/AsciiStringUtils.h"
#include <algorithm>
#include <cstdint>
#include <pugixml.hpp>
#include <unordered_set>

namespace MapEditor::IO {

MountXmlResult MountXmlReader::read(const std::filesystem::path& path) {
    MountXmlResult result;
    if (path.empty()) {
        result.error = "Empty mounts.xml path";
        return result;
    }

    pugi::xml_document doc;
    const pugi::xml_node root =
        XmlUtils::loadXmlFile(path, "mounts", doc, result.error);
    if (!root) {
        return result;
    }

    std::unordered_set<uint16_t> seen_client_ids;
    for (const pugi::xml_node node : root.children()) {
        if (node.type() != pugi::node_element ||
            !Utils::equalsIgnoreCaseAscii(node.name(), "mount")) {
            continue;
        }
        const uint32_t raw_client_id = node.attribute("clientid").as_uint(0);
        if (raw_client_id == 0 || raw_client_id > 65535u) {
            continue;
        }
        const uint16_t client_id = static_cast<uint16_t>(raw_client_id);
        if (!seen_client_ids.insert(client_id).second) {
            continue;
        }

        Domain::MountDefinition def;
        const uint32_t raw_id = node.attribute("id").as_uint(0);
        def.id = (raw_id <= 65535u) ? static_cast<uint16_t>(raw_id) : 0;
        def.client_id = client_id;
        def.name = node.attribute("name").as_string("");
        result.mounts.push_back(std::move(def));
    }

    std::sort(result.mounts.begin(), result.mounts.end(),
              [](const Domain::MountDefinition& a, const Domain::MountDefinition& b) {
                  return a.client_id < b.client_id;
              });
    result.success = true;
    return result;
}

} // namespace MapEditor::IO
