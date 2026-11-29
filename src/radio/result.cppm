/*
 * @Description: 雷达 API 返回值结构体
 */
module;
export module qq_music_api:radio_result;

import std;
import :detail;

export namespace qqmusic_api::radio {

// 推荐标签
struct RadioRecTagType {
  std::vector<std::string> RecReasons; // 推荐理由模板中 {String} 占位符的值，按顺序排列
  std::string RecReasonTemplate;       // 推荐理由模板
  int RecType{};                       // 推荐类型
};

// 推荐歌曲的扩展统计
struct RadioExtraExtType {
  std::string comment_num;          // 评论数
  std::string fav_cnt;              // 收藏数
  std::string isfav;                // 是否已收藏
  std::string song_start_playtime;  // 歌曲开始播放时间
  std::string song_start_playtype;  // 歌曲开始播放类型
  std::string video_start_playtime; // 视频开始播放时间
  std::string video_start_playtype; // 视频开始播放类型
};

// 推荐歌曲的附加信息，与 tracks 的下标对应
struct RadioExtraType {
  std::string reason;     // 推荐理由
  std::string title;      // 标题
  RadioRecTagType rectag; // 推荐标签
  RadioExtraExtType ext;  // 扩展统计
};

// 电台倒计时配置
struct RadioCountDownTimeType {
  int Entrance{};      // 入口
  int CountdownTime{}; // 倒计时
  bool ISJoinExp{};    // 是否参与实验
};

// 电台歌曲数据
struct RadioDataType {
  int id{};                               // 电台id
  std::string name;                       // 电台名称
  std::vector<SonglistType> tracks;       // 推荐歌曲列表
  std::vector<RadioExtraType> extras;     // 推荐理由等附加信息，与 tracks 的下标对应
  std::string tjreport;                   // 埋点上报信息
  std::string abt;                        // 实验分组
  std::string bg_pic_url;                 // 背景图
  std::string slogan;                     // 标语
  std::string bg_video_url;               // 背景视频
  RadioCountDownTimeType count_down_time; // 倒计时配置
};

// 电台请求结果
struct RadioReq1Type {
  int code = -1;      // 接口状态码，-1 表示响应解析失败，0 表示成功，1000 表示未登录
  RadioDataType data; // 电台歌曲数据
};

// 雷达「猜你喜欢」
struct RadioGuessYouLikeResult {
  int code = -1;       // 整体状态码，-1 表示响应解析失败，0 表示成功
  RadioReq1Type req_1; // 电台请求结果
};

struct DailyRecommendResult {
  int code = -1;                   // 状态码，0 表示成功，-1 表示未取得日推歌曲
  std::uint64_t playlist_id{};     // 日推歌单 ID，失败时为 0
  std::vector<SonglistType> songs; // 日推歌曲列表
};

} // namespace qqmusic_api::radio
