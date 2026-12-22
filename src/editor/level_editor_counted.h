// "1 piece" / "3 pieces": a count and its noun, for the editor's messages.
#pragma once

#include <cstddef>
#include <string>

namespace frontend::level_editor {

inline std::string counted(std::size_t count, const char* one, const char* many)
{
    return std::to_string(count) + " " + (count == 1 ? one : many);
}

} // namespace frontend::level_editor
