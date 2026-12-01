#pragma once

#include <string>
#include <string_view>

namespace ra::common {

// UTF-8 <-> UTF-16。转换失败返回空字符串，调用方应提供兜底文本。
[[nodiscard]] std::string toUtf8(std::wstring_view value);
[[nodiscard]] std::wstring toWide(std::string_view value);

}  // namespace ra::common
