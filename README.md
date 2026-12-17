# qq-music-api

使用 C++23 和 curl 实现的 QQ 音乐 API 封装库（静态库），依赖 libcurl 进行 HTTP 请求，签名/加解密为纯 C++ 实现，不需要 Node.js。

## 快速开始

### 构建依赖

- CMake >= 3.29 + Ninja
- C++23 编译器（MSVC / GCC >= 15 / Clang >= 19）
- libcurl、[glaze](https://github.com/stephenberry/glaze)

### 构建

```bash
mkdir -p build && cd build
cmake .. -G Ninja
cmake --build .
```

### CMake 集成

```cmake
add_subdirectory(libs/qq-music-api)
target_link_libraries(${PROJECT_NAME} qq_music_api)
```

签名和加解密都编译在库里，运行时不需要额外文件。`qq_music_api_copy_scripts` 已废弃为空实现，工程里的调用可以直接删掉。

## 使用方式

```cpp
import qq_music_api;

int main() {
  // 登录态：从 cookie.txt 读取（自动解析 QQ 号），或用 set_cookie 回填已保存的 cookie
  qqmusic_session.loginFromFile();

  // 获取用户歌单列表
  auto list = qqmusic_api::playlist::get_user_playlists();
  for (auto &pl : list.data.disslist) {
    yuri::info("歌单: {} (tid: {})", pl.diss_name, pl.tid);
  }

  // 获取当前登录用户信息
  auto user_info = qqmusic_api::user::get_user_info();
  yuri::info("昵称: {}", user_info.data.creator.nick);

  // 获取歌单详情
  auto detail = qqmusic_api::playlist::get_user_playlists_detail(tid, 0, 20);
  for (auto &song : detail.req_1.data.songlist) {
    yuri::info("歌曲: {} - {}", song.name, song.singer[0].name);
  }

  // 获取歌曲下载链接
  std::string url = qqmusic_api::song::get_song_download_url("歌曲mid");
  // 指定格式
  url = qqmusic_api::song::get_song_download_url("歌曲mid", qqmusic_api::song::flac_format);

  // 获取并解析歌词，查询 30 秒处的歌词行
  const auto lines = qqmusic_api::song::parse_lrc(qqmusic_api::song::get_song_lyrics("歌曲mid"));
  yuri::info("歌词: {}", qqmusic_api::song::line_at(lines, 30000));

  // 获取雷达「猜你喜欢」的推荐歌曲，每次调用返回一批不同的推荐
  const auto guess = qqmusic_api::radio::get_guess_you_like();
  for (auto &song : guess.req_1.data.tracks) {
    yuri::info("推荐歌曲: {} - {}", song.name, song.singer[0].name);
  }

  // 获取当前账号的「每日30首」
  const auto daily = qqmusic_api::radio::get_daily_recommend();
  if (daily.code == 0) {
    for (const auto &song : daily.songs) {
      yuri::info("每日推荐: {} ({})", song.name, song.mid);
    }
  }
}
```

### 登录与续期

API 库只负责产码、内部轮询、状态回调推送和更新认证会话，二维码渲染与 cookie 持久化由调用方完成：

```cpp
import qq_music_api;

// 启动时：回填已保存的 cookie（或 loginFromFile），续期失败则引导重新扫码
qqmusic_session.set_cookie(saved_cookie);
if (qqmusic_api::auth::check_expired()) {
  auto refreshed = qqmusic_api::auth::refresh();
  if (refreshed.success) {
    saved_cookie = refreshed.cookie;   // 持久化新 cookie，供下次启动回填
    // refreshed.expires_in = 刷新后 musickey 剩余有效秒数
  } else {
    // code 为登录相关错误码（如 1000/10006）时需要重新扫码
  }
}
// 平时也可本地查剩余有效期（无需请求服务端）：
// qqmusic_session.expires_in()

// 扫码登录：库内部轮询，状态变化经回调推送（回调在轮询线程触发，UI 需切回主线程）
auto qr = qqmusic_api::auth::login([](const qqmusic_api::auth::QrStatus &status) {
  switch (status.state) {
    case qqmusic_api::auth::QrState::Done:
      saved_cookie = status.cookie;    // 保存完整凭证；qqmusic_session 已同步
      break;
    case qqmusic_api::auth::QrState::Expired:
      // 重新调用 login() 换新码
      break;
    default:
      break;                           // Waiting / Scanned 展示 status.message 即可
  }
});
// 展示 qr.image（PNG 字节）
qqmusic_api::auth::cancel();           // 关闭登录界面时停止轮询
```

## API 列表

### 命名空间 `qqmusic_api::auth`

| 函数 | 说明 |
|------|------|
| `login(on_update)` | 发起扫码登录：获取 QQ 登录二维码（PNG 字节）并启动内部轮询线程，无需登录态；每次状态变化调用 `on_update`（轮询线程触发，参数为 `QrStatus{state, message, has_credential, cookie, qq}`）。返回 `LoginResult{success, image, message}`；重复调用自动取消上一次 |
| `cancel()` | 停止轮询并等待线程退出（关闭登录界面时调用） |
| `refresh()` | 凭证续期：优先用 cookie 中 `psrf_*` 完整字段刷新，失败降级为 musickey 续期（90 天）。返回 `RefreshResult{success, code, message, cookie, expires_in}`，成功时新 cookie 已同步到 `qqmusic_session`，`expires_in` 为刷新后 musickey 剩余有效秒数 |
| `check_expired()` | 服务端校验登录态，`true` 表示已过期或未登录（网络异常按未过期处理） |

`QrState` 状态枚举：`Waiting`（等待扫描）→ `Scanned`（已扫描，待手机确认）→ `Done`（登录成功）；终态还有 `Expired`（过期，可重新 `login`）、`Refused`（用户拒绝）、`Failed`（流程失败，`message` 说明原因）。

### 命名空间 `qqmusic_api::user`

| 函数 | 说明 |
|------|------|
| `get_user_info()` | 获取当前登录用户信息（需 cookie） |

### 命名空间 `qqmusic_api::playlist`

| 函数 | 说明 |
|------|------|
| `get_user_playlists(size = 11)` | 获取用户收藏的歌单列表 |
| `get_user_playlists_detail(tid, begin = 0, size = 20)` | 获取歌单详情（含歌曲列表） |
| `add_song_to_playlist(dir_id, song_id)` | 将歌曲添加到歌单（需 QQ + cookie） |
| `delete_song_from_playlist(dir_id, song_id)` | 从歌单移除歌曲（需 QQ + cookie） |

### 命名空间 `qqmusic_api::song`

| 函数 | 说明 |
|------|------|
| `get_song_info(mid)` | 按 mid 查询歌曲详情，返回 `std::optional<SonglistType>`（无需登录） |
| `get_song_download_url(mid, format = m4a_format)` | 获取歌曲下载链接（需 QQ + cookie） |
| `get_song_lyrics(mid)` | 获取解码后的 LRC 歌词原文（无需登录，无歌词或请求失败时返回空字符串） |
| `parse_lrc(lrc)` | 解析 LRC 原文，兼容 `[mm:ss.xx]` 与 `[mm:ss:xx]` 时间标签，展开重复时间标签并按时间排序，返回 `LrcLine` 列表（原文不是合法 UTF-8 或含 NUL 时为空） |
| `line_at(lines, position_ms)` | 查询播放时间（毫秒）对应的歌词行，尚未开始时返回空 |

### 命名空间 `qqmusic_api::radio`

| 函数 | 说明 |
|------|------|
| `get_guess_you_like(first_play = true, num = 9)` | 获取雷达「猜你喜欢」的推荐歌曲（需 QQ + cookie），返回 `RadioGuessYouLikeResult`。歌曲在 `req_1.data.tracks`，推荐理由在 `req_1.data.extras`，两者下标对应；每次调用结果不同，单次返回数量由服务端决定（实测 3~5 首）。未登录时 `req_1.code` 为 1000，响应解析失败时为 -1 |
| `get_daily_recommend()` | 获取当前账号的「每日30首」（需 QQ + cookie），返回 `DailyRecommendResult`。`code == 0` 时可读取 `playlist_id` 和 `songs`；未取得歌曲时为 `-1` 或服务端错误码。缺少 QQ 号、cookie 或传输失败时会抛出异常 |

### 支持的音频格式

| 常量 | 格式 |
|------|------|
| `m4a_format` | M4A（默认） |
| `mp3_128_format` | MP3 128kbps |
| `mp3_320_format` | MP3 320kbps |
| `ape_format` | APE 无损 |
| `flac_format` | FLAC 无损 |

### 认证会话

导入 `qq_music_api` 后可使用全局认证会话 `qqmusic_session`，其类型为 `AuthSession`。

| 成员 | 说明 |
|------|------|
| `qqmusic_session.qq()` | 用户 QQ 号（只读，由 cookie 解析） |
| `qqmusic_session.cookie()` | 用户 cookie（只读） |
| `qqmusic_session.get_cookie_value(name)` | 读取指定 Cookie 字段，找不到时返回空字符串 |
| `qqmusic_session.has_login()` | 是否已登录 |
| `qqmusic_session.expires_in()` | musickey 剩余有效秒数（实时计算）：`>0` 剩余，`0` 字段缺失（旧 cookie，续期一次后可用），`<0` 已过期 |
| `qqmusic_session.set_cookie(content)` | 回填完整 Cookie 头，解析 QQ 号并刷新登录状态 |
| `qqmusic_session.loginFromFile(path = "cookie.txt")` | 从文件读取 cookie |
