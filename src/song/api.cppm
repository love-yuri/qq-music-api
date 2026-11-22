/*
 * @Description: 歌曲 API 内部实现
 */
module;
#include "core/json_utils.hpp"
export module qq_music_api:song_detail;

import std;
import :log;
import :curl;
import :config;
import :detail;
import :nodejs;
import :song_result;

namespace {

/**
 * 解码 QQ 音乐响应中的标准 Base64 文本。
 * @param encoded Base64 编码字符串
 * @return 解码后的文本，格式无效时返回空字符串
 */
std::string decode_base64(const std::string_view encoded) {
  constexpr std::string_view kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; // Base64 字母表
  if (encoded.size() % 4 != 0) {
    return {};
  }

  const std::size_t padding = encoded.ends_with("==") ? 2 : (encoded.ends_with('=') ? 1 : 0);
  const auto payload = encoded.substr(0, encoded.size() - padding);
  std::string decoded;
  decoded.reserve(encoded.size() / 4 * 3 - padding);
  unsigned int buffer = 0;
  unsigned int bits = 0;
  for (const char symbol : payload) {
    const auto value = kAlphabet.find(symbol);
    if (value == std::string_view::npos) {
      return {};
    }
    buffer = (buffer << 6) | static_cast<unsigned int>(value);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      decoded.push_back(static_cast<char>((buffer >> bits) & 0xff));
    }
  }
  if ((buffer & ((1u << bits) - 1)) != 0) {
    return {};
  }
  return decoded;
}

} // namespace

namespace qqmusic_api::song::detail {

/**
 * 获取歌曲的下载链接
 * @param mid 歌曲mid
 * @param format 目标格式，请确保歌曲有该音源
 * @return 原始响应字符串
 */
std::string get_song_download_url(const std::string_view mid, const SongFileFormat &format = m4a_format) {
  if (qqmusic_api_config.qq.empty() || qqmusic_api_config.cookie.empty()) {
    throw std::runtime_error(std::format("{} 需要用户qq以及cookie!", __FUNCTION__));
  }

  constexpr std::string_view base_url = "https://u6.y.qq.com/cgi-bin/musics.fcg?_=1764590219737&encoding=ag-1&sign=";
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
        "g_tk_new_20200303": 2050245758,
        "g_tk": 2050245758
      }},
      "req_1": {{
        "module": "music.vkey.GetEVkey",
        "method": "GetUrl",
        "param": {{
          "filename": ["{0}"],
          "guid": "5737980864",
          "songmid": [
              "{1}"
          ],
          "songtype": [1],
          "loginflag": 1,
          "platform": "20",
          "xcdn": 1
        }}
      }}
    }}
  )";

  const auto filename = std::format("{}{}.{}", format.s, mid, format.e);
  const auto sign_json = std::format(sign_data_json, filename, mid);
  const auto url = std::string(base_url) + nodejs::get_sign(sign_json);
  const auto sign_data = nodejs::get_encrypt(sign_json);
  const curl::KeyValueList headers = {
    {"cookie", qqmusic_api_config.cookie},
  };

  return nodejs::get_decrypt(curl::post(url, sign_data, headers).value());
}

/**
 * 获取歌曲可直接下载的完整 URL
 * @param mid 歌曲 mid
 * @param format 目标文件格式
 * @return 完整下载 URL，失败时返回空字符串
 */
std::string resolve_song_download_url(const std::string_view mid, const SongFileFormat &format = m4a_format) {
  const auto res = get_song_download_url(mid, format);
  if (const auto [sip, midurlinfo] = read_json<SongDownloadUrlResult>(res).req_1.data;
      !sip.empty() && !midurlinfo.empty()) {
    return sip.front() + midurlinfo.front().purl;
  }

  error("无法找到url，请检查format格式是否正确!");
  return {};
}

/**
 * 下载已解析的歌曲 URL 到指定文件
 * @param url 歌曲下载 URL
 * @param path 输出文件路径
 * @return 下载成功时返回 true，否则返回 false
 */
bool download_song_file(const std::string_view url, const std::filesystem::path &path) {
  if (url.empty() || path.empty()) {
    return false;
  }

  return curl::download_to_file(url, path);
}

/**
 * 请求 QQ 音乐歌词并解码返回的 LRC 原文。
 * @param mid 歌曲 mid
 * @return 解码后的 LRC，未找到歌词或请求失败时返回空字符串
 */
std::string get_song_lyrics(const std::string_view mid) {
  if (mid.empty()) {
    return {};
  }

  const auto response = curl::get(
    "https://c.y.qq.com/lyric/fcgi-bin/fcg_query_lyric_new.fcg",
    {
      {"Referer", "https://y.qq.com/"},
    },
    {
      {"songmid", mid},
      {"format", "json"},
      {"platform", "yqq.json"},
      {"nobase64", "0"},
    });
  if (!response) {
    return {};
  }

  const auto data = read_with_options<LyricResponse>(*response);
  if (!data || data->retcode != 0) {
    return {};
  }
  return decode_base64(data->lyric);
}

} // namespace qqmusic_api::song::detail
