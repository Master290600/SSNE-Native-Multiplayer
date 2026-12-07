#pragma once

#include <optional>

namespace launcher {
bool recomplauncher_managed();
std::optional<int> recomplauncher_command(int argc, char** argv);
}
