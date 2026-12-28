#pragma once

#include "aot_image_api.hpp"

#include <cstdint>
#include <string>

namespace double_rock {
namespace app {

// Reads the translated game code from `path` into this application's own code
// buffer and makes it executable (read-only from then on). `image` then refers
// to it. Call ReleaseGameCodeTables once the runtime has copied the block table.
bool LoadGameCode(const char* path, void (*progress)(unsigned percent),
                  generated::AotImage& image, std::string& error);
void ReleaseGameCodeTables() noexcept;

} // namespace app
} // namespace double_rock
