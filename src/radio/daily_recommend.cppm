module;
#include "core/json_utils.hpp"
export module qq_music_api:daily_recommend_detail;

import std;
import :playlist_detail;
import :radio_result;

namespace qqmusic_api::radio::detail {

struct RecommendCard {
  int subtype{};  // 推荐卡片子类型
  std::string id; // 卡片关联的歌单 ID（字符串）
};

struct RecommendNiche {
  std::vector<RecommendCard> v_card; // 卡片列表
};

struct RecommendShelf {
  std::vector<RecommendNiche> v_niche; // 推荐卡片分组
};

struct RecommendFeed {
  std::vector<RecommendShelf> v_shelf; // 推荐流栏目
};

struct RecommendRequest {
  int code = -1;      // 推荐流接口状态码
  RecommendFeed data; // 推荐流数据
};

struct RecommendResponse {
  int code = -1;          // 整体状态码
  RecommendRequest req_1; // 推荐流接口响应
};

/**
 * 从推荐流中查找「每日30首」卡片关联的歌单 ID。
 * @param feed 推荐流数据
 * @return 歌单 ID，未返回有效歌单时为 0
 */
std::uint64_t daily_playlist_id(const RecommendFeed &feed) {
  constexpr int kDailyRecommendSubtype = 510;
  for (const auto &shelf : feed.v_shelf) {
    for (const auto &niche : shelf.v_niche) {
      for (const auto &card : niche.v_card) {
        if (card.subtype != kDailyRecommendSubtype) {
          continue;
        }
        std::uint64_t id{};
        const auto end = card.id.data() + card.id.size();
        const auto [ptr, error] = std::from_chars(card.id.data(), end, id);
        if (error == std::errc{} && ptr == end && id != 0) {
          return id;
        }
      }
    }
  }
  return 0;
}

/**
 * 获取当前账户的「每日30首」。
 * @return 日推歌单 ID 和歌曲列表，失败时返回非零状态码
 */
DailyRecommendResult get_daily_recommend() {
  constexpr std::string_view kRequest = R"({
    "comm": {"ct": 20, "cv": 2241, "platform": "wk_v17", "format": "json"},
    "req_1": {
      "module": "music.recommend.RecommendFeed",
      "method": "get_recommend_feed",
      "param": {"direction": 0, "page": 1, "v_cache": [], "v_uniq": [], "s_num": 0}
    }
  })";
  const auto response = playlist::detail::playlist_api_base(kRequest);
  const auto feed = read_json<RecommendResponse, kSkipNullOptions>(response);
  const auto feed_code = feed.code != 0 ? feed.code : feed.req_1.code;
  if (feed_code != 0) {
    return {.code = feed_code};
  }

  const auto playlist_id = daily_playlist_id(feed.req_1.data);
  if (playlist_id == 0) {
    return {};
  }

  constexpr int kDailySongCount = 30;
  auto playlist = playlist::detail::get_user_playlists_detail(playlist_id, 0, kDailySongCount);
  const auto playlist_code = playlist.code != 0 ? playlist.code : playlist.req_1.code;
  if (playlist_code != 0) {
    return {.code = playlist_code};
  }
  auto &songs = playlist.req_1.data.songlist;
  if (songs.empty()) {
    return {};
  }
  return {.code = 0, .playlist_id = playlist_id, .songs = std::move(songs)};
}

} // namespace qqmusic_api::radio::detail
