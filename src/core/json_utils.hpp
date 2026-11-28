#pragma once

#include <iostream>
#include "glaze/glaze.hpp"

/**
 * 解析选项
 */
constexpr glz::opts kOptions = {
  .comments = true,               // 允许包含注释
  .error_on_unknown_keys = false, // 忽略未知键
  .error_on_missing_keys = false, // 忽略缺少key
};

/**
 * 跳过值为 null 的成员的解析选项
 * 接口在异常状态（如未登录）下只返回状态码，其余字段为 null，使用该选项可以保留状态码
 */
struct SkipNullOptions : glz::opts {
  bool skip_null_members_on_read = true; // 跳过值为 null 的成员
};

constexpr SkipNullOptions kSkipNullOptions{{kOptions}}; // 继承 kOptions 的全部选项

/**
 * 带选项的 JSON 读取
 * @tparam Opts 解析选项，默认使用 kOptions
 */
template <glz::read_supported<glz::JSON> T, auto Opts = kOptions, glz::is_buffer Buffer>
[[nodiscard]] glz::expected<T, glz::error_ctx> read_with_options(Buffer &&buffer) {
  T value{};
  glz::context ctx{};
  if (const glz::error_ctx ec = read<Opts>(value, std::forward<Buffer>(buffer), ctx)) {
    return glz::unexpected(ec);
  }
  return value;
}

/**
 * 便捷 JSON 反序列化，失败时日志输出并返回默认值
 * @tparam Opts 解析选项，默认使用 kOptions
 */
template <typename T, auto Opts = kOptions>
T read_json(const std::string_view json) {
  const auto res = read_with_options<T, Opts>(json);
  if (res) {
    return res.value();
  }

  std::cerr << "json反序列化失败：" << glz::format_error(res, json) << std::endl;
  return T{};
}
