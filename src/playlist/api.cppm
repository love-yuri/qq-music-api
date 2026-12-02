/*
 * @Description: 歌单 API 内部实现
 */
module;
#include "core/json_utils.hpp"
export module qq_music_api:playlist_detail;

import std;
import :log;
import :curl;
import :session;
import :crypto;
import :playlist_result;

namespace qqmusic_api::playlist::detail {

/**
 * 获取用户收藏的歌单，私密歌单需要传递，使用需要配置qq
 * 如果要获取私人歌单，需要配置 cookie
 * @param size 获取的数量默认11
 * @return 用户歌单列表
 */
UserPlaylistsResult get_user_playlists(const int size = 11) {
  constexpr auto baseUrl = "https://c6.y.qq.com/rsc/fcgi-bin/fcg_user_created_diss?r=1763983092962&_=1763983092962&cv=4747474&ct=24&format=json&inCharset=utf-8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=1&uin={0}&g_tk_new_20200303=549478032&g_tk=549478032&hostuin={0}&sin=0&size={1}";
  const auto res = curl::get(
    std::format(baseUrl, qqmusic_session->qq(), size),
    {{"referer", "https://y.qq.com/"},
     {
       "cookie",
       qqmusic_session->cookie(),
     }});

  return read_json<UserPlaylistsResult>(res.value());
}

/**
 * 歌单操作的 base api
 * @param sign_json 签名 json
 */
std::string playlist_api_base(const std::string_view sign_json) {
  if (qqmusic_session->qq().empty() || qqmusic_session->cookie().empty()) {
    throw std::runtime_error(std::format("{} 需要用户qq以及cookie!", __FUNCTION__));
  }

  constexpr std::string_view base_url = "https://u6.y.qq.com/cgi-bin/musics.fcg?_=1763902346841&encoding=ag-1&sign=";
  const auto url = std::string(base_url) + crypto::get_sign(sign_json);
  const auto sign_data = crypto::get_encrypt(sign_json);
  const curl::KeyValueList headers = {
    {"cookie", qqmusic_session->cookie()},
    {"accept", "application/octet-stream"},
    {"accept-language", "zh-CN,zh;q=0.9,en;q=0.8"},
    {"sec-ch-ua-mobile", "?0"},
    {"user-agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/142.0.0.0 Safari/537.36"},
  };
  return crypto::get_decrypt(curl::post(url, sign_data, headers).value());
}

/**
 * 将歌曲收藏到歌单里，强制要求qq和cookie
 * 单次请求耗时约 270ms
 * @param dir_id 歌单id，使用dirId
 * @param song_id 歌曲id
 * @return 原始响应字符串
 */
std::string add_song_to_playlist(const int dir_id, const std::uint64_t song_id) {
  constexpr std::string_view sign_data_json = R"(
    {{
      "comm": {{
        "cv": 4747474,
        "ct": 24,
        "format": "json",
        "inCharset": "utf-8",
        "outCharset": "utf-8",
        "notice": 0,
        "platform": "yqq.json",
        "needNewCode": 1,
        "g_tk_new_20200303": 2050245758,
        "g_tk": 2050245758
      }},
      "req_1": {{
        "module": "music.musicasset.PlaylistDetailWrite",
        "method": "AddSonglist",
        "param": {{
          "dirId": {0},
          "v_songInfo": [
            {{
              "songType": 0,
              "songId": {1}
            }}
          ]
        }}
      }}
    }}
  )";

  const auto sign_json = std::format(sign_data_json, dir_id, song_id);
  return playlist_api_base(sign_json);
}

/**
 * 将歌曲从歌单里移除，强制要求qq和cookie
 * 单次请求耗时约 270ms
 * @param dir_id 歌单id，使用dirId
 * @param song_id 歌曲id
 * @return 原始响应字符串
 */
std::string delete_song_from_playlist(const int dir_id, const std::uint64_t song_id) {
  constexpr std::string_view sign_data_json = R"(
    {{
      "comm": {{
          "cv": 4747474,
          "ct": 24,
          "format": "json",
          "inCharset": "utf-8",
          "outCharset": "utf-8",
          "notice": 0,
          "platform": "yqq.json",
          "needNewCode": 1,
          "g_tk_new_20200303": 549478032,
          "g_tk": 549478032
      }},
      "req_1": {{
          "module": "music.musicasset.PlaylistDetailWrite",
          "method": "DelSonglist",
          "param": {{
              "dirId": {0},
              "v_songInfo": [{{
                  "songType": 0,
                  "songId": {1}
              }}]
          }}
      }}
    }}
  )";

  const auto sign_json = std::format(sign_data_json, dir_id, song_id);
  return playlist_api_base(sign_json);
}

/**
 * 获取歌单详情
 * @param tid 歌单tid
 * @param begin 起始位置
 * @param size 获取数量
 * @return 歌单详情
 */
UserPlaylistsDetailResult get_user_playlists_detail(const std::uint64_t tid, const int begin = 0, const int size = 20) {
  constexpr auto sign_data_json = R"(
    {{
      "comm": {{
        "cv": 4747474,
        "ct": 24,
        "format": "json",
        "inCharset": "utf-8",
        "outCharset": "utf-8",
        "notice": 0,
        "platform": "yqq.json",
        "needNewCode": 1,
        "g_tk_new_20200303": 549478032,
        "g_tk": 549478032
      }},
      "req_1": {{
        "module": "music.srfDissInfo.aiDissInfo",
        "method": "uniform_get_Dissinfo",
        "param": {{
            "song_begin": {1},
            "song_num": {2},
            "disstid": {0},
            "ctx": 1
        }}
      }}
    }}
  )";

  const auto sign_json = std::format(sign_data_json, tid, begin, size);
  return read_json<UserPlaylistsDetailResult>(playlist_api_base(sign_json));
}

} // namespace qqmusic_api::playlist::detail
