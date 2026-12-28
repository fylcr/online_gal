#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace artemis { class ResourceStream; }

namespace artemis::image {
using PngComments = std::map<std::string, std::string>;
bool readPngMetadata(ResourceStream& source, PngComments& out, std::string& error);
bool readPngMetadata(const std::uint8_t* data, std::size_t size,
                     PngComments& out, std::string& error);
bool encodePngRgbaWithMetadata(const std::uint8_t* rgba, std::uint32_t width,
                               std::uint32_t height, const PngComments& textChunks,
                               std::vector<std::uint8_t>& png, std::string& error);
} // namespace artemis::image
