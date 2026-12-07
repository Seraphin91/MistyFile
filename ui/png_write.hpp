#pragma once

// Écrit une image RGBA en PNG (sans compression : suffit pour les captures de test).

#include <cstdint>
#include <string>

namespace sb::ui {

bool writePng(const std::string& path, const uint32_t* pixels, int width, int height, int stride, std::string& err);

}  // namespace sb::ui
