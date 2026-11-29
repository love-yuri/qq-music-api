/*
 * @Description: 聚合模块 — re-export 所有子模块，提供 JSON 反序列化后的公开 API
 */
module;
#ifdef __UNIX__
#pragma GCC diagnostic ignored "-Wimport-implementation-partition-unit-in-interface-unit"
#endif
export module qq_music_api;

export import :curl;
export import :config;
export import :crypto;
export import :playlist_result;
export import :song_result;
export import :user_result;
export import :radio_result;
export import :detail;

import :log;
import :detail;
import :playlist_detail;
import :song_detail;
import :album_detail;
import :user_detail;
import :radio_detail;
import :daily_recommend_detail;

export namespace qqmusic_api::playlist {

/**
 * 获取用户收藏的歌单，私密歌单需要传递，使用需要配置qq
 * 如果要获取私人歌单，需要配置 cookie
 * @param size 获取的数量默认11
 */
UserPlaylistsResult get_user_playlists(const int size = 11) {
  return detail::get_user_playlists(size);
}

/**
 * 将歌曲收藏到歌单里，强制要求qq和cookie
 * 单次请求耗时约 270ms
 * @param dir_id 歌单id，使用dirId
 * @param song_id 歌曲id
 * @return 是否添加成功
 */
bool add_song_to_playlist(const int dir_id, const std::uint64_t song_id) {
  return detail::add_song_to_playlist(dir_id, song_id).size() > 200;
}

/**
 * 将歌曲从歌单里移除，强制要求qq和cookie
 * 单次请求耗时约 270ms
 * @param dir_id 歌单id，使用dirId
 * @param song_id 歌曲id
 * @return 是否移除成功
 */
bool delete_song_from_playlist(const int dir_id, const std::uint64_t song_id) {
  return detail::delete_song_from_playlist(dir_id, song_id).size() > 200;
}

/**
 * 获取歌单详情
 * @param tid 歌单tid
 * @param begin 起始位置
 * @param size 获取数量
 */
UserPlaylistsDetailResult get_user_playlists_detail(const std::uint64_t tid, const int begin = 0, const int size = 20) {
  return detail::get_user_playlists_detail(tid, begin, size);
}

} // namespace qqmusic_api::playlist

export namespace qqmusic_api::song {

/**
 * 获取歌曲的下载链接
 * @param mid 歌曲mid
 * @param format 目标格式，请确保歌曲有该音源
 * @return 歌曲下载链接，如果没找到则返回空
 */
std::string get_song_download_url(const std::string_view mid, const SongFileFormat &format = m4a_format) {
  return detail::resolve_song_download_url(mid, format);
}

/**
 * 下载已解析的歌曲 URL 到指定文件
 * @param url 歌曲下载 URL
 * @param path 输出文件路径
 * @return 下载成功时返回 true，否则返回 false
 */
bool download_song_file(const std::string_view url, const std::filesystem::path &path) {
  return detail::download_song_file(url, path);
}

/**
 * 获取歌曲的 LRC 歌词，不需要登录。
 * @param mid 歌曲 mid
 * @return 解码后的 LRC 原文，未找到歌词或请求失败时返回空字符串
 */
std::string get_song_lyrics(const std::string_view mid) {
  return detail::get_song_lyrics(mid);
}

/**
 * 解析 LRC 歌词，展开重复时间标签并按播放时间排序。
 * @param lrc UTF-8 歌词原文
 * @return 排好序的歌词行，原文不是合法 UTF-8 或含 NUL 时返回空
 */
std::vector<LrcLine> parse_lrc(const std::string_view lrc) {
  return detail::parse_lrc(lrc);
}

/**
 * 查询当前播放时间对应的歌词行。
 * @param lines 已按时间排序的歌词
 * @param position_ms 播放时间（毫秒）
 * @return 当前歌词，尚未开始时为空
 */
std::string_view line_at(const std::vector<LrcLine> &lines, const std::int64_t position_ms) {
  return detail::line_at(lines, position_ms);
}

} // namespace qqmusic_api::song

export namespace qqmusic_api::album {

/**
 * 获取专辑封面 URL
 * @param size 图片尺寸
 * @param album_mid 专辑 mid
 * @return 专辑封面 URL
 */
std::string get_album_cover_url(const int size, const std::string_view album_mid) {
  return detail::get_album_cover_url(size, album_mid);
}

/**
 * 获取专辑封面图片链接
 * @param size 图片尺寸
 * @param album_mid 专辑 mid
 * @return 图片链接
 */
std::string get_album_cover(const int size, const std::string_view album_mid) {
  return detail::get_album_cover(size, album_mid);
}

} // namespace qqmusic_api::album

export namespace qqmusic_api::user {

/**
 * 获取当前登录用户信息
 * @return 用户信息
 */
UserInfoResult get_user_info() {
  return detail::get_user_info();
}

} // namespace qqmusic_api::user

export namespace qqmusic_api::radio {

/**
 * 获取雷达「猜你喜欢」的推荐歌曲，强制要求qq和cookie
 * 每次请求返回一批不同的推荐歌曲，推荐理由在 req_1.data.extras 中，与 tracks 的下标对应
 * @param first_play 是否为本次电台的首次播放
 * @param num 首曲之后追加的歌曲数量，目前不生效
 * @return 推荐歌曲及推荐理由，未登录时 req_1.code 为 1000
 */
RadioGuessYouLikeResult get_guess_you_like(const bool first_play = true, const int num = 9) {
  return detail::get_guess_you_like(first_play, num);
}

/**
 * 获取当前账户的「每日30首」，需要配置 QQ 号和 Cookie。
 * @return 日推歌单 ID 和歌曲列表，失败时返回非零状态码
 */
DailyRecommendResult get_daily_recommend() {
  return detail::get_daily_recommend();
}

} // namespace qqmusic_api::radio
