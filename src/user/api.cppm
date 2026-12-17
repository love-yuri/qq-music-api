/*
 * @Description: 用户 API 内部实现
 */
module;
#include "core/json_utils.hpp"
export module qq_music_api:user_detail;

import std;
import :curl;
import :async;
import :session;
import :user_result;

namespace qqmusic_api::user::detail {

/**
 * 获取当前登录用户信息
 * @return 当前登录用户信息
 */
Async<UserInfoResult> get_user_info() {
  constexpr std::string_view url = "https://c6.y.qq.com/rsc/fcgi-bin/fcg_get_profile_homepage.fcg?_=1783559424029&cv=4747474&ct=24&format=json&inCharset=utf-8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=0&cid=205360838&reqfrom=1";
  const auto session = qqmusic_session->credentials();
  const auto res = co_await curl::get(
    url, { { "referer", "https://y.qq.com/n/ryqq_v2/profile" }, { "cookie", session.cookie } }
  );
  if (!res) throw std::runtime_error("用户资料请求失败");
  const auto profile = read_with_options<UserInfoResult>(res.body);
  if (!profile) throw std::runtime_error("用户资料响应格式错误");
  co_return *profile;
}

} // namespace qqmusic_api::user::detail
