/*
 * @Description: 雷达 API 内部实现
 */
module;
#include "core/json_utils.hpp"
export module qq_music_api:radio_detail;

import std;
import :config;
import :playlist_detail;
import :radio_result;

namespace qqmusic_api::radio::detail {

/**
 * 获取雷达「猜你喜欢」的推荐歌曲，强制要求qq和cookie
 * 网页端雷达页的「猜你喜欢」是 id 为 99 的电台，每次请求返回一批不同的推荐歌曲，数量由服务端决定
 * @param first_play 是否为本次电台的首次播放
 * @param num 首曲之后追加的歌曲数量，目前不生效
 * @return 推荐歌曲及推荐理由，未登录时 req_1.code 为 1000
 */
RadioGuessYouLikeResult get_guess_you_like(const bool first_play = true, const int num = 9) {
  if (qqmusic_api_config.qq.empty() || qqmusic_api_config.cookie.empty()) {
    throw std::runtime_error(std::format("{} 需要用户qq以及cookie!", __FUNCTION__));
  }

  constexpr std::string_view sign_data_json = R"(
    {{
      "comm": {{
        "ct": 24,
        "cv": 0
      }},
      "req_1": {{
        "module": "music.radioProxy.MbTrackRadioSvr",
        "method": "get_radio_track",
        "param": {{
          "id": 99,
          "firstplay": {0},
          "num": {1}
        }}
      }}
    }}
  )";

  const auto sign_json = std::format(sign_data_json, first_play ? 1 : 0, num);
  // 签名、加密、解密流程与歌单接口一致，复用歌单域的请求基座
  const auto response = playlist::detail::playlist_api_base(sign_json);
  // 未登录时接口只返回状态码，tracks、extras 等字段为 null，跳过 null 成员以保留状态码
  return read_json<RadioGuessYouLikeResult, kSkipNullOptions>(response);
}

} // namespace qqmusic_api::radio::detail
