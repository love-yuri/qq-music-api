/*
 * @Description: 歌曲 API 内部实现
 */
module;
#include "core/json_utils.hpp"
export module qq_music_api:song_detail;

import std;
import :log;
import :curl;
import :session;
import :detail;
import :crypto;
import :song_result;

namespace {

/**
 * 解码 QQ 音乐响应中的标准 Base64 文本。
 * @param encoded Base64 编码字符串
 * @return 解码后的文本，格式无效时返回空字符串
 */
std::string decode_base64(const std::string_view encoded) {
  constexpr std::string_view kAlphabet =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; // Base64 字母表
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

/**
 * 校验文本是否为合法的 UTF-8 编码。
 * @param text 待校验的文本
 * @return 所有字节构成合法 UTF-8 且不含 NUL 时返回 true
 */
bool is_valid_utf8(const std::string_view text) {
  // ASCII、双字节、三字节、四字节序列各自允许的码点范围，范围外的编码属于过长形式或超出 Unicode；
  // NUL 同样视为非法，避免歌词行作为 C 字符串传递时被截断
  constexpr std::pair<std::uint32_t, std::uint32_t> kRanges[] = {
    { 0x1, 0x7f }, { 0x80, 0x7ff }, { 0x800, 0xffff }, { 0x10000, 0x10ffff }
  };
  for (std::size_t i = 0; i < text.size();) {
    const auto lead = static_cast<unsigned char>(text[i]);
    std::size_t length = 1; // ASCII 单字节
    std::uint32_t code_point = lead;
    if ((lead & 0xe0) == 0xc0) {
      length = 2;
      code_point = lead & 0x1f;
    } else if ((lead & 0xf0) == 0xe0) {
      length = 3;
      code_point = lead & 0x0f;
    } else if ((lead & 0xf8) == 0xf0) {
      length = 4;
      code_point = lead & 0x07;
    } else if (lead >= 0x80) {
      return false; // 孤立的续字节或非法首字节
    }

    if (length > 1) {
      if (i + length > text.size()) {
        return false; // 末尾序列不完整
      }
      for (std::size_t k = 1; k < length; ++k) {
        const auto byte = static_cast<unsigned char>(text[i + k]);
        if ((byte & 0xc0) != 0x80) {
          return false; // 续字节必须形如 10xxxxxx
        }
        code_point = (code_point << 6) | (byte & 0x3f);
      }
    }
    const auto &[low, high] = kRanges[length - 1];
    // UTF-16 代理区（U+D800..U+DFFF）不允许出现在 UTF-8 中
    if (code_point < low || code_point > high || (code_point >= 0xd800 && code_point <= 0xdfff)) {
      return false;
    }
    i += length;
  }
  return true;
}

/**
 * 解析完整的十进制整数。
 * @param text 数字文本
 * @return 解析结果，格式错误时为空
 */
std::optional<int> parse_integer(std::string_view text) {
  if (!text.empty() && text.front() == '+') {
    text.remove_prefix(1);
  }
  if (text.empty()) {
    return std::nullopt;
  }
  int value = 0;
  const auto *const end = text.data() + text.size();
  const auto [ptr, error] = std::from_chars(text.data(), end, value);
  if (error != std::errc {} || ptr != end) {
    return std::nullopt;
  }
  return value;
}

/**
 * 将 LRC 时间标签转换为毫秒。
 * 支持 `[mm:ss.xx]` 与旧式 `[mm:ss:xx]` 两种小数分隔写法。
 * @param tag LRC 时间标签内容，不含方括号
 * @return 时间戳，格式错误时为空
 */
std::optional<std::int64_t> parse_timestamp(const std::string_view tag) {
  const auto colon = tag.find(':');
  if (colon == std::string_view::npos) {
    return std::nullopt;
  }
  const auto seconds_tag = tag.substr(colon + 1);
  // 部分歌词用冒号分隔秒和小数，例如 [00:06:94]，与小数点写法含义相同
  const auto separator = seconds_tag.find_first_of(".:");
  const auto minutes = parse_integer(tag.substr(0, colon));
  const auto seconds = parse_integer(seconds_tag.substr(0, separator));
  if (!minutes || *minutes < 0 || !seconds || *seconds < 0 || *seconds >= 60) {
    return std::nullopt;
  }

  std::int64_t millis = (static_cast<std::int64_t>(*minutes) * 60 + *seconds) * 1000;
  if (separator != std::string_view::npos) {
    const auto fraction = seconds_tag.substr(separator + 1);
    if (
      fraction.empty() || fraction.size() > 3
      || fraction.find_first_not_of("0123456789") != std::string_view::npos
    ) {
      return std::nullopt;
    }
    int fraction_ms = *parse_integer(fraction);
    for (auto digits = fraction.size(); digits < 3; ++digits) {
      fraction_ms *= 10;
    }
    millis += fraction_ms;
  }
  return millis;
}

namespace qqmusic_api::song::detail {

/**
 * 从单曲详情响应中读取歌曲信息。
 * @param mid 歌曲 mid
 * @return 与请求 mid 匹配的歌曲信息，请求或解析失败时为空
 */
std::optional<SonglistType> get_song_info(const std::string_view mid) {
  if (mid.empty()) return std::nullopt;

  constexpr auto comm = glz::obj { "ct", 24, "cv", 0, "format", "json" };
  const auto param = glz::obj { "song_mid", mid };
  const auto detail = glz::obj {
    "module", "music.pf_song_detail_svr", "method", "get_song_detail_yqq", "param", param
  };
  const auto request = glz::write_json(glz::obj { "comm", comm, "req_1", detail });
  if (!request) return std::nullopt;

  const auto response = curl::get(
    "https://u.y.qq.com/cgi-bin/musicu.fcg",
    {
      { "Referer", "https://y.qq.com/" },
    },
    {
      { "data", *request },
    }
  );
  if (!response) return std::nullopt;

  // 按路径提取 track_info 时保持标准 JSON 解析，跳过歌曲结构之外的字段。
  constexpr glz::opts kTrackOptions { .error_on_unknown_keys = false };
  auto track = glz::get_as_json<SonglistType, "/req_1/data/track_info", kTrackOptions>(*response);
  if (!track || track->mid != mid) return std::nullopt;
  return std::move(*track);
}

/**
 * 获取歌曲的下载链接
 * @param mid 歌曲mid
 * @param format 目标格式，请确保歌曲有该音源
 * @return 原始响应字符串
 */
std::string
get_song_download_url(const std::string_view mid, const SongFileFormat &format = m4a_format) {
  if (qqmusic_session->qq().empty() || qqmusic_session->cookie().empty()) {
    throw std::runtime_error(std::format("{} 需要用户qq以及cookie!", __FUNCTION__));
  }

  constexpr std::string_view base_url =
    "https://u6.y.qq.com/cgi-bin/musics.fcg?_=1764590219737&encoding=ag-1&sign=";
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
  const auto url = std::string(base_url) + crypto::get_sign(sign_json);
  const auto sign_data = crypto::get_encrypt(sign_json);
  const curl::KeyValueList headers = {
    { "cookie", qqmusic_session->cookie() },
  };

  return crypto::get_decrypt(curl::post(url, sign_data, headers).value());
}

/**
 * 获取歌曲可直接下载的完整 URL
 * @param mid 歌曲 mid
 * @param format 目标文件格式
 * @return 完整下载 URL，失败时返回空字符串
 */
std::string
resolve_song_download_url(const std::string_view mid, const SongFileFormat &format = m4a_format) {
  const auto res = get_song_download_url(mid, format);
  if (
    const auto [sip, midurlinfo] = read_json<SongDownloadUrlResult>(res).req_1.data;
    !sip.empty() && !midurlinfo.empty()
  ) {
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
      { "Referer", "https://y.qq.com/" },
    },
    {
      { "songmid", mid },
      { "format", "json" },
      { "platform", "yqq.json" },
      { "nobase64", "0" },
    }
  );
  if (!response) {
    return {};
  }

  const auto data = read_with_options<LyricResponse>(*response);
  if (!data || data->retcode != 0) {
    return {};
  }
  return decode_base64(data->lyric);
}

/**
 * 解析 LRC 歌词，展开重复时间标签并按播放时间排序。
 * @param lrc UTF-8 歌词原文
 * @return 排好序的歌词行
 */
std::vector<LrcLine> parse_lrc(std::string_view lrc) {
  if (lrc.empty() || !is_valid_utf8(lrc)) {
    return {};
  }
  if (lrc.starts_with("\xef\xbb\xbf")) {
    lrc.remove_prefix(3);
  }
  std::vector<LrcLine> lines;
  int offset_ms = 0;
  for (const auto line_range : lrc | std::views::split('\n')) {
    std::string_view line(line_range.begin(), line_range.end());
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    if (line.starts_with("[offset:") && line.ends_with(']')) {
      offset_ms = parse_integer(line.substr(8, line.size() - 9)).value_or(offset_ms);
      continue;
    }

    const auto first = lines.size();
    while (line.starts_with('[')) {
      const auto end = line.find(']');
      if (end == std::string_view::npos) {
        break;
      }
      const auto time = parse_timestamp(line.substr(1, end - 1));
      if (!time) {
        break;
      }
      lines.push_back({ *time, {} });
      line.remove_prefix(end + 1);
    }
    const auto start = line.find_first_not_of(" \t");
    const auto end = line.find_last_not_of(" \t");
    const auto text =
      start == std::string_view::npos ? std::string_view {} : line.substr(start, end - start + 1);
    for (auto &entry : std::span(lines).subspan(first)) {
      entry.text = text;
    }
  }
  for (auto &[time_ms, text] : lines) {
    time_ms -= offset_ms;
  }
  std::ranges::stable_sort(lines, {}, &LrcLine::time_ms);
  return lines;
}

/**
 * 查询当前播放时间对应的歌词行。
 * @param lines 已按时间排序的歌词
 * @param position_ms 播放时间（毫秒）
 * @return 当前歌词，尚未开始时为空
 */
std::string_view line_at(const std::vector<LrcLine> &lines, const std::int64_t position_ms) {
  const auto next = std::ranges::upper_bound(lines, position_ms, {}, &LrcLine::time_ms);
  return next == lines.begin() ? std::string_view {} : std::prev(next)->text;
}

} // namespace qqmusic_api::song::detail
